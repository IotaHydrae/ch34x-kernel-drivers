/*
 * MPHSI GPIO and IRQ driver layer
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
#include <linux/gpio/driver.h>
#include <linux/irq.h>
#include <linux/irqdesc.h>
#include <linux/platform_device.h>
#include <linux/workqueue.h>

#include "ch34x.h"

#define SYSFS_GPIO
#undef SYSFS_GPIO

#ifdef SYSFS_GPIO
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>
#endif

#define CH347_GPIO_CNT 8
#define USB20_CMD_GPIO_CMD 0xCC

struct ch34x_pin_config {
	u8 index;
	bool input;
};

struct ch34x_gpio {
	struct ch34x_device *parent;
	struct gpio_chip chip;
	struct ch34x_pin_config pins[CH347_GPIO_CNT];
	struct irq_chip irq_chip;
	int irq_base;
	unsigned int irq_types[CH347_GPIO_CNT];
	bool irq_enabled[CH347_GPIO_CNT];
	unsigned int irq_index;
	raw_spinlock_t irq_lock;
	struct delayed_work irq_work;
};

static const struct ch34x_pin_config ch347f_pins[] = {
	{ 0, true }, { 1, false }, { 2, false }, { 3, false },
	{ 4, false }, { 5, true }, { 6, false }, { 7, false },
};

static const struct ch34x_pin_config ch347t_pins[] = {
	{ 4, false }, { 6, true }, { 7, false },
};

static int param_gpio_base = -1;
module_param_named(gpio_base_num, param_gpio_base, int, 0600);
MODULE_PARM_DESC(
	gpio_base_num,
	"GPIO controller base number (if negative, dynamic allocation)");

static int ch347gpio_control(struct ch34x_device *ch34x_dev, u8 *cfg_data,
			     u8 *status_data);
static void irq_set_work(struct work_struct *work);

static bool ch347_irq_control(struct ch34x_device *ch34x_dev, u8 gpioindex,
			      bool enable, unsigned int type)
{
	u8 cfg_data[CH347_GPIO_CNT] = { 0 };

	cfg_data[gpioindex] |= BIT(7);
	cfg_data[gpioindex] |= BIT(6);
	cfg_data[gpioindex] &= ~BIT(5);
	if (enable) {
		cfg_data[gpioindex] |= BIT(2);
		switch (type) {
		case IRQ_TYPE_EDGE_FALLING:
			cfg_data[gpioindex] &= ~BIT(1);
			cfg_data[gpioindex] &= ~BIT(0);
			break;
		case IRQ_TYPE_EDGE_RISING:
			cfg_data[gpioindex] &= ~BIT(1);
			cfg_data[gpioindex] |= BIT(0);
			break;
		case IRQ_TYPE_EDGE_BOTH:
			cfg_data[gpioindex] |= BIT(1);
			cfg_data[gpioindex] &= ~BIT(0);
			break;
		case IRQ_TYPE_LEVEL_HIGH:
			cfg_data[gpioindex] &= ~BIT(4);
			cfg_data[gpioindex] |= BIT(3);
			cfg_data[gpioindex] &= ~BIT(1);
			cfg_data[gpioindex] |= BIT(0);
			break;
		case IRQ_TYPE_LEVEL_LOW:
			cfg_data[gpioindex] &= ~BIT(4);
			cfg_data[gpioindex] |= BIT(3);
			cfg_data[gpioindex] &= ~BIT(1);
			cfg_data[gpioindex] &= ~BIT(0);
			break;
		default:
			return false;
		}
	} else
		cfg_data[gpioindex] &= ~BIT(2);

	if (ch347gpio_control(ch34x_dev, cfg_data, NULL))
		return false;

	return true;
}

static void ch34x_irq_enable_control(struct irq_data *data, bool enable)
{
	struct ch34x_gpio *gpio = irq_data_get_irq_chip_data(data);
	int irq;
	unsigned long flags;

	if (!gpio)
		return;
	irq = data->irq - gpio->irq_base;
	if (irq < 0 || irq >= gpio->chip.ngpio)
		return;

	raw_spin_lock_irqsave(&gpio->irq_lock, flags);
	gpio->irq_index = irq;
	gpio->irq_enabled[irq] = enable;
	raw_spin_unlock_irqrestore(&gpio->irq_lock, flags);

	schedule_delayed_work(&gpio->irq_work, msecs_to_jiffies(5));
}

static void ch34x_irq_enable(struct irq_data *data)
{
	ch34x_irq_enable_control(data, true);
}

static void ch34x_irq_disable(struct irq_data *data)
{
	ch34x_irq_enable_control(data, false);
}

static int ch34x_irq_set_type(struct irq_data *data, unsigned int type)
{
	struct ch34x_gpio *gpio = irq_data_get_irq_chip_data(data);
	unsigned long flags;
	int irq;

	if (!gpio)
		return -EINVAL;

	irq = data->irq - gpio->irq_base;
	if (irq < 0 || irq >= gpio->chip.ngpio)
		return -EINVAL;

	raw_spin_lock_irqsave(&gpio->irq_lock, flags);
	gpio->irq_types[irq] = type;
	raw_spin_unlock_irqrestore(&gpio->irq_lock, flags);
	schedule_delayed_work(&gpio->irq_work, msecs_to_jiffies(5));

	return 0;
}

static int ch34x_handle_simple_irq_compat(unsigned int virq)
{
	struct irq_data *data;
	struct irq_desc *desc;
	unsigned long flags;

	data = irq_get_irq_data(virq);
	if (!data)
		return -EINVAL;

	desc = irq_data_to_desc(data);
	if (!desc)
		return -EINVAL;

	local_irq_save(flags);

#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 3, 0)
	handle_simple_irq(desc);
#else
	handle_simple_irq(virq, desc);
#endif

	local_irq_restore(flags);
	return 0;
}

void ch34x_gpio_handle_interrupt(struct ch34x_device *ch34x_dev, const u8 *buf,
				 int len)
{
	struct ch34x_gpio *gpio = ch34x_dev->gpio;
	unsigned long flags;
	unsigned int i;

	if (!gpio || gpio->irq_base < 0)
		return;

	for (i = 0; i < gpio->chip.ngpio; i++) {
		int status = USB20_CMD_HEADER + gpio->pins[i].index;
		bool enabled;

		if (status >= len || !(buf[status] & BIT(3)))
			continue;

		raw_spin_lock_irqsave(&gpio->irq_lock, flags);
		enabled = gpio->irq_enabled[i];
		raw_spin_unlock_irqrestore(&gpio->irq_lock, flags);
		if (enabled)
			ch34x_handle_simple_irq_compat(gpio->irq_base + i);
	}
}

static int ch34x_irq_probe(struct ch34x_gpio *gpio)
{
	unsigned int i;
	int result;

	gpio->irq_chip.name = "ch34x";
	gpio->irq_chip.irq_unmask = ch34x_irq_enable;
	gpio->irq_chip.irq_mask = ch34x_irq_disable;
	gpio->irq_chip.irq_disable = ch34x_irq_disable;
	gpio->irq_chip.irq_set_type = ch34x_irq_set_type;

	result = irq_alloc_descs(-1, 0, gpio->chip.ngpio, 0);
	if (result < 0) {
		dev_err(gpio->chip.parent, "Failed to allocate IRQ descriptors: %d\n",
			result);
		return result;
	}

	gpio->irq_base = result;
	raw_spin_lock_init(&gpio->irq_lock);
	INIT_DELAYED_WORK(&gpio->irq_work, irq_set_work);

	for (i = 0; i < gpio->chip.ngpio; i++) {
		gpio->irq_types[i] = IRQ_TYPE_NONE;

		irq_set_chip(gpio->irq_base + i, &gpio->irq_chip);
		irq_set_chip_data(gpio->irq_base + i, gpio);
		irq_clear_status_flags(gpio->irq_base + i,
				       IRQ_NOREQUEST | IRQ_NOPROBE);
	}

	return 0;
}

static void ch34x_irq_remove(struct ch34x_gpio *gpio)
{
	if (gpio->irq_base < 0)
		return;

	cancel_delayed_work_sync(&gpio->irq_work);
	irq_free_descs(gpio->irq_base, gpio->chip.ngpio);
	gpio->irq_base = -1;
}

static int ch347gpio_control(struct ch34x_device *ch34x_dev, u8 *cfg_data,
			     u8 *status_data)
{
	u8 *io = ch34x_dev->bulkout_buf;
	int i, len;
	int ret = 0;

	mutex_lock(&ch34x_dev->io_mutex);

	i = 0;
	io[i++] = USB20_CMD_GPIO_CMD;
	io[i++] = CH347_GPIO_CNT;
	io[i++] = 0;
	memcpy(&io[i], cfg_data, CH347_GPIO_CNT);
	len = i + CH347_GPIO_CNT;

	if (ch34x_usb_transfer(ch34x_dev, len, 0) != len) {
		ret = -EPROTO;
		goto exit;
	}

	if (ch34x_usb_transfer(ch34x_dev, 0, len) != len) {
		ret = -EPROTO;
		goto exit;
	}

	if (status_data)
		memcpy(status_data, ch34x_dev->bulkin_buf + 3,
		       len - USB20_CMD_HEADER);

exit:
	mutex_unlock(&ch34x_dev->io_mutex);
	return ret;
}

static int ch347gpio_get(struct ch34x_device *ch34x_dev, u8 *cfg_data,
			 u8 *idir, u8 *idata)
{
	int j;
	u8 status_data[CH347_GPIO_CNT] = { 0 };

	if (ch347gpio_control(ch34x_dev, cfg_data, status_data))
		return -EPROTO;

	*idir = *idata = 0;
	for (j = 0; j < CH347_GPIO_CNT; j++) {
		/* Get direction bit */
		if (status_data[j] & BIT(7))
			*idir |= (1 << j);
		/* Get value bit */
		if (status_data[j] & BIT(6))
			*idata |= (1 << j);
	}
	return 0;
}

static int ch347gpio_set(struct ch34x_device *ch34x_dev, u8 ienable,
			 u8 idirout, u8 idataout)
{
	u8 cfg_data[CH347_GPIO_CNT] = { 0 };
	int i;

	for (i = 0; i < CH347_GPIO_CNT; i++) {
		if (ienable & (1 << i)) {
			cfg_data[i] |= BIT(7);
			cfg_data[i] |= BIT(6);
			if (idirout & (1 << i))
				cfg_data[i] |= BIT(5);
			else
				cfg_data[i] &= ~BIT(5);
			if (idirout & (1 << i)) {
				cfg_data[i] |= BIT(4);
				if (idataout & (1 << i))
					cfg_data[i] |= BIT(3);
				else
					cfg_data[i] &= ~BIT(3);
			}
		} else {
			cfg_data[i] &= ~BIT(7);
		}
	}
	if (ch347gpio_control(ch34x_dev, cfg_data, NULL))
		return -EPROTO;

	return 0;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(3, 8, 0)
static int ch34x_mphsi_gpio_get_direction(struct gpio_chip *chip,
					  unsigned offset)
{
	struct ch34x_gpio *gpio = gpiochip_get_data(chip);

	if (!gpio || offset >= chip->ngpio)
		return -EINVAL;

	return gpio->pins[offset].input;
}
#endif

static int ch34x_mphsi_gpio_set_direction(struct gpio_chip *chip,
					  unsigned offset, bool input,
					  int value)
{
	struct ch34x_gpio *gpio = gpiochip_get_data(chip);
	u8 ienable = 0x00, idirout = 0x00, idataout = 0x00;
	u8 gpioindex;

	if (!gpio || offset >= chip->ngpio)
		return -EINVAL;

	gpioindex = gpio->pins[offset].index;
	gpio->pins[offset].input = input;

	ienable = 1 << gpioindex;
	if (!input) {
		idirout = 1 << gpioindex;
		if (value)
			idataout = 1 << gpioindex;
	}

	return ch347gpio_set(gpio->parent, ienable, idirout, idataout);
}

static int ch34x_mphsi_gpio_direction_input(struct gpio_chip *chip,
					    unsigned int offset)
{
	return ch34x_mphsi_gpio_set_direction(chip, offset, true, 1);
}

static int ch34x_mphsi_gpio_direction_output(struct gpio_chip *chip,
					     unsigned int offset,
					     int value)
{
	return ch34x_mphsi_gpio_set_direction(chip, offset, false, value);
}

static int ch34x_mphsi_gpio_get(struct gpio_chip *chip, unsigned offset)
{
	struct ch34x_gpio *gpio = gpiochip_get_data(chip);
	int value;
	u8 cfg_data[CH347_GPIO_CNT] = { 0 };
	u8 idir;
	u8 idata;
	u8 gpioindex;
	int retval;

	if (!gpio || offset >= chip->ngpio)
		return -EINVAL;

	gpioindex = gpio->pins[offset].index;
	retval = ch347gpio_get(gpio->parent, cfg_data, &idir, &idata);
	if (retval)
		return retval;

	value = (idata & BIT(gpioindex)) ? 1 : 0;

	return value;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 17, 0)
static int ch34x_mphsi_gpio_set(struct gpio_chip *chip, unsigned offset,
				int value)
#else
static void ch34x_mphsi_gpio_set(struct gpio_chip *chip, unsigned offset,
				 int value)
#endif
{
	struct ch34x_gpio *gpio = gpiochip_get_data(chip);
	u8 ienable = 0x00, idirout = 0x00, idataout = 0x00;
	u8 gpioindex;

	if (!gpio || offset >= chip->ngpio) {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 17, 0)
		return -EINVAL;
#else
		return;
#endif
	}

	gpioindex = gpio->pins[offset].index;
	ienable = 1 << gpioindex;
	idirout = 1 << gpioindex;
	if (value)
		idataout = 1 << gpioindex;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 17, 0)
	return ch347gpio_set(gpio->parent, ienable, idirout, idataout);
#else
	ch347gpio_set(gpio->parent, ienable, idirout, idataout);
#endif
}

static int ch34x_gpio_lookup_irq(struct ch34x_gpio *gpio, unsigned int offset)
{
	if (!gpio || gpio->irq_base < 0)
		return -ENXIO;
	if (offset >= gpio->chip.ngpio)
		return -EINVAL;

	return gpio->irq_base + offset;
}

static int ch34x_gpio_to_irq(struct gpio_chip *chip, unsigned int offset)
{
	return ch34x_gpio_lookup_irq(gpiochip_get_data(chip), offset);
}

int ch34x_gpio_irq(struct ch34x_device *ch34x_dev, unsigned int offset)
{
	return ch34x_gpio_lookup_irq(ch34x_dev ? ch34x_dev->gpio : NULL, offset);
}

static void irq_set_work(struct work_struct *work)
{
	struct ch34x_gpio *gpio = container_of(to_delayed_work(work),
					     struct ch34x_gpio, irq_work);
	unsigned long flags;
	unsigned int irq, type;
	bool enabled;

	raw_spin_lock_irqsave(&gpio->irq_lock, flags);
	irq = gpio->irq_index;
	type = gpio->irq_types[irq];
	enabled = gpio->irq_enabled[irq];
	raw_spin_unlock_irqrestore(&gpio->irq_lock, flags);

	ch347_irq_control(gpio->parent, gpio->pins[irq].index, enabled, type);
}

#ifdef SYSFS_GPIO
static void ch34x_gpio_unexport(struct gpio_chip *gpio, unsigned int count)
{
	while (count) {
		count--;
		gpiod_unexport(gpio_to_desc(gpio->base + count));
		gpio_free(gpio->base + count);
	}
}
#endif

void ch34x_gpio_unregister(struct ch34x_device *ch34x_dev)
{
	struct gpio_chip *chip = &ch34x_dev->gpio->chip;

#ifdef SYSFS_GPIO
	ch34x_gpio_unexport(chip, chip->ngpio);
#endif
	gpiochip_remove(chip);
}

static int ch34x_gpio_bind(struct device *dev, struct device *master, void *data)
{
	struct ch34x_device *ch34x_dev = data;
	const struct ch34x_pin_config *pins;
	struct ch34x_gpio *gpio;
	unsigned int num_pins;
	struct gpio_chip *chip;
	bool has_irqs;
	int result;

	switch (ch34x_dev->chiptype) {
	case CHIP_CH347F:
		pins = ch347f_pins;
		num_pins = ARRAY_SIZE(ch347f_pins);
		has_irqs = true;
		break;
	case CHIP_CH347T:
		pins = ch347t_pins;
		num_pins = ARRAY_SIZE(ch347t_pins);
		has_irqs = ch34x_dev->firmver >= 0x0341;
		break;
	default:
		return -ENODEV;
	}

	gpio = devm_kzalloc(dev, sizeof(*gpio), GFP_KERNEL);
	if (!gpio)
		return -ENOMEM;

	gpio->parent = ch34x_dev;
	gpio->irq_base = -1;
	memcpy(gpio->pins, pins, num_pins * sizeof(*pins));

	chip = &gpio->chip;
	chip->label = "ch34x-mphsi-gpio";
	chip->parent = dev;
	chip->owner = THIS_MODULE;
	chip->base = (param_gpio_base >= 0) ? param_gpio_base : -1;
	chip->ngpio = num_pins;
	chip->can_sleep = 1;
#if LINUX_VERSION_CODE >= KERNEL_VERSION(3, 8, 0)
	chip->get_direction = ch34x_mphsi_gpio_get_direction;
#endif
	chip->direction_input = ch34x_mphsi_gpio_direction_input;
	chip->direction_output = ch34x_mphsi_gpio_direction_output;
	chip->get = ch34x_mphsi_gpio_get;
	chip->set = ch34x_mphsi_gpio_set;
	chip->to_irq = ch34x_gpio_to_irq;

	if (has_irqs) {
		result = ch34x_irq_probe(gpio);
		if (result)
			return result;
	}

	ch34x_dev->gpio = gpio;
	return 0;
}

static void ch34x_gpio_unbind(struct device *dev, struct device *master,
			     void *data)
{
	struct ch34x_device *ch34x_dev = data;

	ch34x_irq_remove(ch34x_dev->gpio);
	ch34x_dev->gpio = NULL;
}

int ch34x_gpio_register(struct ch34x_device *ch34x_dev)
{
	struct ch34x_gpio *gpio = ch34x_dev->gpio;
	struct gpio_chip *chip = &gpio->chip;
	int result;
#ifdef SYSFS_GPIO
	int i;
#endif

	result = gpiochip_add_data(chip, gpio);
	if (result) {
		dev_err(CH34X_USBDEV, "%s: Failed to register GPIOs: %d\n",
			__func__, result);
		return result;
	}

	dev_info(CH34X_USBDEV, "%s: Registered GPIOs from %d to %d\n",
		 __func__, chip->base, chip->base + chip->ngpio - 1);

#ifdef SYSFS_GPIO
	for (i = 0; i < chip->ngpio; i++) {
		result = gpio_request(chip->base + i,
				      "CH34X GPIO expander");
		if (result) {
			dev_err(CH34X_USBDEV, "%s: Failed to allocate pin %d\n",
				__func__, chip->base + i);
			goto unexport_pins;
		}
		result = gpiod_export(gpio_to_desc(chip->base + i), true);
		if (result) {
			dev_err(CH34X_USBDEV,
				"%s: Failed to export GPIO pin %d\n", __func__,
				chip->base + i);
			gpio_free(chip->base + i);
			goto unexport_pins;
		}
	}
#endif

	return 0;

#ifdef SYSFS_GPIO
unexport_pins:
	ch34x_gpio_unexport(chip, i);
	gpiochip_remove(chip);
	return result;
#endif
}

static const struct component_ops ch34x_gpio_component_ops = {
	.bind = ch34x_gpio_bind,
	.unbind = ch34x_gpio_unbind,
};

static int ch34x_gpio_platform_probe(struct platform_device *pdev)
{
	return component_add(&pdev->dev, &ch34x_gpio_component_ops);
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 12, 0)
static void ch34x_gpio_platform_remove(struct platform_device *pdev)
#else
static int ch34x_gpio_platform_remove(struct platform_device *pdev)
#endif
{
	component_del(&pdev->dev, &ch34x_gpio_component_ops);
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 12, 0)
	return 0;
#endif
}

struct platform_driver ch34x_gpio_driver = {
	.probe = ch34x_gpio_platform_probe,
	.remove = ch34x_gpio_platform_remove,
	.driver = {
		.name = CH34X_GPIO_CELL,
		.suppress_bind_attrs = true,
		.probe_type = PROBE_FORCE_SYNCHRONOUS,
	},
};
