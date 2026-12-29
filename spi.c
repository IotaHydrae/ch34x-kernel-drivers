// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * CH347F SPI controller
 * Copyright (C) 2026 Nanjing Qinheng Microelectronics Co., Ltd.
 */

#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/module.h>
#include <linux/spi/spi.h>
#include <linux/string.h>
#include <linux/version.h>

#include "ch34x.h"

#define CH347F_SPI_INIT 0xc0
#define CH347F_SPI_SELECT 0xc1
#define CH347F_SPI_DATA 0xc2
#define CH347F_INFO 0xca
#define CH347F_SPI_CLOCK 0xe1

#define CH347F_SPI_CHUNK_MAX (4096 - CH34X_FRAME_HEADER)
#define CH347F_SPI_TRANSFER_MAX (CH34X_BUFFER_SIZE - 16 * CH34X_FRAME_HEADER)
#define CH347F_SPI_MIN_HZ 218750
#define CH347F_SPI_MAX_HZ 60000000
#define CH347F_SPI_SELECTS 2
#define CH347F_SPI_NO_SELECT (-1)
#define CH347F_SPI_MODE_BITS (SPI_MODE_3 | SPI_LSB_FIRST | SPI_CS_HIGH)

/* 0xc2 uses the top four bits of the length word for CS0 and CS1. */
#define CH347F_SPI_LENGTH GENMASK(11, 0)
#define CH347F_SPI_CS_ASSERT(cs) BIT(15 - 2 * (cs))
#define CH347F_SPI_CS_RELEASE(cs) BIT(14 - 2 * (cs))

#define CH347F_SPI_CS_POLARITY(cs) BIT(7 - (cs))
#define CH347F_SPI_CS_ENABLE BIT(7)
#define CH347F_SPI_CS_INACTIVE BIT(6)
#define CH347F_SPI_CS_CONFIG_SIZE 5

/* The chip returns this configuration for 0xca, subcommand 1. */
struct ch347f_spi_config {
	__le16 direction;
	__le16 mode;
	__le16 word_size;
	__le16 cpol;
	__le16 cpha;
	__le16 nss;
	__le16 prescaler;
	__le16 first_bit;
	__le16 crc_poly;
	__le16 byte_interval_us;
	u8 idle_data;
	u8 flags;
	u8 reserved[4];
} __packed;

static_assert(sizeof(struct ch347f_spi_config) == 26);

struct ch347f_spi_clock {
	u32 hz;
	u8 source;
	u8 divider;
};

struct ch34x_spi {
	struct ch34x_device *dev;

	/* io_mutex protects the last successful configuration and held CS. */
	unsigned int reset_count;
	u32 speed_hz;
	u16 mode;
	u8 configured_cs;
	int held_cs;
};

static int spi_bus_num = -1;
module_param(spi_bus_num, int, 0600);
MODULE_PARM_DESC(spi_bus_num,
		 "SPI controller bus number (negative for dynamic allocation)");

static u8 ch347f_chipselect(struct spi_device *spi)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 3, 0)
	return spi_get_chipselect(spi, 0);
#else
	return spi->chip_select;
#endif
}

static struct ch347f_spi_clock ch347f_spi_clock(u32 requested_hz)
{
	static const struct {
		u32 hz;
		u8 source;
	} sources[] = {
		{ 60000000, 4 },
		{ 48000000, 3 },
		{ 28000000, 1 },
		{ 72000000, 5 },
	};
	struct ch347f_spi_clock best = {};
	unsigned int i, divider;

	requested_hz = min_t(u32, requested_hz, CH347F_SPI_MAX_HZ);
	for (i = 0; i < ARRAY_SIZE(sources); i++) {
		for (divider = 0; divider < 8; divider++) {
			u32 hz = sources[i].hz >> divider;

			if (hz > requested_hz)
				continue;
			if (hz > best.hz) {
				best.hz = hz;
				best.source = sources[i].source;
				best.divider = divider;
			}
			break;
		}
	}
	return best;
}

static void ch347f_spi_check_reset(struct ch34x_spi *spi)
{
	lockdep_assert_held(&spi->dev->io_mutex);
	if (spi->reset_count != spi->dev->reset_count) {
		spi->reset_count = spi->dev->reset_count;
		spi->speed_hz = 0;
		spi->held_cs = CH347F_SPI_NO_SELECT;
	}
}

static int ch347f_spi_configure(struct ch34x_spi *spi, u8 cs, u16 mode,
				const struct ch347f_spi_clock *clock)
{
	struct ch34x_device *dev = spi->dev;
	struct ch347f_spi_config config;
	const u8 query = 1;
	u8 status;
	int ret;

	if (!clock->hz)
		return -EINVAL;
	if (spi->speed_hz == clock->hz && spi->mode == mode &&
	    spi->configured_cs == cs)
		return 0;

	/* A failed command may already have changed the chip. */
	spi->speed_hz = 0;
	ret = ch34x_command_locked(dev, CH347F_SPI_CLOCK, &clock->source,
				   sizeof(clock->source), NULL, 1);
	if (ret)
		return ret;
	ret = ch34x_command_locked(dev, CH347F_INFO, &query, sizeof(query),
				   &config, sizeof(config));
	if (ret)
		return ret;

	config.cpha = cpu_to_le16(mode & SPI_CPHA);
	config.cpol = cpu_to_le16(mode & SPI_CPOL);
	config.first_bit = cpu_to_le16(mode & SPI_LSB_FIRST ? 0x80 : 0);
	config.prescaler = cpu_to_le16(clock->divider << 3);
	config.byte_interval_us = 0;
	config.idle_data = 0xff;
	config.flags &= ~CH347F_SPI_CS_POLARITY(cs);
	if (mode & SPI_CS_HIGH)
		config.flags |= CH347F_SPI_CS_POLARITY(cs);

	ret = ch34x_command_locked(dev, CH347F_SPI_INIT, &config,
				   sizeof(config), &status, sizeof(status));
	if (ret)
		return ret;
	if (status)
		return -EPROTO;

	spi->speed_hz = clock->hz;
	spi->mode = mode;
	spi->configured_cs = cs;
	return 0;
}

/* The dedicated CS command has no response. Use it for CS-only changes. */
static int ch347f_spi_select(struct ch34x_device *dev, u8 cs, bool active)
{
	size_t len = CH347F_SPI_SELECTS * CH347F_SPI_CS_CONFIG_SIZE;
	u8 *payload = ch34x_frame_init_locked(dev, CH347F_SPI_SELECT, len);

	memset(payload, 0, len);
	payload[0] = CH347F_SPI_CS_INACTIVE;
	payload[CH347F_SPI_CS_CONFIG_SIZE] = CH347F_SPI_CS_INACTIVE;
	payload[CH347F_SPI_CS_CONFIG_SIZE * cs] |= CH347F_SPI_CS_ENABLE;
	if (active)
		payload[CH347F_SPI_CS_CONFIG_SIZE * cs] &=
			~CH347F_SPI_CS_INACTIVE;
	return ch34x_exchange_locked(dev, CH34X_FRAME_HEADER + len, 0);
}

static int ch347f_spi_data(struct ch34x_device *dev, struct spi_transfer *xfer,
			   u8 cs, bool assert_cs, bool release_cs)
{
	const u8 *tx = xfer->tx_buf;
	u8 *rx = xfer->rx_buf;
	size_t offset = 0;

	while (offset < xfer->len) {
		size_t chunk =
			min_t(size_t, xfer->len - offset, CH347F_SPI_CHUNK_MAX);
		size_t frame_len = CH34X_FRAME_HEADER + chunk;
		u16 header = FIELD_PREP(CH347F_SPI_LENGTH, chunk);
		u8 *payload;
		int ret;

		if (assert_cs && !offset)
			header |= CH347F_SPI_CS_ASSERT(cs);
		if (release_cs && offset + chunk == xfer->len)
			header |= CH347F_SPI_CS_RELEASE(cs);

		payload = ch34x_frame_init_locked(dev, CH347F_SPI_DATA, header);
		if (tx)
			memcpy(payload, tx + offset, chunk);
		else
			memset(payload, 0, chunk);

		ret = ch34x_exchange_locked(dev, frame_len, frame_len);
		if (ret)
			return ret;
		if (dev->rx_buf[0] != CH347F_SPI_DATA)
			return -EPROTO;
		if (rx)
			memcpy(rx + offset, dev->rx_buf + CH34X_FRAME_HEADER,
			       chunk);
		offset += chunk;
	}

	return 0;
}

static int ch347f_spi_setup(struct spi_device *device)
{
	struct ch34x_spi *spi = spi_controller_get_devdata(device->controller);
	struct ch34x_device *dev = spi->dev;
	struct ch347f_spi_clock clock = ch347f_spi_clock(device->max_speed_hz);
	u8 cs = ch347f_chipselect(device);
	int ret = 0;

	if (!clock.hz || cs >= CH347F_SPI_SELECTS)
		return -EINVAL;

	mutex_lock(&dev->io_mutex);
	ch347f_spi_check_reset(spi);
	if (spi->held_cs == cs) {
		ret = ch347f_spi_select(dev, cs, false);
		if (ret)
			goto unlock;
		spi->held_cs = CH347F_SPI_NO_SELECT;
	}
	if (spi->held_cs == CH347F_SPI_NO_SELECT)
		ret = ch347f_spi_configure(
			spi, cs, device->mode & CH347F_SPI_MODE_BITS, &clock);
unlock:
	mutex_unlock(&dev->io_mutex);
	return ret;
}

static int ch347f_spi_message(struct spi_controller *controller,
			      struct spi_message *msg)
{
	struct ch34x_spi *spi = spi_controller_get_devdata(controller);
	struct ch34x_device *dev = spi->dev;
	struct spi_device *device = msg->spi;
	u8 cs = ch347f_chipselect(device);
	u16 mode = device->mode & CH347F_SPI_MODE_BITS;
	struct spi_transfer *xfer;
	bool selected;
	int ret = 0;

	/*
	 * The SPI core serializes messages and setup. Keep the USB stream
	 * locked until the message is complete so I2C and GPIO cannot interleave.
	 */
	mutex_lock(&dev->io_mutex);
	ch347f_spi_check_reset(spi);
	if (spi->held_cs >= 0 && spi->held_cs != cs) {
		ret = ch347f_spi_select(dev, spi->held_cs, false);
		if (ret)
			goto done;
		spi->held_cs = CH347F_SPI_NO_SELECT;
	}
	selected = spi->held_cs == cs;

	list_for_each_entry(xfer, &msg->transfers, transfer_list) {
		struct ch347f_spi_clock clock =
			ch347f_spi_clock(xfer->speed_hz);
		bool last = list_is_last(&xfer->transfer_list, &msg->transfers);
		bool change_cs = xfer->cs_change && !last;
		bool end_cs =
			!xfer->cs_off &&
			(last ? !xfer->cs_change :
				change_cs ||
					 list_next_entry(xfer, transfer_list)
						 ->cs_off);
		bool assert_cs = !selected && !xfer->cs_off;
		bool release_cs = end_cs && xfer->len && !xfer->delay.value &&
				  !device->cs_hold.value;

		if (xfer->len > CH347F_SPI_TRANSFER_MAX) {
			ret = -EMSGSIZE;
			break;
		}
		if (xfer->word_delay.value) {
			ret = -EOPNOTSUPP;
			break;
		}
		if (selected && xfer->cs_off) {
			ret = ch347f_spi_select(dev, cs, false);
			if (ret)
				break;
			selected = false;
		}

		ret = ch347f_spi_configure(spi, cs, mode, &clock);
		if (ret)
			break;
		xfer->effective_speed_hz = clock.hz;

		if (assert_cs) {
			/* A failed exchange can leave an asserted CS behind. */
			selected = true;
			if (!xfer->len || device->cs_setup.value) {
				ret = ch347f_spi_select(dev, cs, true);
				if (ret)
					break;
				spi_delay_exec(&device->cs_setup, xfer);
				assert_cs = false;
			}
		}
		ret = ch347f_spi_data(dev, xfer, cs, assert_cs, release_cs);
		if (ret)
			break;
		if (release_cs)
			selected = false;
		msg->actual_length += xfer->len;
		spi_transfer_delay_exec(xfer);

		if (end_cs && selected) {
			spi_delay_exec(&device->cs_hold, xfer);
			ret = ch347f_spi_select(dev, cs, false);
			if (ret)
				break;
			selected = false;
		}
		if (end_cs)
			spi_delay_exec(&device->cs_inactive, xfer);
		if (change_cs) {
			if (xfer->cs_change_delay.value)
				spi_delay_exec(&xfer->cs_change_delay, xfer);
			else if (xfer->cs_change_delay.unit ==
				 SPI_DELAY_UNIT_USECS)
				udelay(10);
		}
	}

	if (ret) {
		spi->speed_hz = 0;
		if (selected && !ch347f_spi_select(dev, cs, false))
			selected = false;
	}
	spi->held_cs = selected ? cs : CH347F_SPI_NO_SELECT;
done:
	mutex_unlock(&dev->io_mutex);
	msg->status = ret;
	spi_finalize_current_message(controller);
	return 0;
}

static size_t ch347f_spi_max_transfer_size(struct spi_device *device)
{
	return CH347F_SPI_TRANSFER_MAX;
}

int ch34x_spi_probe(struct device *dev, struct ch34x_device *ch34x)
{
	struct spi_controller *controller;
	struct ch34x_spi *spi;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 2, 0)
	controller = devm_spi_alloc_host(dev, sizeof(*spi));
#else
	controller = devm_spi_alloc_master(dev, sizeof(*spi));
#endif
	if (!controller)
		return -ENOMEM;

	spi = spi_controller_get_devdata(controller);
	spi->dev = ch34x;
	spi->held_cs = CH347F_SPI_NO_SELECT;

	controller->bus_num = spi_bus_num < 0 ? -1 : spi_bus_num;
	controller->num_chipselect = CH347F_SPI_SELECTS;
	controller->mode_bits = CH347F_SPI_MODE_BITS;
	controller->bits_per_word_mask = SPI_BPW_MASK(8);
	controller->min_speed_hz = CH347F_SPI_MIN_HZ;
	controller->max_speed_hz = CH347F_SPI_MAX_HZ;
	controller->max_transfer_size = ch347f_spi_max_transfer_size;
	controller->setup = ch347f_spi_setup;
	controller->transfer_one_message = ch347f_spi_message;

	return devm_spi_register_controller(dev, controller);
}
