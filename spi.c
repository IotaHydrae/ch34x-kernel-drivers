/*
 * MPHSI SPI driver layer
 *
 * Copyright (C) 2026 Nanjing Qinheng Microelectronics Co., Ltd.
 * Web: http://wch.cn
 * Author: WCH <tech@wch.cn>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 */

#include <linux/component.h>
#include <linux/delay.h>
#include <linux/list.h>
#include <linux/platform_device.h>
#include <linux/spi/spi.h>

#include "ch34x.h"

#define SPI_AUTOPROBE
#undef SPI_AUTOPROBE

#pragma pack(1)

/* SPI setting structure */
struct ch34x_spi_config {
	u8 imode; /* 0-3: SPI Mode0/1/2/3 */
	u8 iclock; /* SPI clock divider value, caculated by driver automatically */
	u8 ibyteorder; /* 0: LSB, 1: MSB */
	u16 ispi_rw_interval; /* SPI read and write interval, unit: us */
	u8 ispi_out_def; /* SPI output data by default while read */
	u16 ics; /* SPI chip select, valid while BIT7 is 1, low byte: CS0, high byte: CS1 */
	u8 cs0_polar; /* BIT0：CS0 polar control, 0：low active, 1：high active */
	u8 cs1_polar; /* BIT0：CS1 polar control, 0：low active, 1：high active */
	u16 iauto_de_cs; /* automatically undo the CS after operation completed */
	u16 iactive_delay; /* delay time of read and write operation after setting CS, unit: us */
	u32 ideactive_delay; /* delay time of read and write operation after canceling CS, unit: us */
};

/* SPI Init structure definition */
struct ch34x_spi_init_config {
	u16 spi_direction; /* Specifies the SPI unidirectional or bidirectional data mode.
                            This parameter can be a value of @ref SPI_data_direction */
	u16 spi_mode; /* Specifies the SPI operating mode.
                            This parameter can be a value of @ref SPI_mode */
	u16 spi_datasize; /* Specifies the SPI data size.
                            This parameter can be a value of @ref SPI_data_size */
	u16 s_spi_cpol; /* Specifies the serial clock steady state.
                            This parameter can be a value of @ref SPI_Clock_Polarity */
	u16 s_spi_cpha; /* Specifies the clock active edge for the bit capture.
                            This parameter can be a value of @ref SPI_Clock_Phase */
	u16 spi_nss; /* Specifies whether the NSS signal is managed by
                            hardware (NSS pin) or by software using the SSI bit.
                            This parameter can be a value of @ref SPI_Slave_Select_management */
	u16 spi_baudrate_scale; /* Specifies the Baud Rate prescaler value which will be
                                used to configure the transmit and receive SCK clock.
                                This parameter can be a value of @ref SPI_BaudRate_Prescaler.
                                @note The communication clock is derived from the master
                                clock. The slave clock does not need to be set. */
	u16 spi_firstbit; /* Specifies whether data transfers start from MSB or LSB bit.
                            This parameter can be a value of @ref SPI_MSB_LSB_transmission */
	u16 spi_crc_poly; /* Specifies the polynomial used for the CRC calculation. */
};

struct ch34x_spi_hw_config {
	struct ch34x_spi_init_config spi_initcfg;
	u16 spi_rw_interval; /* SPI read and write interval, unit: us */
	u8 spi_outdef; /* SPI output data by default while read */
	u8 misc_cfg; /* misc option
                            BIT7: CS0 polar control, 0：low active, 1：high active
                            BIT6：CS2 polar control, 0：low active, 1：high active
                            BIT5：I2C clock stretch control, 0：disable 1: enable
                            BIT4：generates NACK or not when read the last byte for I2C operation
                            BIT3-0：reserved
                         */
	u8 reserved[4]; /* reserved */
};

#pragma pack()

struct ch34x_spi {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	struct spi_controller *controller;
#else
	struct spi_master *controller;
#endif
	struct ch34x_spi_config spicfg;
	bool last_cpol;
	int cur_speed_hz;
	int windex;
	u8 gpio_io_data;
};

#define CH341_SPI_GPIO_MASK 0x3f

#define SPI_MEDIUM_SPEED

#if defined(SPI_NORMAL_SPEED)
#define SPI_DMA_XFER 0
#define SPI_DMA_XFER_NOMERGE 0
#elif defined(SPI_MEDIUM_SPEED)
#define SPI_DMA_XFER 1
#define SPI_DMA_XFER_NOMERGE 1
#elif defined(SPI_QUICK_SPEED)
#define SPI_DMA_XFER 1
#define SPI_DMA_XFER_NOMERGE 0
#else
#define SPI_NORMAL_SPEED
#define SPI_DMA_XFER 0
#define SPI_DMA_XFER_NOMERGE 0
#endif

/*
 * Select the CH347T/F SPI transmission mode with the defines above.
 * 
 * Quick Speed Mode: #define SPI_QUICK_SPEED, each SPI transmission of all xfers must not exceed 4093 in length and
 * xfer->cs_change no longer works when enabled, multiple SPIs will be automatically merged for transmission.
 * Medium Speed Mode: #define SPI_MEDIUM_SPEED, an xfer of each SPI transmission must not exceed (64k - 48) in length,
 * CS is automatically controlled by the chip during transmission, offering higher efficiency than the "Normal Speed Mode" version.
 * Normal Speed Mode: #define SPI_NORMAL_SPEED, an xfer of each SPI transmission must not exceed (64k - 48) in length,
 * flexible chip selection control and good compatibility.
 */

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
#define ch34x_spi_controller_to_dev(m) \
	*((struct ch34x_device **)spi_controller_get_devdata(m))
#else
#define ch34x_spi_maser_to_dev(m) \
	*((struct ch34x_device **)spi_master_get_devdata(m))
#endif

static int param_bus_num = -1;
module_param_named(spi_bus_num, param_bus_num, int, 0600);
MODULE_PARM_DESC(
	spi_bus_num,
	"SPI controller bus number (if negative, dynamic allocation)");


static bool ch347spi_get_hwcfg(struct ch34x_device *ch34x_dev,
			       struct ch34x_spi_hw_config *streamcfg);
static bool ch347spi_clockinit(struct ch34x_device *ch34x_dev, u8 index);
static void hwcfg_cpu_to_le(struct ch34x_spi_hw_config *hwcfg);
static void hwcfg_le_to_cpu(struct ch34x_spi_hw_config *hwcfg);
static bool spicfg_to_hwcfg(struct ch34x_spi_config *spicfg,
			   struct ch34x_spi_hw_config *hwcfg);
static bool ch347spi_init(struct ch34x_device *ch34x_dev,
			  struct ch34x_spi_config *spicfg);
#ifdef SPI_NORMAL_SPEED
static bool ch347spi_change_cs(struct ch34x_device *ch34x_dev, u8 istatus);
static bool ch347spi_set_cs(struct ch34x_device *ch34x_dev, u16 ienable_cs,
			    u16 ics, int iauto_de_cs, int iactive_delay,
			    int ideactive_delay);
#endif

static u8 ch341_spi_swap_byte(const u8 byte)
{
	u8 orig = byte;
	u8 swap = 0;
	int i;

	for (i = 0; i < 8; ++i) {
		swap = swap << 1;
		swap |= (orig & 1);
		orig = orig >> 1;
	}
	return swap;
}

static void ch341_spi_update_io_data(struct ch34x_device *ch34x_dev)
{
	ch34x_dev->bulkout_buf[0] = CH341_CMD_UIO_STREAM;
	ch34x_dev->bulkout_buf[1] = CH341_CMD_UIO_STM_DIR |
				    CH341_SPI_GPIO_MASK;
	ch34x_dev->bulkout_buf[2] =
		CH341_CMD_UIO_STM_OUT |
		(ch34x_dev->spi->gpio_io_data & CH341_SPI_GPIO_MASK);
	ch34x_dev->bulkout_buf[3] = CH341_CMD_UIO_STM_END;

	ch34x_usb_transfer(ch34x_dev, 4, 0);
}

static void ch341_spi_set_cs(struct spi_device *spi, bool active)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	struct ch34x_device *ch34x_dev =
		ch34x_spi_controller_to_dev(spi->controller);
#else
	struct ch34x_device *ch34x_dev =
		ch34x_spi_maser_to_dev(spi->master);
#endif

	if (spi->mode & SPI_NO_CS)
		return;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	if (spi_get_chipselect(spi, 0) >= CH341_SPI_MAX_NUM_DEVICES) {
		dev_err(CH34X_USBDEV,
			"%s: Invalid CS value %d, 0~%d are available\n",
			__func__, spi_get_chipselect(spi, 0),
			CH341_SPI_MAX_NUM_DEVICES - 1);
	}
	if (active)
		ch34x_dev->spi->gpio_io_data &=
			~(1 << spi_get_chipselect(spi, 0));
	else
		ch34x_dev->spi->gpio_io_data |=
			(1 << spi_get_chipselect(spi, 0));
#else
	if (spi->chip_select >= CH341_SPI_MAX_NUM_DEVICES) {
		dev_err(CH34X_USBDEV,
			"%s: Invalid CS value %d, 0~%d are available\n",
			__func__, spi->chip_select,
			CH341_SPI_MAX_NUM_DEVICES - 1);
	}
	if (active)
		ch34x_dev->spi->gpio_io_data &= ~(1 << spi->chip_select);
	else
		ch34x_dev->spi->gpio_io_data |= (1 << spi->chip_select);
#endif

	ch341_spi_update_io_data(ch34x_dev);
}

bool ch347spi_get_hwcfg(struct ch34x_device *ch34x_dev,
			struct ch34x_spi_hw_config *streamcfg)
{
	u8 *io = ch34x_dev->bulkout_buf;
	int len, i;

	i = 0;
	io[i++] = USB20_CMD_INFO_RD;
	io[i++] = 1;
	io[i++] = 0;
	io[i++] = 1;
	len = i;

	if (ch34x_usb_transfer(ch34x_dev, len, 0) != len)
		goto exit;

	len = 26 + 3;

	if (ch34x_usb_transfer(ch34x_dev, 0, len) != len)
		goto exit;

	if (streamcfg) {
		memcpy(streamcfg, ch34x_dev->bulkin_buf + 3, len - 3);
		hwcfg_le_to_cpu(streamcfg);
	}

	return true;

exit:
	return false;
}

bool ch347spi_clockinit(struct ch34x_device *ch34x_dev, u8 index)
{
	u8 *io = ch34x_dev->bulkout_buf;
	int len, i;

	i = 0;
	io[i++] = USB20_CMD_SPI_CLK_INIT;
	io[i++] = 1;
	io[i++] = 0;
	io[i++] = index;
	len = i;

	if (ch34x_usb_transfer(ch34x_dev, len, 0) != len)
		goto exit;

	if (ch34x_usb_transfer(ch34x_dev, 0, len) != len)
		goto exit;

	return true;

exit:
	return false;
}

void hwcfg_cpu_to_le(struct ch34x_spi_hw_config *hwcfg)
{
	hwcfg->spi_rw_interval = __cpu_to_le16(hwcfg->spi_rw_interval);
	hwcfg->spi_initcfg.spi_direction =
		__cpu_to_le16(hwcfg->spi_initcfg.spi_direction);
	hwcfg->spi_initcfg.spi_mode =
		__cpu_to_le16(hwcfg->spi_initcfg.spi_mode);
	hwcfg->spi_initcfg.spi_datasize =
		__cpu_to_le16(hwcfg->spi_initcfg.spi_datasize);
	hwcfg->spi_initcfg.s_spi_cpol =
		__cpu_to_le16(hwcfg->spi_initcfg.s_spi_cpol);
	hwcfg->spi_initcfg.s_spi_cpha =
		__cpu_to_le16(hwcfg->spi_initcfg.s_spi_cpha);
	hwcfg->spi_initcfg.spi_nss =
		__cpu_to_le16(hwcfg->spi_initcfg.spi_nss);
	hwcfg->spi_initcfg.spi_baudrate_scale =
		__cpu_to_le16(hwcfg->spi_initcfg.spi_baudrate_scale);
	hwcfg->spi_initcfg.spi_firstbit =
		__cpu_to_le16(hwcfg->spi_initcfg.spi_firstbit);
	hwcfg->spi_initcfg.spi_crc_poly =
		__cpu_to_le16(hwcfg->spi_initcfg.spi_crc_poly);
}

void hwcfg_le_to_cpu(struct ch34x_spi_hw_config *hwcfg)
{
	hwcfg->spi_rw_interval = __le16_to_cpu(hwcfg->spi_rw_interval);
	hwcfg->spi_initcfg.spi_direction =
		__le16_to_cpu(hwcfg->spi_initcfg.spi_direction);
	hwcfg->spi_initcfg.spi_mode =
		__le16_to_cpu(hwcfg->spi_initcfg.spi_mode);
	hwcfg->spi_initcfg.spi_datasize =
		__le16_to_cpu(hwcfg->spi_initcfg.spi_datasize);
	hwcfg->spi_initcfg.s_spi_cpol =
		__le16_to_cpu(hwcfg->spi_initcfg.s_spi_cpol);
	hwcfg->spi_initcfg.s_spi_cpha =
		__le16_to_cpu(hwcfg->spi_initcfg.s_spi_cpha);
	hwcfg->spi_initcfg.spi_nss =
		__le16_to_cpu(hwcfg->spi_initcfg.spi_nss);
	hwcfg->spi_initcfg.spi_baudrate_scale =
		__le16_to_cpu(hwcfg->spi_initcfg.spi_baudrate_scale);
	hwcfg->spi_initcfg.spi_firstbit =
		__le16_to_cpu(hwcfg->spi_initcfg.spi_firstbit);
	hwcfg->spi_initcfg.spi_crc_poly =
		__le16_to_cpu(hwcfg->spi_initcfg.spi_crc_poly);
}

bool spicfg_to_hwcfg(struct ch34x_spi_config *spicfg,
		    struct ch34x_spi_hw_config *hwcfg)
{
	if (spicfg->imode > 3)
		return false;

	if (spicfg->iclock > 7)
		return false;

	spicfg->ibyteorder &= 0x01;
	hwcfg->spi_initcfg.spi_firstbit = spicfg->ibyteorder ? 0x00 : 0x80;

	switch (spicfg->imode) {
	case 0:
		hwcfg->spi_initcfg.s_spi_cpha = SPI_CPHA_1Edge;
		hwcfg->spi_initcfg.s_spi_cpol = SPI_CPOL_Low;
		break;
	case 1:
		hwcfg->spi_initcfg.s_spi_cpha = SPI_CPHA_2Edge;
		hwcfg->spi_initcfg.s_spi_cpol = SPI_CPOL_Low;
		break;
	case 2:
		hwcfg->spi_initcfg.s_spi_cpha = SPI_CPHA_1Edge;
		hwcfg->spi_initcfg.s_spi_cpol = SPI_CPOL_High;
		break;
	case 3:
		hwcfg->spi_initcfg.s_spi_cpha = SPI_CPHA_2Edge;
		hwcfg->spi_initcfg.s_spi_cpol = SPI_CPOL_High;
		break;
	default:
		hwcfg->spi_initcfg.s_spi_cpha = SPI_CPHA_2Edge;
		hwcfg->spi_initcfg.s_spi_cpol = SPI_CPOL_High;
		break;
	}

	hwcfg->spi_initcfg.spi_baudrate_scale = spicfg->iclock * 8;
	hwcfg->spi_outdef = spicfg->ispi_out_def;
	hwcfg->spi_rw_interval = spicfg->ispi_rw_interval;

	if (spicfg->cs0_polar)
		hwcfg->misc_cfg |= 0x80;
	else
		hwcfg->misc_cfg &= ~0x80;

	if (spicfg->cs1_polar)
		hwcfg->misc_cfg |= 0x40;
	else
		hwcfg->misc_cfg &= ~0x40;

	hwcfg_cpu_to_le(hwcfg);

	return true;
}

bool ch347spi_init(struct ch34x_device *ch34x_dev, struct ch34x_spi_config *spicfg)
{
	u8 *io = ch34x_dev->bulkout_buf;
	struct ch34x_spi_hw_config hwcfg = { { 0 }, 0 };
	int len, i;

	if (!ch347spi_get_hwcfg(ch34x_dev, &hwcfg))
		return false;

	if (!spicfg_to_hwcfg(spicfg, &hwcfg))
		return false;

	i = 0;
	io[i++] = USB20_CMD_SPI_INIT;
	len = sizeof(struct ch34x_spi_hw_config);
	io[i++] = (u8)(len & 0xFF);
	io[i++] = (u8)((len >> 8) & 0xFF);
	memcpy(&io[i], &hwcfg, len);
	len += i;

	if (ch34x_usb_transfer(ch34x_dev, len, 0) == len) {
		len = USB20_CMD_HEADER + 1;
		if (ch34x_usb_transfer(ch34x_dev, 0, len) == len) {
			if (ch34x_dev->bulkin_buf[0] != USB20_CMD_SPI_INIT)
				return false;
			if (ch34x_dev->bulkin_buf[USB20_CMD_HEADER] == 0) {
				ch34x_dev->spi->spicfg = *spicfg;
				return true;
			}
		}
	}

	return false;
}

#ifdef SPI_NORMAL_SPEED
bool ch347spi_set_cs(struct ch34x_device *ch34x_dev, u16 ienable_cs,
		     u16 ics, int iauto_de_cs, int iactive_delay,
		     int ideactive_delay)
{
	u8 *io = ch34x_dev->bulkout_buf;
	int len, i;

	/* Illegal parameter */
	if ((ienable_cs & 0x0101) == 0)
		return false;

	i = 0;
	io[i++] = USB20_CMD_SPI_CONTROL;
	i += 2; /* Reserved for length */

	/* CS0 Setting */
	io[i] = 0;
	if ((ienable_cs & 0xFF))
		io[i] |= 0x80; /* CS0 enable */

	if ((ics & 0x01) == SET_CS)
		io[i] &= 0xBF; /* Set CS0 */
	else
		io[i] |= 0x40; /* Cancel CS0 */

	if ((iauto_de_cs & 0xFF))
		io[i] |= 0x20; /* Undo CS0 after operation */
	i++;
	io[i++] = (u8)(iactive_delay & 0xFF);
	io[i++] = (u8)((iactive_delay >> 8) & 0xFF);
	io[i++] = (u8)(ideactive_delay & 0xFF);
	io[i++] = (u8)((ideactive_delay >> 8) & 0xFF);

	/* CS1 Setting */
	io[i] = 0;
	if ((ienable_cs & 0xFF00))
		io[i] |= 0x80; /* CS1 enable */

	if ((ics & 0x0100) == SET_CS)
		io[i] &= 0xBF; /* Set CS1 */
	else
		io[i] |= 0x40; /* Cancel CS1 */

	if ((iauto_de_cs & 0xFF00))
		io[i] |= 0x20; /* Undo CS1 after operation */
	i++;
	io[i++] = (u8)((iactive_delay >> 16) & 0xFF);
	io[i++] = (u8)((iactive_delay >> 24) & 0xFF);
	io[i++] = (u8)((ideactive_delay >> 16) & 0xFF);
	io[i++] = (u8)((ideactive_delay >> 24) & 0xFF);

	io[1] = (u8)((i - 3) & 0xFF);
	io[2] = (u8)(((i - 3) >> 8) & 0xFF);

	len = i;
	if (ch34x_usb_transfer(ch34x_dev, len, 0) != len)
		return false;

	return true;
}

bool ch347spi_change_cs(struct ch34x_device *ch34x_dev, u8 istatus)
{
	u16 ienable_cs;
	u16 ics;
	int iauto_de_cs;
	int iactive_delay;
	int ideactive_delay;

	iauto_de_cs = ch34x_dev->spi->spicfg.iauto_de_cs;
	iactive_delay = ch34x_dev->spi->spicfg.iactive_delay;
	ideactive_delay = ch34x_dev->spi->spicfg.ideactive_delay;
	ics = istatus;

	/* CS1 selected */
	if (ch34x_dev->spi->spicfg.ics & 0x8000) {
		ienable_cs = 0x0100;
		ics = (ics << 8) & 0xFF00;
		iauto_de_cs = (iauto_de_cs << 8) & 0xFF00;
		iactive_delay = (iactive_delay << 16) & 0xFFFF0000;
		ideactive_delay = (ideactive_delay << 16) & 0xFFFF0000;
	} else
		ienable_cs = 0x01;

	return ch347spi_set_cs(ch34x_dev, ienable_cs, ics, iauto_de_cs,
			       iactive_delay, ideactive_delay);
}

static bool ch347_spi_set_cs(struct spi_device *spi, bool active)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	struct ch34x_device *ch34x_dev =
		ch34x_spi_controller_to_dev(spi->controller);
#else
	struct ch34x_device *ch34x_dev =
		ch34x_spi_maser_to_dev(spi->master);
#endif

	if (spi->mode & SPI_NO_CS)
		return true;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	if (spi_get_chipselect(spi, 0) >= CH347_SPI_MAX_NUM_DEVICES) {
		dev_err(CH34X_USBDEV,
			"%s: Invalid CS value %d, 0~%d are available\n",
			__func__, spi_get_chipselect(spi, 0),
			CH347_SPI_MAX_NUM_DEVICES - 1);
	}

	if (spi_get_chipselect(spi, 0) == 0)
		ch34x_dev->spi->spicfg.ics = 0x80;
	else
		ch34x_dev->spi->spicfg.ics = 0x80 << 8;
#else
	if (spi->chip_select >= CH347_SPI_MAX_NUM_DEVICES) {
		dev_err(CH34X_USBDEV,
			"%s: Invalid CS value %d, 0~%d are available\n",
			__func__, spi->chip_select,
			CH347_SPI_MAX_NUM_DEVICES - 1);
	}

	if (spi->chip_select == 0)
		ch34x_dev->spi->spicfg.ics = 0x80;
	else
		ch34x_dev->spi->spicfg.ics = 0x80 << 8;
#endif

	return ch347spi_change_cs(ch34x_dev, active ? 0x00 : 0x01);
}
#endif

/* Implementation of bit banging protocol uses following IOs to be compatible
 * with the hardware SPI interface
 *
 *   D7     D6     D5     D4     D3     D2     D1     D0
 *   MISO   IN2    MOSI   OUT2   SCK    CS1    CS0    CS0
 *
 * CPOL=0, CPHA=0   data must be stable while clock is high, can be changed while clock is low
 * mode0            data sampled on raising clock edge
 *
 * CPOL=0, CPHA=1   data must be stable while clock is low, can be changed while clock is high
 * mode1            data sampled on falling clock edge
 *
 * CPOL=1, CPHA=0   data must be stable while clock is low, can be changed while clock is high
 * mode2            data sampled on falling clock edge
 *
 * CPOL=1, CPHA=1   data must be stable while clock is high, can be changed while clock is low
 * mode3            data sampled on raising clock edge
 */
static int ch341_spi_bitbang(struct ch34x_device *ch34x_dev,
			     struct spi_device *spi, const u8 *tx, u8 *rx,
			     int len)
{
	u8 byte, bit;
	u8 *io = ch34x_dev->bulkout_buf;
	int result = 0;
	int k = 0;
	int i, b;
	u8 SCK_H = SCK_BIT;
	u8 SCK_L = 0;
	u8 CPOL = (spi->mode & SPI_CPOL) ? SCK_BIT : 0;
	u8 CS_MASK = ch34x_dev->spi->gpio_io_data &
		     ((1 << CH341_SPI_MAX_NUM_DEVICES) - 1);
	u8 DATA = ch34x_dev->spi->gpio_io_data & CH341_SPI_GPIO_MASK;

	u8 mode = spi->mode & SPI_MODE_3;
	bool lsb = spi->mode & SPI_LSB_FIRST;

	/* Mask SPI GPIO data */
	DATA &= ~MOSI_BIT & ~SCK_BIT & ~CS_MASK;

	for (b = 0; b < len; b++) {
		k = 0;
		io[k++] = CH341_CMD_UIO_STREAM;

		byte = lsb ? ch341_spi_swap_byte(tx[b]) : tx[b];
		for (i = 0; i < 8; i++) {
			bit = byte & 0x80 ? MOSI_BIT : 0; /* LSB first */
			byte <<= 1;

			if (mode == SPI_MODE_0 || mode == SPI_MODE_3) {
				/* Set SCK=LOW, set MOSI */
				io[k++] = CH341_CMD_UIO_STM_OUT | DATA |
					  CS_MASK | SCK_L | bit;
				/* Set SCK=HIGH, keep MOSI */
				io[k++] = CH341_CMD_UIO_STM_OUT | DATA |
					  CS_MASK | SCK_H | bit;
			} else {
				/* Set SCK=HIGH, set MOSI */
				io[k++] = CH341_CMD_UIO_STM_OUT | DATA |
					  CS_MASK | SCK_H | bit;
				/* Set SCK=LOW, keep MOSI */
				io[k++] = CH341_CMD_UIO_STM_OUT | DATA |
					  CS_MASK | SCK_L | bit;
			}
			/* Read MISO */
			io[k++] = CH341_CMD_UIO_STM_IN;
		}
		/* SCK=CPOL, MOSI=LOW */
		io[k++] = CH341_CMD_UIO_STM_OUT | DATA | CS_MASK | CPOL;
		io[k++] = CH341_CMD_UIO_STM_END;
		if ((result = ch34x_usb_transfer(ch34x_dev, k,
						 8)) < 0)
			return result;

		byte = 0;
		for (i = 0; i < 8; i++) {
			byte = byte << 1;
			byte = byte |
			       ((ch34x_dev->bulkin_buf[i] & MISO_BIT) ? 1 :
									0);
		}
		rx[b] = lsb ? ch341_spi_swap_byte(byte) : byte;
	}

	return 0;
}

static int ch341_spi_native(struct ch34x_device *ch34x_dev,
			    struct spi_device *spi, const u8 *tx, u8 *rx,
			    int len)
{
	bool lsb = spi->mode & SPI_LSB_FIRST;
	int bytes_to_copy;
	int result = 0;
	int i;

	while (len) {
		bytes_to_copy = min(len, CH341_USB_MAX_BULK_SIZE - 1);

		/* Fill output buffer with command and output data, controller expects lsb first */
		ch34x_dev->bulkout_buf[0] = CH341_CMD_SPI_STREAM;
		if (lsb) {
			memcpy(ch34x_dev->bulkout_buf + 1, tx,
			       bytes_to_copy);
		} else {
			for (i = 0; i < bytes_to_copy; i++)
				ch34x_dev->bulkout_buf[i + 1] =
					ch341_spi_swap_byte(tx[i]);
		}
		tx += bytes_to_copy;

		result = ch34x_usb_transfer(ch34x_dev,
					    bytes_to_copy + 1,
					    bytes_to_copy);
		if (result < 0)
			break;

		if (result != bytes_to_copy) {
			result = -EIO;
			break;
		}

		if (rx) {
			/* Fill input data with input buffer, controller delivers lsb first */
			if (lsb) {
				memcpy(rx, ch34x_dev->bulkin_buf,
				       bytes_to_copy);
			} else {
				for (i = 0; i < bytes_to_copy; i++)
					rx[i] = ch341_spi_swap_byte(
						ch34x_dev->bulkin_buf[i]);
			}
			rx += bytes_to_copy;
		}

		len -= bytes_to_copy;
		result = 0;
	}
	return result;
}

static int ch347_spi_native(struct ch34x_device *ch34x_dev,
			    struct spi_device *spi, const u8 *tx, u8 *rx,
			    int len)
{
	int bytes_to_copy;
	int result = 0;

	if (!tx && !rx) {
		dev_err(&spi->dev, "No buffer for transfer\n");
		return -EINVAL;
	}

	/* SPI output only */
	if (tx && rx) {
		while (len) {
			bytes_to_copy = min(len, CH347_SPI_MAX_BULK_SIZE);

			/* Fill output buffer with command and output data */
			ch34x_dev->bulkout_buf[0] = USB20_CMD_SPI_RD_WR;
			ch34x_dev->bulkout_buf[1] = (u8)bytes_to_copy;
			ch34x_dev->bulkout_buf[2] =
				(u8)(bytes_to_copy >> 8);
			memcpy(ch34x_dev->bulkout_buf + USB20_CMD_HEADER,
			       tx, bytes_to_copy);
			tx += bytes_to_copy;

			result = ch34x_usb_transfer(
				ch34x_dev,
				bytes_to_copy + USB20_CMD_HEADER, 0);
			if (result != (bytes_to_copy + USB20_CMD_HEADER)) {
				result = -EIO;
				goto exit;
			}

			result = ch34x_usb_transfer(
				ch34x_dev, 0,
				bytes_to_copy + USB20_CMD_HEADER);
			if ((result !=
			     (bytes_to_copy + USB20_CMD_HEADER)) ||
			    (ch34x_dev->bulkin_buf[0] !=
			     USB20_CMD_SPI_RD_WR)) {
				result = -EIO;
				goto exit;
			}
			/* Fill input data with input buffer */
			memcpy(rx,
			       ch34x_dev->bulkin_buf + USB20_CMD_HEADER,
			       bytes_to_copy);
			rx += bytes_to_copy;
			len -= bytes_to_copy;
			result = 0;
		}
	} else if (tx) {
		while (len) {
			bytes_to_copy = min(len, CH347_SPI_MAX_BULK_SIZE);

			/* Fill output buffer with command and output data */
			ch34x_dev->bulkout_buf[0] = USB20_CMD_SPI_BLCK_WR;
			ch34x_dev->bulkout_buf[1] = (u8)bytes_to_copy;
			ch34x_dev->bulkout_buf[2] =
				(u8)(bytes_to_copy >> 8);
			memcpy(ch34x_dev->bulkout_buf + USB20_CMD_HEADER,
			       tx, bytes_to_copy);
			tx += bytes_to_copy;

			result = ch34x_usb_transfer(
				ch34x_dev,
				bytes_to_copy + USB20_CMD_HEADER, 0);
			if (result != (bytes_to_copy + USB20_CMD_HEADER)) {
				result = -EIO;
				goto exit;
			}

			result = ch34x_usb_transfer(ch34x_dev, 0,
						    USB20_CMD_HEADER + 1);
			if ((result != (USB20_CMD_HEADER + 1)) ||
			    (ch34x_dev->bulkin_buf[USB20_CMD_HEADER] !=
			     0x00)) {
				result = -EIO;
				goto exit;
			}

			len -= bytes_to_copy;
			result = 0;
		}
	} else if (rx) {
		bytes_to_copy = 0x04;

		/* Fill output buffer with command and output data */
		ch34x_dev->bulkout_buf[0] = USB20_CMD_SPI_BLCK_RD;
		ch34x_dev->bulkout_buf[1] = 0x04;
		ch34x_dev->bulkout_buf[2] = 0x00;
		ch34x_dev->bulkout_buf[3] = (u8)len;
		ch34x_dev->bulkout_buf[4] = (u8)(len >> 8);
		ch34x_dev->bulkout_buf[5] = (u8)(len >> 16);
		ch34x_dev->bulkout_buf[6] = (u8)(len >> 24);

		result = ch34x_usb_transfer(
			ch34x_dev,
			bytes_to_copy + USB20_CMD_HEADER, 0);
		if (result != (bytes_to_copy + USB20_CMD_HEADER)) {
			result = -EIO;
			goto exit;
		}

		while (len) {
			bytes_to_copy = min(len, CH347_SPI_MAX_BULK_SIZE);

			result = ch34x_usb_transfer(
				ch34x_dev, 0,
				bytes_to_copy + USB20_CMD_HEADER);
			if ((result !=
			     (bytes_to_copy + USB20_CMD_HEADER)) ||
			    (ch34x_dev->bulkin_buf[0] !=
			     USB20_CMD_SPI_BLCK_RD)) {
				result = -EIO;
				goto exit;
			}
			/* Fill input data with input buffer */
			memcpy(rx,
			       ch34x_dev->bulkin_buf + USB20_CMD_HEADER,
			       bytes_to_copy);
			rx += bytes_to_copy;

			len -= bytes_to_copy;
			result = 0;
		}
	}

exit:
	return result;
}

#ifdef SPI_MEDIUM_SPEED
static int ch347_spi_native_dma(struct ch34x_device *ch34x_dev,
				struct spi_device *spi, bool cs_start,
				bool cs_stop, const u8 *tx, u8 *rx,
				int len)
{
	int bytes_to_copy;
	int result = 0;
	bool first_packet = true;
	int total_len = len;

	if (!tx) {
		dev_err(&spi->dev, "No buffer for transfer\n");
		return -EINVAL;
	}

	if (!tx && !rx) {
		dev_err(&spi->dev, "No buffer for transfer\n");
		return -EINVAL;
	}

	while (total_len) {
		bytes_to_copy = min(total_len, CH347_SPI_MAX_BULK_SIZE);

		/* Fill output buffer with command and output data */
		ch34x_dev->bulkout_buf[0] = USB20_CMD_SPI_RD_WR;
		ch34x_dev->bulkout_buf[1] = (u8)bytes_to_copy;
		ch34x_dev->bulkout_buf[2] = (u8)(bytes_to_copy >> 8) &
					    0x0F;
		memcpy(ch34x_dev->bulkout_buf + USB20_CMD_HEADER, tx,
		       bytes_to_copy);
		tx += bytes_to_copy;

		if (first_packet) {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
			if (spi_get_chipselect(spi, 0) == 0) {
#else
			if (spi->chip_select == 0) {
#endif
				if (cs_start)
					ch34x_dev->bulkout_buf[2] |=
						BIT(7);
			} else {
				if (cs_start)
					ch34x_dev->bulkout_buf[2] |=
						BIT(5);
			}
		}

		if (total_len == bytes_to_copy) {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
			if (spi_get_chipselect(spi, 0) == 0) {
#else
			if (spi->chip_select == 0) {
#endif
				if (cs_stop)
					ch34x_dev->bulkout_buf[2] |=
						BIT(6);
			} else {
				if (cs_stop)
					ch34x_dev->bulkout_buf[2] |=
						BIT(4);
			}
		}

		result = ch34x_usb_transfer(
			ch34x_dev,
			bytes_to_copy + USB20_CMD_HEADER, 0);
		if (result != (bytes_to_copy + USB20_CMD_HEADER)) {
			result = -EIO;
			goto exit;
		}

		result = ch34x_usb_transfer(ch34x_dev, 0,
					    bytes_to_copy +
						    USB20_CMD_HEADER);
		if ((result != (bytes_to_copy + USB20_CMD_HEADER)) ||
		    (ch34x_dev->bulkin_buf[0] != USB20_CMD_SPI_RD_WR)) {
			result = -EIO;
			goto exit;
		}
		/* Fill input data with input buffer */
		memcpy(rx, ch34x_dev->bulkin_buf + USB20_CMD_HEADER,
		       bytes_to_copy);
		rx += bytes_to_copy;
		total_len -= bytes_to_copy;
		first_packet = false;
		result = 0;
	}
exit:
	return result;
}
#endif

static int ch34x_spi_transfer_one(struct ch34x_device *ch34x_dev,
				  struct spi_device *spi,
				  struct spi_transfer *t)
{
	int result;

	if (!ch34x_dev || !spi || !t)
		return -EIO;

	if (ch34x_dev->chiptype == CHIP_CH341) {
		if (spi->mode & SPI_MODE_3) {
			/* Use slow bitbang implementation for SPI_MODE_1, SPI_MODE_2 and SPI_MODE_3 */
			result = ch341_spi_bitbang(ch34x_dev, spi,
						   t->tx_buf, t->rx_buf,
						   t->len);
		} else {
			/* Otherwise the faster hardware implementation */
			result = ch341_spi_native(ch34x_dev, spi,
						  t->tx_buf, t->rx_buf,
						  t->len);
		}
	} else {
		result = ch347_spi_native(ch34x_dev, spi, t->tx_buf,
					  t->rx_buf, t->len);
	}

	return result;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
static int ch341_spi_transfer_one_message(struct spi_controller *ctrl,
					  struct spi_message *msg)
{
	struct ch34x_device *ch34x_dev = ch34x_spi_controller_to_dev(ctrl);
#else
static int ch341_spi_transfer_one_message(struct spi_master *ctrl,
					  struct spi_message *msg)
{
	struct ch34x_device *ch34x_dev = ch34x_spi_maser_to_dev(ctrl);
#endif
	struct spi_transfer *xfer;
	bool keep_cs = false;
	bool cpol = msg->spi->mode & SPI_CPOL;
	int ret = 0;

	mutex_lock(&ch34x_dev->io_mutex);

	if (ch34x_dev->spi->last_cpol != cpol) {
		ch34x_dev->spi->last_cpol = cpol;
		ch34x_dev->spi->gpio_io_data =
			(ch34x_dev->spi->gpio_io_data & ~SCK_BIT) |
			(cpol ? SCK_BIT : 0);
		ch341_spi_update_io_data(ch34x_dev);
	}

	ch341_spi_set_cs(msg->spi, true);

	list_for_each_entry(xfer, &msg->transfers, transfer_list) {
		if ((xfer->tx_buf || xfer->rx_buf) && xfer->len) {
			reinit_completion(&ctrl->xfer_completion);
			ret = ch34x_spi_transfer_one(ch34x_dev, msg->spi,
						     xfer);
			if (ret < 0) {
				dev_err(&msg->spi->dev,
					"SPI transfer failed: %d\n", ret);
				goto out;
			}
		} else {
			if (xfer->len)
				dev_err(&msg->spi->dev,
					"Bufferless transfer has length %u\n",
					xfer->len);
		}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 5, 0)
		spi_transfer_delay_exec(xfer);
#else
		if (xfer->delay_usecs)
			udelay(xfer->delay_usecs);
#endif

		if (xfer->cs_change) {
			if (list_is_last(&xfer->transfer_list,
					 &msg->transfers)) {
				keep_cs = true;
			} else {
				ch341_spi_set_cs(msg->spi, false);
				udelay(10);
				ch341_spi_set_cs(msg->spi, true);
			}
		}

		msg->actual_length += xfer->len;
	}

out:
	if (ret != 0 || !keep_cs)
		ch341_spi_set_cs(msg->spi, false);

	mutex_unlock(&ch34x_dev->io_mutex);

	if (msg->status == -EINPROGRESS)
		msg->status = ret;

	spi_finalize_current_message(ctrl);

	return ret;
}

#ifdef SPI_QUICK_SPEED
static int ch347_spi_build_packet(struct ch34x_device *ch34x_dev,
				  struct spi_device *spi,
				  struct spi_transfer *t)
{
	const u8 *tx = t->tx_buf;
	int len = t->len;

	/* SPI output only */
	if (tx) {
		/* Fill output buffer with command and output data */
		memcpy(ch34x_dev->bulkout_buf + ch34x_dev->spi->windex, tx,
		       len);
		ch34x_dev->spi->windex += len;
	} else {
		dev_err(&spi->dev, "Error transfer has null tx\n");
		return -EIO;
	}

	return len;
}
#endif

static int ch347_spi_transfer_setup(struct ch34x_device *ch34x_dev,
				    struct spi_transfer *first_xfer)
{
	u8 clock_index = 0;
	int i, j, ret = 0;
	u8 scale;
	int clk_table0[] = { 60e6,    48e6,   36e6,    30e6,   28e6,
			     24e6,    18e6,   15e6,    14e6,   12e6,
			     9e6,     75e5,   7e6,     6e6,    45e5,
			     375e4,   35e5,   3e6,     225e4,  1875e3,
			     175e4,   15e5,   1125e3,  9375e2, 875e3,
			     750e3,   5625e2, 46875e1, 4375e2, 375e3,
			     28125e1, 21875e1 };
	int clk_table1[] = {
		28e6, 14e6, 7e6,  35e5, 175e4, 875e3,  4375e2, 21875e1,
		72e6, 36e6, 18e6, 9e6,	45e5,  225e4,  1125e3, 5625e2,
		48e6, 24e6, 12e6, 6e6,	3e6,   15e5,   750e3,  375e3,
		60e6, 30e6, 15e6, 75e5, 375e4, 1875e3, 9375e2, 46875e1,
	};

	if ((!first_xfer->tx_buf && !first_xfer->rx_buf) ||
	    (first_xfer->len <= 0) ||
	    (first_xfer->len > CH34X_SPI_MAX_XFER_SIZE)) {
		dev_err(&ch34x_dev->spi->controller->dev,
			"%s Invalid xfer. len:%d\n", __func__,
			first_xfer->len);
		ret = -EPROTO;
		goto out;
	}

	if ((first_xfer->speed_hz > 0) &&
	    (first_xfer->speed_hz != ch34x_dev->spi->cur_speed_hz)) {
		ch34x_dev->spi->cur_speed_hz = first_xfer->speed_hz;

		for (i = 0; i < sizeof(clk_table0) / sizeof(int); i++) {
			if (clk_table0[i] <= ch34x_dev->spi->cur_speed_hz) {
				for (j = 0;
				     j < sizeof(clk_table1) / sizeof(int);
				     j++) {
					if (clk_table0[i] == clk_table1[j])
						break;
				}
				clock_index = j / 8 + 1;
				scale = clk_table1[j] /
					clk_table1[clock_index * 8 - 1];
				if (clock_index == 2)
					clock_index = 5;
				ch34x_dev->spi->spicfg.iclock = 7;
				while (scale / 2) {
					ch34x_dev->spi->spicfg.iclock--;
					scale /= 2;
				}
				break;
			}
		}

		if ((ch34x_dev->chiptype == CHIP_CH347T &&
		     ch34x_dev->firmver >= 0x0341) ||
		    (ch34x_dev->chiptype == CHIP_CH347F)) {
			/* Init SPI interface */
			if (ch347spi_clockinit(ch34x_dev, clock_index) ==
			    false) {
				dev_err(CH34X_USBDEV,
					"%s: Failed to init SPI clock.\n",
					__func__);
				ret = -EPROTO;
				goto out;
			} else
				ret = 0;
		}

		/* Init SPI interface */
		if (ch347spi_init(ch34x_dev, &ch34x_dev->spi->spicfg) ==
		    false) {
			dev_err(CH34X_USBDEV,
				"%s: Failed to init SPI interface.\n",
				__func__);
			ret = -1;
		} else
			ret = 0;
	}
out:
	return ret;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
static int ch347_spi_transfer_one_message(struct spi_controller *ctrl,
					  struct spi_message *msg)
#else
static int ch347_spi_transfer_one_message(struct spi_master *ctrl,
					  struct spi_message *msg)
#endif
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	struct ch34x_device *ch34x_dev = ch34x_spi_controller_to_dev(ctrl);
#else
	struct ch34x_device *ch34x_dev = ch34x_spi_maser_to_dev(ctrl);
#endif
	struct spi_transfer *xfer;
	struct spi_transfer *first_xfer;
	int ret = 0;

	mutex_lock(&ch34x_dev->io_mutex);

	first_xfer = list_first_entry(&msg->transfers, struct spi_transfer,
				      transfer_list);
	ret = ch347_spi_transfer_setup(ch34x_dev, first_xfer);
	if (ret < 0)
		goto out;

#if defined(SPI_NORMAL_SPEED)
	bool keep_cs = false;
	ch347_spi_set_cs(msg->spi, true);

	list_for_each_entry(xfer, &msg->transfers, transfer_list) {
		if ((xfer->tx_buf == NULL && xfer->rx_buf == NULL) ||
		    (xfer->len <= 0) ||
		    (xfer->len > CH34X_SPI_MAX_XFER_SIZE)) {
			dev_err(&msg->spi->dev,
				"Illegal transfer, len:%d\n", xfer->len);
			goto out1;
		}

		reinit_completion(&ctrl->xfer_completion);
		ret = ch34x_spi_transfer_one(ch34x_dev, msg->spi, xfer);
		if (ret < 0) {
			dev_err(&msg->spi->dev,
				"SPI transfer failed: %d\n", ret);
			goto out1;
		}

		if (msg->status != -EINPROGRESS)
			goto out1;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 5, 0)
		spi_transfer_delay_exec(xfer);
#else
		if (xfer->delay_usecs)
			udelay(xfer->delay_usecs);
#endif

		if (xfer->cs_change) {
			if (list_is_last(&xfer->transfer_list,
					 &msg->transfers)) {
				keep_cs = true;
			} else {
				ch347_spi_set_cs(msg->spi, false);
				udelay(10);
				ch347_spi_set_cs(msg->spi, true);
			}
		}
		msg->actual_length += xfer->len;
	}
out1:
	if (ret != 0 || !keep_cs)
		ch347_spi_set_cs(msg->spi, false);
#elif defined(SPI_MEDIUM_SPEED)
	bool cs_start = true;
	bool cs_stop = false;

	if ((ch34x_dev->chiptype == CHIP_CH347T &&
	     ch34x_dev->firmver >= 0x0341) ||
	    ch34x_dev->chiptype == CHIP_CH347F) {
		list_for_each_entry(xfer, &msg->transfers, transfer_list) {
			if ((xfer->tx_buf == NULL &&
			     xfer->rx_buf == NULL) ||
			    (xfer->len <= 0) ||
			    (xfer->len > CH34X_SPI_MAX_XFER_SIZE)) {
				dev_err(&msg->spi->dev,
					"Illegal transfer, len:%d\n",
					xfer->len);
				goto out;
			}

			reinit_completion(&ctrl->xfer_completion);
			if (list_is_last(&xfer->transfer_list,
					 &msg->transfers)) {
				if (xfer->cs_change)
					cs_stop =
						false; /* Keep cs active when this xfer ends */
				else
					cs_stop =
						true; /* Deactive cs when this xfer ends */
			} else {
				if (xfer->cs_change)
					cs_stop =
						true; /* Deactive cs when this xfer ends */
				else
					cs_stop =
						false; /* Keep cs active when this xfer ends */
			}

			ret = ch347_spi_native_dma(
				ch34x_dev, msg->spi, cs_start, cs_stop,
				xfer->tx_buf, xfer->rx_buf, xfer->len);
			if (ret < 0) {
				dev_err(&msg->spi->dev,
					"SPI transfer failed: %d\n", ret);
				goto out;
			}
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 5, 0)
			spi_transfer_delay_exec(xfer);
#else
			if (xfer->delay_usecs)
				udelay(xfer->delay_usecs);
#endif
			if (list_is_last(&xfer->transfer_list,
					 &msg->transfers)) {
			} else {
				if (xfer->cs_change)
					cs_start =
						true; /* Active cs when next xfer starts */
				else
					cs_start =
						false; /* Keep cs when next xfer starts */
			}

			if (msg->status != -EINPROGRESS)
				goto out;
			msg->actual_length += xfer->len;
		}
	} else {
		dev_err(&msg->spi->dev,
			"CH347T firmware too old for SPI_MEDIUM_SPEED\n");
		ret = -EOPNOTSUPP;
	}
#elif defined(SPI_QUICK_SPEED)
	int bytes_to_xfer = 0;
	int bytes_to_copy;
	u8 *rbuf;

	if ((ch34x_dev->chiptype == CHIP_CH347T &&
	     ch34x_dev->firmver >= 0x0341) ||
	    ch34x_dev->chiptype == CHIP_CH347F) {
		rbuf = kmalloc(CH347_SPI_MAX_BULK_SIZE, GFP_KERNEL);
		if (!rbuf) {
			ret = -ENOMEM;
			goto out;
		}

		ch34x_dev->bulkout_buf[0] = USB20_CMD_SPI_RD_WR;
		bytes_to_xfer += USB20_CMD_HEADER;
		ch34x_dev->spi->windex = USB20_CMD_HEADER;

		list_for_each_entry(xfer, &msg->transfers, transfer_list) {
			if ((xfer->tx_buf || xfer->rx_buf) && xfer->len) {
				bytes_to_copy = ch347_spi_build_packet(
					ch34x_dev, msg->spi, xfer);
				if (bytes_to_copy < 0) {
					ret = -EIO;
					goto out;
				}
				bytes_to_xfer += bytes_to_copy;
			} else {
				if (xfer->len)
					dev_err(&msg->spi->dev,
						"Bufferless transfer has length %u\n",
						xfer->len);
			}
			if (msg->status != -EINPROGRESS) {
				goto out;
			}
		}

		if (bytes_to_xfer > CH347_SPI_MAX_BULK_SIZE) {
			dev_err(&msg->spi->dev,
				"%s xfer total length: %d too long.\n",
				__func__, bytes_to_xfer);
			ret = -EPROTO;
			goto out;
		}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
		if (spi_get_chipselect(msg->spi, 0) == 0) {
#else
		if (msg->spi->chip_select == 0) {
#endif
			ch34x_dev->bulkout_buf[1] =
				(u8)(bytes_to_xfer - USB20_CMD_HEADER);
			ch34x_dev->bulkout_buf[2] =
				(u8)((bytes_to_xfer - USB20_CMD_HEADER) >>
				     8) |
				BIT(7) | BIT(6);
		} else {
			ch34x_dev->bulkout_buf[1] =
				(u8)(bytes_to_xfer - USB20_CMD_HEADER);
			ch34x_dev->bulkout_buf[2] =
				(u8)((bytes_to_xfer - USB20_CMD_HEADER) >>
				     8) |
				BIT(5) | BIT(4);
		}

		ret = ch34x_usb_transfer(ch34x_dev, bytes_to_xfer,
					 0);
		if (ret != bytes_to_xfer) {
			ret = -EIO;
			goto out;
		}

		ret = ch34x_usb_transfer(ch34x_dev, 0,
					 bytes_to_xfer);
		if (ret != bytes_to_xfer) {
			ret = -EIO;
			goto out;
		}

		/* Fill input data with input buffer */
		if (ch34x_dev->bulkin_buf[0] != USB20_CMD_SPI_RD_WR) {
			ret = -EIO;
			goto out;
		}
		/* Fill input data with input buffer */
		memcpy(rbuf, ch34x_dev->bulkin_buf + USB20_CMD_HEADER,
		       bytes_to_xfer - USB20_CMD_HEADER);

		list_for_each_entry(xfer, &msg->transfers, transfer_list) {
			if ((xfer->tx_buf || xfer->rx_buf) && xfer->len) {
				reinit_completion(&ctrl->xfer_completion);
				memcpy(xfer->rx_buf,
				       rbuf + msg->actual_length,
				       xfer->len);
			} else {
				if (xfer->len)
					dev_err(&msg->spi->dev,
						"Bufferless transfer has length %u\n",
						xfer->len);
			}

			if (msg->status != -EINPROGRESS) {
				goto out;
			}

			msg->actual_length += xfer->len;

			ret = 0;
		}
	}
#endif

out:
	mutex_unlock(&ch34x_dev->io_mutex);

	if (msg->status == -EINPROGRESS)
		msg->status = ret;

	spi_finalize_current_message(ctrl);

#ifdef SPI_QUICK_SPEED
	if (rbuf)
		kfree(rbuf);
#endif

	return ret;
}

static int ch341_spi_setup(struct spi_device *spi)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	struct ch34x_device *ch34x_dev =
		ch34x_spi_controller_to_dev(spi->controller);
#else
	struct ch34x_device *ch34x_dev =
		ch34x_spi_maser_to_dev(spi->master);
#endif

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	u8 cs_mask = (1 << spi_get_chipselect(spi, 0));
#else
	u8 cs_mask = (1 << spi->chip_select);
#endif

	mutex_lock(&ch34x_dev->io_mutex);

	if (!(ch34x_dev->spi->gpio_io_data & cs_mask)) {
		ch34x_dev->spi->gpio_io_data |= cs_mask;
		ch341_spi_update_io_data(ch34x_dev);
	}

	mutex_unlock(&ch34x_dev->io_mutex);

	return 0;
}

static int ch347_spi_setup(struct spi_device *spi)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	struct spi_controller *controller = spi->controller;
	struct ch34x_device *ch34x_dev =
		ch34x_spi_controller_to_dev(spi->controller);
#else
	struct spi_master *master = spi->master;
	struct ch34x_device *ch34x_dev =
		ch34x_spi_maser_to_dev(spi->master);
#endif

	struct ch34x_spi_config spicfg = { 0 };
	u8 scale = 1;
	int ret;
	int i, j;
	u8 clock_index = 0;
	int clk_table0[] = { 60e6,    48e6,   36e6,    30e6,   28e6,
			     24e6,    18e6,   15e6,    14e6,   12e6,
			     9e6,     75e5,   7e6,     6e6,    45e5,
			     375e4,   35e5,   3e6,     225e4,  1875e3,
			     175e4,   15e5,   1125e3,  9375e2, 875e3,
			     750e3,   5625e2, 46875e1, 4375e2, 375e3,
			     28125e1, 21875e1 };
	int clk_table1[] = {
		28e6, 14e6, 7e6,  35e5, 175e4, 875e3,  4375e2, 21875e1,
		72e6, 36e6, 18e6, 9e6,	45e5,  225e4,  1125e3, 5625e2,
		48e6, 24e6, 12e6, 6e6,	3e6,   15e5,   750e3,  375e3,
		60e6, 30e6, 15e6, 75e5, 375e4, 1875e3, 9375e2, 46875e1,
	};
	int clk_table2[] = { 60e6,  30e6,   15e6,   75e5,
			     375e4, 1875e3, 9375e2, 46875e1 };

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	if (spi->max_speed_hz < controller->min_speed_hz ||
	    spi->max_speed_hz > controller->max_speed_hz)
		return -EINVAL;
#else
	if (spi->max_speed_hz < master->min_speed_hz ||
	    spi->max_speed_hz > master->max_speed_hz)
		return -EINVAL;
#endif

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	if (spi_get_chipselect(spi, 0) == 1) {
#else
	if (spi->chip_select == 1) {
#endif
		if (ch34x_dev->chiptype == CHIP_CH347F) {
			if (!ch347_func_switch(ch34x_dev, 0)) {
				dev_err(CH34X_USBDEV,
					"%s: Failed to init SPI1 CS1 of CH347F.\n",
					__func__);
				return -EPROTO;
			}
		}
	}
	mutex_lock(&ch34x_dev->io_mutex);
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	if (spi_get_chipselect(spi, 0) == 0)
		spicfg.ics = 0x80;
	else if (spi_get_chipselect(spi, 0) == 1)
		spicfg.ics = 0x80 << 8;
	else {
		ret = -EINVAL;
		goto exit;
	}
#else
	if (spi->chip_select == 0)
		spicfg.ics = 0x80;
	else if (spi->chip_select == 1)
		spicfg.ics = 0x80 << 8;
	else {
		ret = -EINVAL;
		goto exit;
	}
#endif

	switch (spi->mode & SPI_MODE_X_MASK) {
	case SPI_MODE_0:
		spicfg.imode = 0;
		break;
	case SPI_MODE_1:
		spicfg.imode = 1;
		break;
	case SPI_MODE_2:
		spicfg.imode = 2;
		break;
	case SPI_MODE_3:
		spicfg.imode = 3;
		break;
	default:
		break;
	}

	ch34x_dev->spi->cur_speed_hz = spi->max_speed_hz;
	if ((ch34x_dev->chiptype == CHIP_CH347T &&
	     ch34x_dev->firmver >= 0x0341) ||
	    (ch34x_dev->chiptype == CHIP_CH347F)) {
		for (i = 0; i < sizeof(clk_table0) / sizeof(int); i++) {
			if (clk_table0[i] <= ch34x_dev->spi->cur_speed_hz) {
				for (j = 0;
				     j < sizeof(clk_table1) / sizeof(int);
				     j++) {
					if (clk_table0[i] == clk_table1[j])
						break;
				}
				clock_index = j / 8 + 1;
				scale = clk_table1[j] /
					clk_table1[clock_index * 8 - 1];
				if (clock_index == 2)
					clock_index = 5;
				spicfg.iclock = 7;
				while (scale / 2) {
					spicfg.iclock--;
					scale /= 2;
				}
				break;
			}
		}
	} else {
		for (i = 0; i < sizeof(clk_table2) / sizeof(int); i++) {
			if (clk_table2[i] <= ch34x_dev->spi->cur_speed_hz) {
				scale = clk_table2[i] / clk_table2[7];
				spicfg.iclock = 7;
				while (scale / 2) {
					spicfg.iclock--;
					scale /= 2;
				}
				break;
			}
		}
	}

	if (spi->mode & SPI_LSB_FIRST)
		spicfg.ibyteorder = 0;
	else
		spicfg.ibyteorder = 1;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	if (spi->mode & SPI_CS_HIGH) {
		if (spi_get_chipselect(spi, 0) == 0)
			spicfg.cs0_polar = 1;
		else
			spicfg.cs1_polar = 1;
	} else {
		if (spi_get_chipselect(spi, 0) == 0)
			spicfg.cs0_polar = 0;
		else
			spicfg.cs1_polar = 0;
	}
#else
	if (spi->mode & SPI_CS_HIGH) {
		if (spi->chip_select == 0)
			spicfg.cs0_polar = 1;
		else
			spicfg.cs1_polar = 1;
	} else {
		if (spi->chip_select == 0)
			spicfg.cs0_polar = 0;
		else
			spicfg.cs1_polar = 0;
	}
#endif

	/* SPI output [0xFF] by default */
	spicfg.ispi_out_def = 0xFF;
	/* SPI read and write interval, unit: us */
	spicfg.ispi_rw_interval = 0;
	/* Automatically undo the CS after operation completed */
	spicfg.iauto_de_cs = 0;
	/* Delay time of read and write operation after setting CS, unit: us */
	spicfg.iactive_delay = 0;
	/* Delay time of read and write operation after canceling CS, unit: us */
	spicfg.ideactive_delay = 0;

	if ((ch34x_dev->chiptype == CHIP_CH347T &&
	     ch34x_dev->firmver >= 0x0341) ||
	    (ch34x_dev->chiptype == CHIP_CH347F)) {
		/* Init SPI interface */
		if (ch347spi_clockinit(ch34x_dev, clock_index) == false) {
			dev_err(CH34X_USBDEV, "%s: Failed to init SPI clock.\n",
				__func__);
			ret = -EPROTO;
			goto exit;
		} else
			ret = 0;
	}
	/* Init SPI interface */
	if (ch347spi_init(ch34x_dev, &spicfg) == false) {
		dev_err(CH34X_USBDEV, "%s: Failed to init SPI interface.\n",
			__func__);
		ret = -1;
	} else
		ret = 0;

exit:
	mutex_unlock(&ch34x_dev->io_mutex);
	return ret;
}

static int ch34x_spi_bind(struct device *dev, struct device *master, void *data)
{
	struct ch34x_device *ch34x_dev = data;
	struct ch34x_spi *spi;

	spi = devm_kzalloc(dev, sizeof(*spi), GFP_KERNEL);
	if (!spi)
		return -ENOMEM;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	/* The component's devres group owns the allocation reference. */
	spi->controller = devm_spi_alloc_host(dev,
						sizeof(struct ch34x_device *));
#else
	spi->controller = spi_alloc_master(
		dev, sizeof(struct ch34x_device *));
#endif
	if (!spi->controller) {
		dev_err(CH34X_USBDEV, "%s: SPI controller allocation failed\n",
			__func__);
		return -ENOMEM;
	}

	/* Save the pointer to ch34x_dev in the SPI controller device data field */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	ch34x_spi_controller_to_dev(spi->controller) = ch34x_dev;
#else
	ch34x_spi_maser_to_dev(spi->controller) = ch34x_dev;
#endif

	/* Set SPI controller configuration */
	spi->controller->bus_num = (param_bus_num >= 0) ? param_bus_num :
							    -1;
	if (ch34x_dev->chiptype == CHIP_CH341)
		spi->controller->num_chipselect =
			CH341_SPI_MAX_NUM_DEVICES;
	else
		spi->controller->num_chipselect =
			CH347_SPI_MAX_NUM_DEVICES;
	spi->controller->mode_bits = SPI_MODE_3 | SPI_LSB_FIRST |
				       SPI_CS_HIGH;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	spi->controller->flags = SPI_CONTROLLER_MUST_RX |
				   SPI_CONTROLLER_MUST_TX;
#else
	spi->controller->flags = SPI_MASTER_MUST_RX | SPI_MASTER_MUST_TX;
#endif

	spi->controller->bits_per_word_mask = SPI_BPW_MASK(8);

	if (ch34x_dev->chiptype == CHIP_CH341) {
		spi->controller->transfer_one_message =
			ch341_spi_transfer_one_message;
		spi->controller->setup = ch341_spi_setup;
		spi->controller->max_speed_hz = CH341_SPI_MAX_FREQ;
		spi->controller->min_speed_hz = CH341_SPI_MIN_FREQ;
	} else {
		spi->controller->transfer_one_message =
			ch347_spi_transfer_one_message;
		spi->controller->setup = ch347_spi_setup;
		spi->controller->max_speed_hz = CH347_SPI_MAX_FREQ;
		spi->controller->min_speed_hz = CH347_SPI_MIN_FREQ;
	}

	ch34x_dev->spi = spi;
	return 0;
}

static void ch34x_spi_unbind(struct device *dev, struct device *master,
			    void *data)
{
	struct ch34x_device *ch34x_dev = data;

#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 8, 0)
	/* Unregister already consumed the reference if registration succeeded. */
	if (ch34x_dev->spi->controller)
		spi_master_put(ch34x_dev->spi->controller);
#endif
	ch34x_dev->spi = NULL;
}

static const struct component_ops ch34x_spi_component_ops = {
	.bind = ch34x_spi_bind,
	.unbind = ch34x_spi_unbind,
};

int ch34x_spi_register(struct ch34x_device *ch34x_dev)
{
	int result;
#ifdef SPI_AUTOPROBE
	struct spi_board_info ch34x_spi_slaves[4] = { 0 };
	struct spi_device *slave;
	int gpio_index;
	int irq;
#endif

	/* Register SPI controller */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	result = spi_register_controller(ch34x_dev->spi->controller);
#else
	result = spi_register_master(ch34x_dev->spi->controller);
#endif
	if (result) {
		dev_err(CH34X_USBDEV, "%s: Could not register SPI controller\n",
			__func__);
		return result;
	}

	dev_info(CH34X_USBDEV, "%s: SPI controller connected to SPI bus %d\n",
		 __func__, ch34x_dev->spi->controller->bus_num);

	if (ch34x_dev->chiptype == CHIP_CH341) {
		mutex_lock(&ch34x_dev->io_mutex);
		ch34x_dev->spi->gpio_io_data |= (1 << CH341_SPI_MAX_NUM_DEVICES) - 1;
		ch341_spi_update_io_data(ch34x_dev);
		mutex_unlock(&ch34x_dev->io_mutex);
	}

	/* Create SPI slaves */
#ifdef SPI_AUTOPROBE
	/************************** Create SPI device #1 **************************/
	ch34x_spi_slaves[0].bus_num = ch34x_dev->spi->controller->bus_num;
	/*
	 * The modalias parameter should match with the driver name of SPI device driver, such as:
	 *
	 * static struct spi_driver spidev_spi_driver = {
	 *     .driver = {
	 *         .name = "spidev",
	 *         ...
	 *     },
	 *     ...
	 * }
	 */
	strcpy(ch34x_spi_slaves[0].modalias, "spidev");
	ch34x_spi_slaves[0].chip_select = 0;
	ch34x_spi_slaves[0].max_speed_hz =
		3000000; /* SPI clock frequency */
	ch34x_spi_slaves[0].mode = SPI_MODE_0; /* SPI mode */

	/**
	 * If the SPI device driver uses interrupt I/O, there are two cases:
	 * Case 1: Using extended GPIO of chip as the interrupt I/O
	 *      The gpio_index variable indicates the hardware GPIO pin index of chip
	 *      CH347F indices 0-7 correspond to GPIO0-7.
	 *      CH347T indices 0-2 correspond to GPIO4, GPIO6 and GPIO7.
	 * Case 2: Using the SoC's GPIO as the interrupt I/O
	 *      The gpio_index variable indicates the corresponding GPIO number.
	 *      Generally, you can view the gpiochip/base+index value in the system's /sys/class/gpio directory
	 * 
	 * Example 1: Using GPIO1 of CH347F as the interrupt I/O
	 * gpio_index = 1;
	 * ch34x_spi_slaves[0].irq = ch34x_gpio_irq(ch34x_dev, gpio_index);
	 * 
	 * Example 2: Using the SoC's GPIO as the interrupt I/O
	 * gpio_index = 505;
	 * ch34x_spi_slaves[0].irq = gpio_to_irq(gpio_index);
	 * 
	 * Note: If the SPI device driver does not require interrupt I/O, ignore the above instructions!
	 */
	gpio_index = 1;
	irq = ch34x_gpio_irq(ch34x_dev, gpio_index);
	if (irq > 0)
		ch34x_spi_slaves[0].irq = irq;

	/* Create and register a new SPI device */
	slave = spi_new_device(ch34x_dev->spi->controller, &ch34x_spi_slaves[0]);
	if (slave) {
		dev_info(CH34X_USBDEV, "%s: SPI device spi%d.%d created\n",
			 __func__, ch34x_spi_slaves[0].bus_num,
			 ch34x_spi_slaves[0].chip_select);
	}

	/**
	* You can continue creating SPI devices with similar code and configuration as above.
	*/

#endif

	return 0;
}

void ch34x_spi_unregister(struct ch34x_device *ch34x_dev)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
	spi_unregister_controller(ch34x_dev->spi->controller);
#else
	spi_unregister_master(ch34x_dev->spi->controller);
	ch34x_dev->spi->controller = NULL;
#endif
}

static int ch34x_spi_platform_probe(struct platform_device *pdev)
{
	return component_add(&pdev->dev, &ch34x_spi_component_ops);
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 12, 0)
static void ch34x_spi_platform_remove(struct platform_device *pdev)
#else
static int ch34x_spi_platform_remove(struct platform_device *pdev)
#endif
{
	component_del(&pdev->dev, &ch34x_spi_component_ops);
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 12, 0)
	return 0;
#endif
}

struct platform_driver ch34x_spi_driver = {
	.probe = ch34x_spi_platform_probe,
	.remove = ch34x_spi_platform_remove,
	.driver = {
		.name = CH34X_SPI_CELL,
		.suppress_bind_attrs = true,
		.probe_type = PROBE_FORCE_SYNCHRONOUS,
	},
};
