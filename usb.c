/*
 * USB to SPI/I2C/GPIO controller driver for USB converter chip CH347/CH341/CH339/CH9341, etc.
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
 * Update Log:
 * V1.0 - initial version
 * V1.1 - add supports for i2c controller, gpio irq function
 * V1.2 - add supports for i2c communication of long packets, use workqueue to implement irq setting operation,
 *      - support more spi clock frequency
 * V1.3 - add supports for gpio level triggered interrupt, add mutex in ch347_spi_transfer_one_message
 * V1.4 - fix the big-endian CPU compatibility issue during SPI configuration
 *      - fix the problem that obtaining GPIO status will change GPIO configuration
 * V1.5 - enable I2C function for CH347F automatically
 *      - fix ch34x_i2c_check_dev function of CH341
 * V1.6 - add support for kernel version beyond 6.8.x
 * V1.7 - add support for CH9341
 */

#include <linux/component.h>
#include <linux/mfd/core.h>

#include "ch34x.h"

/* Only CH347F is enabled for the MFD/component rewrite. */
static const struct usb_device_id ch34x_usb_ids[] = {
	{ USB_DEVICE_INTERFACE_NUMBER(0x1a86, 0x55de, 0x04) }, /* CH347F */
	{} /* Terminating entry */
};

MODULE_DEVICE_TABLE(usb, ch34x_usb_ids);

static const struct ch34x_pin_config ch347t_board_config[CH347T_MPHSI_GPIOS] = {
	{ 15, NULL, 4, GPIO_MODE_OUT, true },
	{ 2, NULL, 6, GPIO_MODE_IN, true },
	{ 13, NULL, 7, GPIO_MODE_OUT, true },
};

static const struct ch34x_pin_config ch347f_board_config[CH347F_MPHSI_GPIOS] = {
	{ 17, NULL, 0, GPIO_MODE_IN, true },
	{ 18, NULL, 1, GPIO_MODE_OUT, true },
	{ 10, NULL, 2, GPIO_MODE_OUT, true },
	{ 9, NULL, 3, GPIO_MODE_OUT, true },
	{ 23, NULL, 4, GPIO_MODE_OUT, true },
	{ 24, NULL, 5, GPIO_MODE_IN, true },
	{ 25, NULL, 6, GPIO_MODE_OUT, true },
	{ 26, NULL, 7, GPIO_MODE_OUT, true },
};

static const struct ch34x_pin_config ch9341c_board_config[CH9341C_MPHSI_GPIOS] = {
	{ 17, NULL, 0, GPIO_MODE_IN, true },
	{ 18, NULL, 1, GPIO_MODE_IN, true },
	{ 10, NULL, 2, GPIO_MODE_IN, true },
	{ 9, NULL, 3, GPIO_MODE_IN, false },
	{ 23, NULL, 4, GPIO_MODE_IN, false },
	{ 24, NULL, 5, GPIO_MODE_IN, false },
	{ 25, NULL, 6, GPIO_MODE_IN, false },
	{ 26, NULL, 7, GPIO_MODE_IN, true },
	{ 26, NULL, 8, GPIO_MODE_IN, true },
	{ 26, NULL, 9, GPIO_MODE_IN, true },
};

static const struct ch34x_pin_config ch339w_board_config[CH339W_MPHSI_GPIOS] = {
	{ 59, NULL, 1, GPIO_MODE_OUT, false },
	{ 37, NULL, 2, GPIO_MODE_OUT, false },
	{ 36, NULL, 3, GPIO_MODE_OUT, false },
};

static void ch34x_init_pins(struct ch34x_device *ch34x_dev)
{
	const struct ch34x_pin_config *pins;
	bool has_irqs = false;
	int i;

	switch (ch34x_dev->chiptype) {
	case CHIP_CH341:
		/* Setting out: mosi/out2/sck/cs, in: miso */
		ch34x_dev->gpio_mask = 0x3f;
		ch34x_dev->slave_num = CH341_CS_NUM;
		return;
	case CHIP_CH347F:
		pins = ch347f_board_config;
		ch34x_dev->gpio_num = ARRAY_SIZE(ch347f_board_config);
		ch34x_dev->slave_num = CH347_CS_NUM;
		has_irqs = true;
		break;
	case CHIP_CH347T:
		pins = ch347t_board_config;
		ch34x_dev->gpio_num = ARRAY_SIZE(ch347t_board_config);
		ch34x_dev->slave_num = CH347_CS_NUM;
		has_irqs = ch34x_dev->firmver >= 0x0341;
		break;
	case CHIP_CH339W:
		pins = ch339w_board_config;
		ch34x_dev->gpio_num = ARRAY_SIZE(ch339w_board_config);
		ch34x_dev->slave_num = CH339_CS_NUM;
		break;
	case CHIP_CH9341C:
		pins = ch9341c_board_config;
		ch34x_dev->gpio_num = ARRAY_SIZE(ch9341c_board_config);
		ch34x_dev->slave_num = CH9341_CS_NUM;
		has_irqs = true;
		break;
	default:
		return;
	}

	/* GPIO direction can change after probe, so give each device its own pins. */
	for (i = 0; i < ch34x_dev->gpio_num; i++) {
		ch34x_dev->pin_configs[i] = pins[i];
		ch34x_dev->gpio_pins[i] = &ch34x_dev->pin_configs[i];
		ch34x_dev->gpio_names[i] = pins[i].name;
		if (has_irqs) {
			ch34x_dev->gpio_irq_map[i] = i;
			ch34x_dev->irq_gpio_map[i] = i;
		}
	}
	if (has_irqs)
		ch34x_dev->irq_num = ch34x_dev->gpio_num;
}

static int ch34x_wb_alloc(struct ch34x_device *ch34x_dev)
{
	int i, wbn;
	struct ch34x_wb *wb;

	wbn = 0;
	i = 0;
	for (;;) {
		wb = &ch34x_dev->wb[wbn];
		if (!wb->use) {
			wb->use = 1;
			return wbn;
		}
		wbn = (wbn + 1) % CH34X_NW;
		if (++i >= CH34X_NW)
			return -1;
	}
}

static int ch34x_wb_is_avail(struct ch34x_device *ch34x_dev)
{
	int i, n;
	unsigned long flags;

	n = CH34X_NW;
	spin_lock_irqsave(&ch34x_dev->write_lock, flags);
	for (i = 0; i < CH34X_NW; i++)
		n -= ch34x_dev->wb[i].use;
	spin_unlock_irqrestore(&ch34x_dev->write_lock, flags);

	return n;
}

static void ch34x_write_done(struct ch34x_device *ch34x_dev,
			     struct ch34x_wb *wb)
{
	wb->use = 0;
	ch34x_dev->transmitting--;
}

static int ch34x_start_wb(struct ch34x_device *ch34x_dev,
			  struct ch34x_wb *wb)
{
	int rc;

	ch34x_dev->transmitting++;

	wb->urb->transfer_buffer = wb->buf;
	wb->urb->transfer_dma = wb->dmah;
	wb->urb->transfer_buffer_length = wb->len;
	wb->urb->dev = ch34x_dev->usb_dev;

	rc = usb_submit_urb(wb->urb, GFP_ATOMIC);
	if (rc < 0) {
		DEV_ERR(CH34X_USBDEV,
			"%s - usb_submit_urb(write bulk) failed: %d\n",
			__func__, rc);
		ch34x_write_done(ch34x_dev, wb);
	}
	return rc;
}

static void ch34x_write_bulk_callback(struct urb *urb)
{
	struct ch34x_wb *wb = urb->context;
	struct ch34x_device *ch34x_dev = wb->instance;
	unsigned long flags;

	/* sync/async unlink faults aren't errors */
	if (urb->status) {
		if (!(urb->status == -ENOENT ||
		      urb->status == -ECONNRESET ||
		      urb->status == -ESHUTDOWN))
			DEV_ERR(CH34X_USBDEV,
				"%s - Nonzero write bulk status received: %d\n",
				__func__, urb->status);

		spin_lock(&ch34x_dev->err_lock);
		ch34x_dev->errors = urb->status;
		spin_unlock(&ch34x_dev->err_lock);
	}
	spin_lock_irqsave(&ch34x_dev->write_lock, flags);
	ch34x_write_done(ch34x_dev, wb);
	wake_up_interruptible(&ch34x_dev->wq_send);
	spin_unlock_irqrestore(&ch34x_dev->write_lock, flags);
}

int ch34x_usb_transfer(struct ch34x_device *ch34x_dev, u8 ch, int out_len,
		       int in_len)
{
	int retval = 0;
	int actual = 0;
	int rlen;
	int size;
	int wbn;
	struct ch34x_wb *wb;
	unsigned long flags;
	int timeout;
	bool i2cmode = false;
	CHECK_PARAM_RET(ch34x_dev, -EINVAL);

	if (READ_ONCE(ch34x_dev->disconnecting))
		return -ENODEV;
	if ((out_len && ch >= ch34x_dev->bulkout_num) ||
	    (in_len && ch >= ch34x_dev->bulkin_num))
		return -ENODEV;

	if (out_len != 0) {
retry:
		spin_lock_irqsave(&ch34x_dev->write_lock, flags);
		if (ch34x_dev->disconnecting || ch34x_dev->susp_count) {
			retval = ch34x_dev->disconnecting ? -ENODEV : -EIO;
			spin_unlock_irqrestore(&ch34x_dev->write_lock, flags);
			return retval;
		}
		wbn = ch34x_wb_alloc(ch34x_dev);
		if (wbn < 0) {
			spin_unlock_irqrestore(&ch34x_dev->write_lock,
					       flags);
			timeout = wait_event_interruptible_timeout(
				ch34x_dev->wq_send,
				READ_ONCE(ch34x_dev->disconnecting) ||
				ch34x_wb_is_avail(ch34x_dev),
				msecs_to_jiffies(DEFAULT_TIMEOUT));
			if (timeout <= 0) {
				return -ETIMEDOUT;
			} else
				goto retry;
		}
		wb = &ch34x_dev->wb[wbn];
		memcpy(wb->buf, ch34x_dev->bulkout_buf, out_len);
		wb->len = out_len;

		wb->urb->pipe = usb_sndbulkpipe(
			ch34x_dev->usb_dev,
			ch34x_dev->bulk_out_endpointAddr[ch]);
		retval = ch34x_start_wb(ch34x_dev, wb);
		spin_unlock_irqrestore(&ch34x_dev->write_lock, flags);
		if (retval)
			goto exit;

		if (ch34x_dev->bulkout_buf[0] == CH341_CMD_I2C_STREAM &&
		    ch34x_dev->bulkout_buf[1] == CH341_CMD_I2C_STM_STA)
			i2cmode = true;
		if (ch34x_dev->bulkout_buf[0] == CH9341_CMD_I2C_STREAM &&
		    ch34x_dev->bulkout_buf[1] ==
			    (u8)~CH9341_CMD_I2C_STREAM)
			i2cmode = true;
	}

	if (in_len == 0) {
		actual = out_len;
		goto exit;
	}

	size = in_len;

	memset(ch34x_dev->bulkin_buf, 0, MAX_BUFFER_LENGTH);

	while (actual < size) {
		retval = usb_bulk_msg(
			ch34x_dev->usb_dev,
			usb_rcvbulkpipe(
				ch34x_dev->usb_dev,
				usb_endpoint_num(ch34x_dev->bulk_in[ch])),
			ch34x_dev->bulkin_buf + actual, size - actual,
			&rlen, 2000);
		if (retval) {
			DEV_ERR(CH34X_USBDEV,
				"%s - Failed in usb_bulk_msg, error %d\n",
				__func__, retval);
			break;
		}
		actual += rlen;

		if (i2cmode && actual == 1 &&
		    ch34x_dev->bulkin_buf[0] == 0x00)
			break;
		if (i2cmode && actual == 5 &&
		    ch34x_dev->bulkin_buf[0] == CH9341_CMD_I2C_STREAM)
			break;
	}

exit:
	return retval < 0 ? retval : actual;
}

static bool ch347_get_chipinfo(struct ch34x_device *ch34x_dev)
{
	u8 *io = ch34x_dev->bulkout_buf;
	int len, i;
	bool ret = false;

	mutex_lock(&ch34x_dev->io_mutex);
	i = 0;
	io[i++] = USB20_CMD_INFO_RD;
	io[i++] = 1;
	io[i++] = 0;
	io[i++] = 0;
	len = i;

	if (ch34x_usb_transfer(ch34x_dev, CH_ALL, len, 0) != len)
		goto exit;

	len = 4 + USB20_CMD_HEADER;

	if (ch34x_usb_transfer(ch34x_dev, CH_ALL, 0, len) != len)
		goto exit;

	if (ch34x_dev->bulkin_buf[0] != USB20_CMD_INFO_RD)
		goto exit;

	ch34x_dev->firmver = (ch34x_dev->bulkin_buf[4] << 8) |
			     ch34x_dev->bulkin_buf[3];
	ret = true;

exit:
	mutex_unlock(&ch34x_dev->io_mutex);
	return ret;
}

bool ch347_func_switch(struct ch34x_device *ch34x_dev, int index)
{
	u8 *io = ch34x_dev->bulkout_buf;
	int len, i;
	bool ret = false;

	mutex_lock(&ch34x_dev->io_mutex);
	memset(io, 0, USB20_CMD_HEADER + 8);
	i = 0;
	io[i++] = USB20_CMD_FUNC_SWITCH;
	io[i++] = 8;
	io[i++] = 0;
	switch (index) {
	case 0:
		io[USB20_CMD_HEADER] = 0x81;
		break;
	case 1:
		io[USB20_CMD_HEADER + 1] = 0x81;
		break;
	case 2:
		io[USB20_CMD_HEADER + 1] = 0x82;
		break;
	case 3:
		io[USB20_CMD_HEADER + 2] = 0x81;
		io[USB20_CMD_HEADER + 3] = 0x81;
		break;
	case 4:
		io[USB20_CMD_HEADER] = 0x81;
		io[USB20_CMD_HEADER + 2] = 0x81;
		io[USB20_CMD_HEADER + 3] = 0x81;
		break;
	default:
		break;
	}
	len = USB20_CMD_HEADER + 8;

	if (ch34x_usb_transfer(ch34x_dev, CH_ALL, len, 0) != len)
		goto exit;

	len = 4;

	if (ch34x_usb_transfer(ch34x_dev, CH_ALL, 0, len) != len)
		goto exit;

	if ((ch34x_dev->bulkin_buf[0] != USB20_CMD_FUNC_SWITCH) ||
	    (ch34x_dev->bulkin_buf[USB20_CMD_HEADER] != 0x00))
		goto exit;

	ret = true;

exit:
	mutex_unlock(&ch34x_dev->io_mutex);
	return ret;
}

/* The write lock serializes submission with suspend, reset and unbind. */
static int ch34x_submit_interrupt_locked(struct ch34x_device *ch34x_dev)
{
	if (!ch34x_dev->intr_urb || !ch34x_dev->components_bound ||
	    ch34x_dev->disconnecting || ch34x_dev->susp_count ||
	    ch34x_dev->resetting)
		return 0;

	return usb_submit_urb(ch34x_dev->intr_urb, GFP_ATOMIC);
}

static void ch34x_usb_complete_intr_urb(struct urb *urb)
{
	struct ch34x_device *ch34x_dev;
	unsigned long flags;
	u8 gpioindex;
	bool triggered;
	int i, j;
	u16 io_status;
	int gpiocount;

	CHECK_PARAM(urb);
	CHECK_PARAM(ch34x_dev = urb->context);

	if (!urb->status) {
		DEV_DBG(CH34X_USBDEV, "%d", urb->status);

		if (ch34x_dev->chiptype == CHIP_CH347F)
			gpiocount = CH347F_MPHSI_GPIOS;
		else if (ch34x_dev->chiptype == CHIP_CH347T)
			gpiocount = CH347T_MPHSI_GPIOS;
		else if (ch34x_dev->chiptype == CHIP_CH9341C)
			gpiocount = CH9341C_MPHSI_GPIOS;
		else
			gpiocount = 0;

		if (ch34x_dev->chiptype == CHIP_CH347F ||
		    ch34x_dev->chiptype == CHIP_CH347T) {
			for (i = 0; i < gpiocount; i++) {
				gpioindex =
					ch34x_dev->gpio_pins[i]->gpioindex;
				if (gpioindex + 3 >= urb->actual_length)
					continue;
				triggered =
					ch34x_dev->intrin_buf[gpioindex +
							      3] &
					BIT(3);
				DEV_DBG(CH34X_USBDEV,
					"GPIO status: irq_enable[%d]=%d gpioindex=%d triggered=%d",
					i, ch34x_dev->irq_enabled[i],
					gpioindex, triggered);
				if (ch34x_dev->irq_enabled[i] && triggered)
					ch34x_irq_check(ch34x_dev, i);
			}
		} else if (ch34x_dev->chiptype == CHIP_CH9341C) {
			for (j = 0; j + CH9341_USB_MAX_INTR_SIZE <= urb->actual_length;
			     j += CH9341_USB_MAX_INTR_SIZE) {
				if (ch34x_dev->intrin_buf[j] != 0xCC ||
				    ch34x_dev->intrin_buf[j + 1] != 0x33)
					goto exit;
				u16 trigger_status =
					ch34x_dev->intrin_buf
						[j + CH9341_CMD_HEADER + 2] |
					(ch34x_dev->intrin_buf
						 [j + CH9341_CMD_HEADER +
						  +3]
					 << 8);
				for (i = 0; i < gpiocount; i++) {
					gpioindex = ch34x_dev->gpio_pins[i]
							    ->gpioindex;
					triggered = trigger_status &
						    BIT(i);
					DEV_DBG(CH34X_USBDEV,
						"GPIO status: irq_enable[%d]=%d gpioindex=%d triggered=%d",
						i,
						ch34x_dev->irq_enabled[i],
						gpioindex, triggered);
					if (ch34x_dev->irq_enabled[i] &&
					    triggered)
						ch34x_irq_check(ch34x_dev,
								i);
				}
			}
		} else if (urb->actual_length >= 3) {
			io_status = (ch34x_dev->intrin_buf[1] & 0x0F)
					    << 8 |
				    ch34x_dev->intrin_buf[2];
			/* Bit7~Bit0<==>D7-D0, Bit8<==>ERR#, Bit9<==>PEMP, Bit10<==>INT#, Bit11<==>SLCT */
			DEV_DBG(CH34X_USBDEV, "CH341 io_status: 0x%04x",
				io_status);
		}
	}

exit:
	if (urb->status == -ENOENT || urb->status == -ECONNRESET ||
	    urb->status == -ESHUTDOWN)
		return;

	spin_lock_irqsave(&ch34x_dev->write_lock, flags);
	ch34x_submit_interrupt_locked(ch34x_dev);
	spin_unlock_irqrestore(&ch34x_dev->write_lock, flags);
}

static int ch34x_write_buffers_alloc(struct ch34x_device *ch34x_dev)
{
	int i;
	struct ch34x_wb *wb;

	for (wb = &ch34x_dev->wb[0], i = 0; i < CH34X_NW; i++, wb++) {
		wb->buf = usb_alloc_coherent(ch34x_dev->usb_dev,
					     ch34x_dev->writesize,
					     GFP_KERNEL, &wb->dmah);
		if (!wb->buf)
			return -ENOMEM;
	}
	return 0;
}

static void ch34x_write_buffers_free(struct ch34x_device *ch34x_dev)
{
	int i;
	struct ch34x_wb *wb;

	for (wb = &ch34x_dev->wb[0], i = 0; i < CH34X_NW; i++, wb++) {
		if (wb->buf)
			usb_free_coherent(ch34x_dev->usb_dev,
					  ch34x_dev->writesize, wb->buf,
					  wb->dmah);
	}
}

static void ch34x_usb_free_device(struct ch34x_device *ch34x_dev)
{
	int i;

	CHECK_PARAM(ch34x_dev);

	if (ch34x_dev->bulkout_buf)
		kfree(ch34x_dev->bulkout_buf);
	if (ch34x_dev->bulkin_buf)
		kfree(ch34x_dev->bulkin_buf);
	if (ch34x_dev->intrin_buf)
		kfree(ch34x_dev->intrin_buf);

	if (ch34x_dev->intr_urb)
		usb_free_urb(ch34x_dev->intr_urb);
	for (i = 0; i < CH34X_NW; i++) {
		if (ch34x_dev->wb[i].urb)
			usb_free_urb(ch34x_dev->wb[i].urb);
	}
	ch34x_write_buffers_free(ch34x_dev);
	usb_set_intfdata(ch34x_dev->intf, NULL);
	usb_put_dev(ch34x_dev->usb_dev);
	kfree(ch34x_dev);
}

static void ch34x_draw_down(struct ch34x_device *ch34x_dev)
{
	int i;

	usb_kill_urb(ch34x_dev->intr_urb);
	for (i = 0; i < CH34X_NW; i++)
		usb_kill_urb(ch34x_dev->wb[i].urb);
}

static void ch34x_stop_transport(struct ch34x_device *ch34x_dev)
{
	unsigned long flags;

	spin_lock_irqsave(&ch34x_dev->write_lock, flags);
	WRITE_ONCE(ch34x_dev->disconnecting, true);
	spin_unlock_irqrestore(&ch34x_dev->write_lock, flags);
	wake_up_interruptible(&ch34x_dev->wq_send);
	ch34x_draw_down(ch34x_dev);
}

static int ch34x_bind_function(struct device *dev, struct device *master,
			       void *data)
{
	return dev_get_drvdata(dev) == data ? 0 : -ENODEV;
}

/* Controller registration can call other component drivers via peripherals. */
const struct component_ops ch34x_function_ops = {
	.bind = ch34x_bind_function,
};

static int ch34x_bind_components(struct device *dev)
{
	struct ch34x_device *ch34x_dev = dev_get_drvdata(dev);
	int ret;

	ret = component_bind_all(dev, ch34x_dev);
	if (ret)
		return ret;

	spin_lock_irq(&ch34x_dev->write_lock);
	ch34x_dev->components_bound = true;
	ret = ch34x_submit_interrupt_locked(ch34x_dev);
	if (ret)
		ch34x_dev->components_bound = false;
	spin_unlock_irq(&ch34x_dev->write_lock);
	if (ret)
		component_unbind_all(dev, ch34x_dev);

	return ret;
}

static void ch34x_unbind_components(struct device *dev)
{
	struct ch34x_device *ch34x_dev = dev_get_drvdata(dev);

	spin_lock_irq(&ch34x_dev->write_lock);
	ch34x_dev->components_bound = false;
	spin_unlock_irq(&ch34x_dev->write_lock);
	/* The completion handler can dispatch through the GPIO IRQ chip. */
	usb_kill_urb(ch34x_dev->intr_urb);
	component_unbind_all(dev, ch34x_dev);
}

static const struct component_master_ops ch34x_component_ops = {
	.bind = ch34x_bind_components,
	.unbind = ch34x_unbind_components,
};

/* Bind GPIO before either bus can attach a peripheral that uses its IRQs. */
static const struct mfd_cell ch34x_cells[] = {
	{ .name = CH34X_GPIO_CELL },
	{ .name = CH34X_SPI_CELL },
	{ .name = CH34X_I2C_CELL },
};

struct ch34x_component_match {
	struct device *parent;
	const char *name;
};

static int ch34x_compare_component(struct device *dev, void *data)
{
	const struct ch34x_component_match *match = data;

	return dev->parent == match->parent && dev->bus == &platform_bus_type &&
	       !strcmp(to_platform_device(dev)->name, match->name);
}

static int ch34x_add_function_devices(struct ch34x_device *ch34x_dev)
{
	struct device *parent = CH34X_USBDEV;
	const struct mfd_cell *cells = ch34x_cells;
	int num_cells = ARRAY_SIZE(ch34x_cells);
	struct ch34x_component_match *criteria;
	struct component_match *match = NULL;
	bool bound;
	int i, ret;

	if (!ch34x_dev->gpio_num) {
		cells++;
		num_cells--;
	}

	criteria = devm_kcalloc(parent, num_cells, sizeof(*criteria), GFP_KERNEL);
	if (!criteria)
		return -ENOMEM;

	/* Populate components first so an initial bind error reaches USB probe. */
	ret = mfd_add_hotplug_devices(parent, cells, num_cells);
	if (ret)
		return ret;

	for (i = 0; i < num_cells; i++) {
		criteria[i].parent = parent;
		criteria[i].name = cells[i].name;
		component_match_add(parent, &match, ch34x_compare_component,
				    &criteria[i]);
	}

	if (IS_ERR(match))
		ret = PTR_ERR(match);
	else
		ret = component_master_add_with_match(parent, &ch34x_component_ops,
						      match);
	if (!ret) {
		spin_lock_irq(&ch34x_dev->write_lock);
		bound = ch34x_dev->components_bound;
		spin_unlock_irq(&ch34x_dev->write_lock);
		if (!bound) {
			component_master_del(parent, &ch34x_component_ops);
			dev_err(parent, "CH34x function drivers did not bind\n");
			ret = -ENODEV;
		}
	}
	if (ret)
		mfd_remove_devices(parent);

	return ret;
}

static int ch34x_usb_probe(struct usb_interface *intf,
			   const struct usb_device_id *id)
{
	struct usb_device *usb_dev =
		usb_get_dev(interface_to_usbdev(intf));
	struct usb_endpoint_descriptor *endpoint;
	struct usb_host_interface *iface_desc;
	struct ch34x_device *ch34x_dev;
	int i, j;
	int ret, length;

	DEV_DBG(&intf->dev, "Connect device...");

	ch34x_dev = kzalloc(sizeof(struct ch34x_device), GFP_KERNEL);
	if (!ch34x_dev) {
		DEV_ERR(&intf->dev, "Could not allocate device memory");
		usb_put_dev(usb_dev);
		return -ENOMEM;
	}

	ch34x_dev->usb_dev = usb_dev;
	ch34x_dev->intf = intf;
	usb_set_intfdata(intf, ch34x_dev);
	mutex_init(&ch34x_dev->io_mutex);
	spin_lock_init(&ch34x_dev->err_lock);
	spin_lock_init(&ch34x_dev->write_lock);
	init_waitqueue_head(&ch34x_dev->wq_send);
	iface_desc = intf->cur_altsetting;

	DEV_DBG(CH34X_USBDEV, "bNumEndpoints=%d",
		iface_desc->desc.bNumEndpoints);

	for (i = 0; i < iface_desc->desc.bNumEndpoints; i++) {
		endpoint = &iface_desc->endpoint[i].desc;

		DEV_DBG(CH34X_USBDEV,
			"    ->endpoint=%d type=%d dir=%d addr=%0x", i,
			usb_endpoint_type(endpoint),
			usb_endpoint_dir_in(endpoint),
			usb_endpoint_num(endpoint));

		if (usb_endpoint_is_bulk_in(endpoint)) {
			if (ch34x_dev->bulkin_num == ARRAY_SIZE(ch34x_dev->bulk_in)) {
				ret = -EINVAL;
				goto error;
			}
			ch34x_dev->bulk_in[ch34x_dev->bulkin_num] =
				endpoint;
			ch34x_dev->bulkin_num++;
		} else if (usb_endpoint_is_bulk_out(endpoint)) {
			if (ch34x_dev->bulkout_num == ARRAY_SIZE(ch34x_dev->bulk_out)) {
				ret = -EINVAL;
				goto error;
			}
			ch34x_dev->bulk_out[ch34x_dev->bulkout_num] =
				endpoint;
			ch34x_dev->bulk_out_endpointAddr
				[ch34x_dev->bulkout_num] =
				endpoint->bEndpointAddress;
			ch34x_dev->bulkout_num++;
		} else if (usb_endpoint_is_int_in(endpoint)) {
			ch34x_dev->intr_in = endpoint;
		}
	}

	if (id->idProduct == 0x5512) {
		ch34x_dev->chiptype = CHIP_CH341;
		length = CH341_USB_MAX_INTR_SIZE;
	} else if (id->idProduct == 0x55de) {
		ch34x_dev->chiptype = CHIP_CH347F;
		length = CH347_USB_MAX_INTR_SIZE;
	} else if (id->idProduct == 0x55db) {
		ch34x_dev->chiptype = CHIP_CH347T;
		length = CH347_USB_MAX_INTR_SIZE;
	} else if (id->idProduct == 0x55e7) {
		ch34x_dev->chiptype = CHIP_CH339W;
		length = CH347_USB_MAX_INTR_SIZE;
	} else if (id->idProduct == 0x55ee) {
		ch34x_dev->chiptype = CHIP_CH9341C;
		length = CH9341_USB_MAX_INTR_SIZE;
	} else {
		ret = -ENODEV;
		goto error;
	}

	ch34x_dev->bulkin_buf = kmalloc(MAX_BUFFER_LENGTH, GFP_KERNEL);
	if (!ch34x_dev->bulkin_buf) {
		DEV_ERR(CH34X_USBDEV, "Could not allocate bulkin buffer");
		ret = -ENOMEM;
		goto error;
	}

	ch34x_dev->bulkout_buf = kmalloc(MAX_BUFFER_LENGTH, GFP_KERNEL);
	if (!ch34x_dev->bulkout_buf) {
		DEV_ERR(CH34X_USBDEV, "Could not allocate bulkout buffer");
		ret = -ENOMEM;
		goto error;
	}

	ch34x_dev->writesize = MAX_BUFFER_LENGTH;
	ret = ch34x_write_buffers_alloc(ch34x_dev);
	if (ret)
		goto error;

	for (j = 0; j < CH34X_NW; j++) {
		struct ch34x_wb *wb = &(ch34x_dev->wb[j]);

		wb->urb = usb_alloc_urb(0, GFP_KERNEL);
		if (!wb->urb) {
			ret = -ENOMEM;
			goto error;
		}

		usb_fill_bulk_urb(wb->urb, ch34x_dev->usb_dev, 0, NULL,
				  ch34x_dev->writesize,
				  ch34x_write_bulk_callback, wb);
		wb->urb->transfer_flags |= URB_NO_TRANSFER_DMA_MAP;
		wb->instance = ch34x_dev;
	}

	if (ch34x_dev->chiptype == CHIP_CH347T ||
	    ch34x_dev->chiptype == CHIP_CH347F) {
		if (ch347_get_chipinfo(ch34x_dev) == false) {
			ret = -EPROTO;
			goto error;
		}
		if (ch34x_dev->chiptype == CHIP_CH347F) {
			if (!ch347_func_switch(ch34x_dev, 4)) {
				ret = -EPROTO;
				goto error;
			}
		}
		DEV_DBG(CH34X_USBDEV, "Firmware version: 0x%x.",
			ch34x_dev->firmver);
	}

	ch34x_init_pins(ch34x_dev);

	if (ch34x_dev->intr_in) {
		ch34x_dev->intrin_buf = kmalloc(length, GFP_KERNEL);
		ch34x_dev->intr_urb = usb_alloc_urb(0, GFP_KERNEL);
		if (!ch34x_dev->intrin_buf || !ch34x_dev->intr_urb) {
			ret = -ENOMEM;
			goto error;
		}

		usb_fill_int_urb(
			ch34x_dev->intr_urb, ch34x_dev->usb_dev,
			usb_rcvintpipe(
				ch34x_dev->usb_dev,
				usb_endpoint_num(ch34x_dev->intr_in)),
			ch34x_dev->intrin_buf, length,
			ch34x_usb_complete_intr_urb, ch34x_dev,
			ch34x_dev->intr_in->bInterval);
	}

	ret = ch34x_add_function_devices(ch34x_dev);
	if (ret)
		goto error;

	DEV_INFO(CH34X_USBDEV,
		 "USB to SPI/I2C/GPIO adapter ch34x now attached.");
	return 0;

error:
	ch34x_stop_transport(ch34x_dev);
	ch34x_usb_free_device(ch34x_dev);
	return ret;
}

#ifdef CONFIG_PM
static int ch34x_usb_suspend(struct usb_interface *intf,
			     pm_message_t message)
{
	struct ch34x_device *ch34x_dev = usb_get_intfdata(intf);
	int cnt;

	spin_lock_irq(&ch34x_dev->write_lock);
	if (PMSG_IS_AUTO(message)) {
		if (ch34x_dev->transmitting) {
			spin_unlock_irq(&ch34x_dev->write_lock);
			return -EBUSY;
		}
	}
	cnt = ch34x_dev->susp_count++;
	spin_unlock_irq(&ch34x_dev->write_lock);
	if (cnt)
		return 0;
	ch34x_draw_down(ch34x_dev);

	return 0;
}

static int ch34x_usb_resume(struct usb_interface *intf)
{
	struct ch34x_device *ch34x_dev = usb_get_intfdata(intf);
	int rv = 0;

	spin_lock_irq(&ch34x_dev->write_lock);
	if (ch34x_dev->susp_count && !--ch34x_dev->susp_count)
		rv = ch34x_submit_interrupt_locked(ch34x_dev);
	spin_unlock_irq(&ch34x_dev->write_lock);

	return rv;
}
#endif

static int ch34x_pre_reset(struct usb_interface *intf)
{
	struct ch34x_device *ch34x_dev = usb_get_intfdata(intf);

	mutex_lock(&ch34x_dev->io_mutex);
	spin_lock_irq(&ch34x_dev->write_lock);
	ch34x_dev->resetting = true;
	spin_unlock_irq(&ch34x_dev->write_lock);
	ch34x_draw_down(ch34x_dev);

	return 0;
}

static int ch34x_post_reset(struct usb_interface *intf)
{
	struct ch34x_device *ch34x_dev = usb_get_intfdata(intf);
	int ret;

	spin_lock_irq(&ch34x_dev->err_lock);
	ch34x_dev->errors = -EPIPE;
	spin_unlock_irq(&ch34x_dev->err_lock);
	spin_lock_irq(&ch34x_dev->write_lock);
	ch34x_dev->resetting = false;
	ret = ch34x_submit_interrupt_locked(ch34x_dev);
	spin_unlock_irq(&ch34x_dev->write_lock);
	mutex_unlock(&ch34x_dev->io_mutex);

	return ret;
}

static void ch34x_usb_disconnect(struct usb_interface *intf)
{
	struct ch34x_device *ch34x_dev = usb_get_intfdata(intf);

	DEV_INFO(CH34X_USBDEV, "CH34X adapter now disconnected");

	ch34x_stop_transport(ch34x_dev);
	component_master_del(&intf->dev, &ch34x_component_ops);
	mfd_remove_devices(&intf->dev);
	ch34x_usb_free_device(ch34x_dev);
}

static struct usb_driver ch34x_usb_driver = {
	.name = "mphsi-ch34x",
	.id_table = ch34x_usb_ids,
	.no_dynamic_id = 1,
	.probe = ch34x_usb_probe,
	.disconnect = ch34x_usb_disconnect,
#ifdef CONFIG_PM
	.suspend = ch34x_usb_suspend,
	.resume = ch34x_usb_resume,
#endif
	.pre_reset = ch34x_pre_reset,
	.post_reset = ch34x_post_reset,
};

static struct platform_driver * const ch34x_platform_drivers[] = {
	&ch34x_gpio_driver,
	&ch34x_spi_driver,
	&ch34x_i2c_driver,
};

static int __init ch34x_init(void)
{
	int ret;

	ret = platform_register_drivers(ch34x_platform_drivers,
					ARRAY_SIZE(ch34x_platform_drivers));
	if (ret)
		return ret;

	ret = usb_register(&ch34x_usb_driver);
	if (ret)
		platform_unregister_drivers(ch34x_platform_drivers,
					    ARRAY_SIZE(ch34x_platform_drivers));
	return ret;
}

static void __exit ch34x_exit(void)
{
	usb_deregister(&ch34x_usb_driver);
	platform_unregister_drivers(ch34x_platform_drivers,
				    ARRAY_SIZE(ch34x_platform_drivers));
}

module_init(ch34x_init);
module_exit(ch34x_exit);

MODULE_AUTHOR(DRIVER_AUTHOR);
MODULE_DESCRIPTION(DRIVER_DESC);
MODULE_VERSION(VERSION_DESC);
MODULE_LICENSE("GPL");
