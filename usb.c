// SPDX-License-Identifier: GPL-2.0-or-later
/* CH347F USB transport and MFD parent
 * Copyright (C) 2026 Nanjing Qinheng Microelectronics Co., Ltd.
 */

#include <linux/jiffies.h>
#include <linux/mfd/core.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/usb.h>

#include "ch34x.h"

#define CH34X_TIMEOUT_MS 2000
#define CH347F_CMD_INFO 0xca
#define CH347F_CMD_FUNCTIONS 0xe2
#define CH347F_ENABLE_PIN 0x81

static int ch34x_usb_tx(struct ch34x_device *dev, u8 *buf, size_t len)
{
	int actual, ret;

	ret = usb_bulk_msg(dev->usb_dev, dev->bulk_out, buf, len, &actual,
			   CH34X_TIMEOUT_MS);
	if (ret)
		return ret;
	return actual == len ? 0 : -EPROTO;
}

int ch34x_usb_rx(struct ch34x_device *dev, u8 *buf, size_t len)
{
	unsigned long deadline = jiffies + msecs_to_jiffies(CH34X_TIMEOUT_MS);
	int actual, ret;

	lockdep_assert_held(&dev->io_mutex);
	for (;;) {
		unsigned long now = jiffies;
		int timeout;

		/* An empty packet cannot extend the wait for the next bytes. */
		if (time_after_eq(now, deadline))
			return -ETIMEDOUT;
		timeout = max(1U, jiffies_to_msecs(deadline - now));
		ret = usb_bulk_msg(dev->usb_dev, dev->bulk_in, buf, len,
				   &actual, timeout);
		if (ret)
			return ret;
		if (actual)
			return actual;
	}
}

int ch34x_usb_rx_exact(struct ch34x_device *dev, u8 *buf, size_t len)
{
	while (len) {
		int actual = ch34x_usb_rx(dev, buf, len);

		if (actual < 0)
			return actual;
		buf += actual;
		len -= actual;
	}
	return 0;
}

int ch34x_exchange_locked(struct ch34x_device *dev, size_t tx_len,
			  size_t rx_len)
{
	int ret;

	lockdep_assert_held(&dev->io_mutex);
	if (!tx_len || tx_len > CH34X_BUFFER_SIZE || rx_len > CH34X_BUFFER_SIZE)
		return -EMSGSIZE;

	if (dev->disconnected)
		return -ENODEV;
	if (dev->suspended)
		return -EHOSTUNREACH;

	ret = ch34x_usb_tx(dev, dev->tx_buf, tx_len);
	if (ret || !rx_len)
		return ret;
	return ch34x_usb_rx_exact(dev, dev->rx_buf, rx_len);
}

u8 *ch34x_frame_init_locked(struct ch34x_device *dev, u8 opcode,
			    u16 length_field)
{
	u8 *frame = dev->tx_buf;

	lockdep_assert_held(&dev->io_mutex);
	frame[0] = opcode;
	frame[1] = length_field;
	frame[2] = length_field >> 8;
	return frame + CH34X_FRAME_HEADER;
}

int ch34x_command_locked(struct ch34x_device *dev, u8 opcode,
			 const void *payload, size_t payload_len, void *reply,
			 size_t reply_len)
{
	u8 *frame_payload;
	int ret;

	lockdep_assert_held(&dev->io_mutex);
	if (payload_len > CH34X_BUFFER_SIZE - CH34X_FRAME_HEADER ||
	    reply_len > CH34X_BUFFER_SIZE - CH34X_FRAME_HEADER)
		return -EMSGSIZE;

	frame_payload = ch34x_frame_init_locked(dev, opcode, payload_len);
	if (payload_len)
		memcpy(frame_payload, payload, payload_len);

	ret = ch34x_exchange_locked(dev, CH34X_FRAME_HEADER + payload_len,
				    CH34X_FRAME_HEADER + reply_len);
	if (ret)
		return ret;
	if (dev->rx_buf[0] != opcode)
		return -EPROTO;
	if (reply && reply_len)
		memcpy(reply, dev->rx_buf + CH34X_FRAME_HEADER, reply_len);
	return 0;
}

static int ch347f_init(struct ch34x_device *dev)
{
	const u8 firmware_query = 0;
	/* The pin-switch command enables CS1, SCL and SDA together. */
	const u8 pins[8] = {
		[0] = CH347F_ENABLE_PIN, [2] = CH347F_ENABLE_PIN, [3] = CH347F_ENABLE_PIN
	};
	u8 firmware[4], status;
	int ret;

	mutex_lock(&dev->io_mutex);
	ret = ch34x_command_locked(dev, CH347F_CMD_INFO, &firmware_query,
				   sizeof(firmware_query), firmware,
				   sizeof(firmware));
	if (ret)
		goto unlock;

	dev_dbg(&dev->intf->dev, "Firmware version: 0x%02x%02x\n", firmware[1],
		firmware[0]);
	ret = ch34x_command_locked(dev, CH347F_CMD_FUNCTIONS, pins,
				   sizeof(pins), &status, sizeof(status));
	if (!ret && status)
		ret = -EPROTO;
unlock:
	mutex_unlock(&dev->io_mutex);
	return ret;
}

/* USB core serializes probe, resume, reset and disconnect. */
static int ch34x_start_irq(struct ch34x_device *dev)
{
	return dev->gpio ? usb_submit_urb(dev->irq_urb, GFP_NOIO) : 0;
}

static void ch34x_irq_complete(struct urb *urb)
{
	struct ch34x_device *dev = urb->context;
	int ret;

	if (urb->status == -ENOENT || urb->status == -ECONNRESET ||
	    urb->status == -ESHUTDOWN)
		return;
	if (!urb->status)
		ch34x_gpio_handle_interrupt(dev, urb->transfer_buffer,
					    urb->actual_length);

	/* usb_kill_urb() rejects resubmission and waits for this callback. */
	ret = usb_submit_urb(urb, GFP_ATOMIC);
	if (ret && ret != -EPERM && ret != -ENODEV && ret != -ESHUTDOWN)
		dev_err_ratelimited(&dev->intf->dev,
				    "GPIO interrupt resubmit failed: %d\n",
				    ret);
}

static void ch34x_stop_io(struct ch34x_device *dev)
{
	/* Finish the active transaction before disabling the transport. */
	mutex_lock(&dev->io_mutex);
	dev->disconnected = true;
	mutex_unlock(&dev->io_mutex);
	usb_kill_urb(dev->irq_urb);
}

static void ch34x_free_transport(void *data)
{
	struct ch34x_device *dev = data;

	usb_free_urb(dev->irq_urb);
	kfree(dev->tx_buf);
	kfree(dev->rx_buf);
}

static int ch34x_init_transport(struct ch34x_device *dev)
{
	struct usb_host_interface *alt = dev->intf->cur_altsetting;
	struct usb_endpoint_descriptor *in, *out, *irq;
	struct urb *urb;
	unsigned int len;
	u8 *buf;
	int ret;

	ret = usb_find_common_endpoints(alt, &in, &out, NULL, NULL);
	if (ret)
		return ret;

	dev->bulk_in = usb_rcvbulkpipe(dev->usb_dev, usb_endpoint_num(in));
	dev->bulk_out = usb_sndbulkpipe(dev->usb_dev, usb_endpoint_num(out));
	ret = devm_add_action_or_reset(&dev->intf->dev, ch34x_free_transport,
				       dev);
	if (ret)
		return ret;

	dev->tx_buf = kmalloc(CH34X_BUFFER_SIZE, GFP_KERNEL);
	dev->rx_buf = kmalloc(CH34X_BUFFER_SIZE, GFP_KERNEL);
	if (!dev->tx_buf || !dev->rx_buf)
		return -ENOMEM;

	if (usb_find_int_in_endpoint(alt, &irq))
		return 0;

	urb = usb_alloc_urb(0, GFP_KERNEL);
	if (!urb)
		return -ENOMEM;
	dev->irq_urb = urb;
	len = usb_endpoint_maxp(irq);
	buf = kmalloc(len, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	usb_fill_int_urb(urb, dev->usb_dev,
			 usb_rcvintpipe(dev->usb_dev, usb_endpoint_num(irq)),
			 buf, len, ch34x_irq_complete, dev, irq->bInterval);
	urb->transfer_flags |= URB_FREE_BUFFER;
	return 0;
}

enum ch34x_function {
	CH34X_GPIO,
	CH34X_SPI,
	CH34X_I2C,
};

static const struct platform_device_id ch34x_function_ids[] = {
	{ "ch34x-gpio", CH34X_GPIO },
	{ "ch34x-spi", CH34X_SPI },
	{ "ch34x-i2c", CH34X_I2C },
	{}
};

static int ch34x_function_probe(struct platform_device *pdev)
{
	const struct platform_device_id *id = platform_get_device_id(pdev);
	struct device *dev = &pdev->dev;
	struct ch34x_device *ch34x;
	int ret;

	if (!id || !mfd_get_cell(pdev) || !dev->parent)
		return -ENODEV;
	ch34x = dev_get_drvdata(dev->parent);
	if (!ch34x)
		return -ENODEV;

	switch (id->driver_data) {
	case CH34X_GPIO:
		ret = ch34x_gpio_probe(dev, ch34x);
		break;
	case CH34X_SPI:
		ret = ch34x_spi_probe(dev, ch34x);
		break;
	case CH34X_I2C:
		ret = ch34x_i2c_probe(dev, ch34x);
		break;
	default:
		return -ENODEV;
	}

	ch34x->child_probe_result = ret;
	return ret;
}

static struct platform_driver ch34x_function_driver = {
	.probe = ch34x_function_probe,
	.prevent_deferred_probe = true,
	.id_table = ch34x_function_ids,
	.driver = {
		.name = "ch34x-functions",
		.suppress_bind_attrs = true,
		.probe_type = PROBE_FORCE_SYNCHRONOUS,
	},
};

static void ch34x_remove_children(struct ch34x_device *dev)
{
	ch34x_stop_io(dev);
	mfd_remove_devices(&dev->intf->dev);
}

static int ch34x_add_children(struct ch34x_device *dev)
{
	struct device *parent = &dev->intf->dev;
	const struct platform_device_id *id;
	int ret;

	for (id = ch34x_function_ids; id->name[0]; id++) {
		const struct mfd_cell cell = { .name = id->name };

		/* MFD reports creation status. The child reports probe status. */
		dev->child_probe_result = -ENODEV;
		ret = mfd_add_hotplug_devices(parent, &cell, 1);
		if (!ret)
			ret = dev->child_probe_result;
		if (ret)
			goto rollback;

		/* SPI and I2C clients may need IRQs during probe. */
		if (id->driver_data == CH34X_GPIO) {
			ret = ch34x_start_irq(dev);
			if (ret)
				goto rollback;
		}
	}
	return 0;

rollback:
	ch34x_remove_children(dev);
	return dev_err_probe(parent, ret, "Failed to set up %s\n", id->name);
}

static int ch34x_usb_probe(struct usb_interface *intf,
			   const struct usb_device_id *id)
{
	struct ch34x_device *dev;
	int ret;

	dev = devm_kzalloc(&intf->dev, sizeof(*dev), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;

	dev->usb_dev = interface_to_usbdev(intf);
	dev->intf = intf;
	mutex_init(&dev->io_mutex);

	ret = ch34x_init_transport(dev);
	if (ret)
		return ret;
	ret = ch347f_init(dev);
	if (ret)
		return dev_err_probe(&intf->dev, ret,
				     "CH347F initialization failed\n");

	usb_set_intfdata(intf, dev);
	return ch34x_add_children(dev);
}

static void ch34x_usb_disconnect(struct usb_interface *intf)
{
	ch34x_remove_children(usb_get_intfdata(intf));
}

#ifdef CONFIG_PM
static int ch34x_usb_suspend(struct usb_interface *intf, pm_message_t message)
{
	struct ch34x_device *dev = usb_get_intfdata(intf);

	if (PMSG_IS_AUTO(message)) {
		if (!mutex_trylock(&dev->io_mutex))
			return -EBUSY;
	} else {
		mutex_lock(&dev->io_mutex);
	}
	dev->suspended = true;
	mutex_unlock(&dev->io_mutex);
	usb_kill_urb(dev->irq_urb);
	return 0;
}

static int ch34x_usb_resume(struct usb_interface *intf)
{
	struct ch34x_device *dev = usb_get_intfdata(intf);
	int ret;

	mutex_lock(&dev->io_mutex);
	dev->suspended = false;
	ret = ch34x_start_irq(dev);
	mutex_unlock(&dev->io_mutex);
	return ret;
}
#endif

static int ch34x_pre_reset(struct usb_interface *intf)
{
	struct ch34x_device *dev = usb_get_intfdata(intf);

	mutex_lock(&dev->io_mutex);
	usb_kill_urb(dev->irq_urb);
	return 0;
}

static int ch34x_post_reset(struct usb_interface *intf)
{
	struct ch34x_device *dev = usb_get_intfdata(intf);
	int ret;

	dev->reset_count++;
	ret = dev->suspended ? 0 : ch34x_start_irq(dev);
	mutex_unlock(&dev->io_mutex);
	return ret;
}

static const struct usb_device_id ch34x_usb_ids[] = {
	{ USB_DEVICE_INTERFACE_NUMBER(0x1a86, 0x55de, 0x04) },
	{}
};
MODULE_DEVICE_TABLE(usb, ch34x_usb_ids);

static struct usb_driver ch34x_usb_driver = {
	.name = "ch34x-mfd",
	.id_table = ch34x_usb_ids,
	.no_dynamic_id = 1,
	.soft_unbind = 1,
	.probe = ch34x_usb_probe,
	.disconnect = ch34x_usb_disconnect,
#ifdef CONFIG_PM
	.suspend = ch34x_usb_suspend,
	.resume = ch34x_usb_resume,
#endif
	.pre_reset = ch34x_pre_reset,
	.post_reset = ch34x_post_reset,
};

static int __init ch34x_init(void)
{
	int ret;

	ret = platform_driver_register(&ch34x_function_driver);
	if (ret)
		return ret;

	ret = usb_register(&ch34x_usb_driver);
	if (ret)
		platform_driver_unregister(&ch34x_function_driver);
	return ret;
}
module_init(ch34x_init);

static void __exit ch34x_exit(void)
{
	usb_deregister(&ch34x_usb_driver);
	platform_driver_unregister(&ch34x_function_driver);
}
module_exit(ch34x_exit);

MODULE_AUTHOR("WCH");
MODULE_AUTHOR("Wooden Chair <hua.zheng@embeddedboys.com>");
MODULE_DESCRIPTION("CH347F USB to SPI/I2C/GPIO MFD driver");
MODULE_VERSION("V2.0 On 2026.12");
MODULE_LICENSE("GPL");
