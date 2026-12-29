// SPDX-License-Identifier: GPL-2.0-or-later
/* CH347F GPIO controller. Copyright (C) 2026 WCH. */

#include <linux/bitops.h>
#include <linux/device.h>
#include <linux/gpio/driver.h>
#include <linux/irq.h>
#include <linux/irqdesc.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/version.h>
#include <linux/workqueue.h>

#include "ch34x.h"

#define CH347F_GPIO_COUNT 8
#define CH347F_CMD_GPIO 0xcc

/* Each command or reply has one byte per pin. */
#define CH347F_GPIO_UPDATE (BIT(7) | BIT(6))
#define CH347F_GPIO_OUTPUT (BIT(5) | BIT(4))
#define CH347F_GPIO_OUT_HIGH BIT(3)
#define CH347F_GPIO_IN_HIGH BIT(6)
#define CH347F_GPIO_IRQ_PENDING BIT(3)
#define CH347F_GPIO_IRQ_ENABLE BIT(2)
#define CH347F_GPIO_IRQ_LEVEL BIT(3)
#define CH347F_GPIO_IRQ_RISING BIT(0)
#define CH347F_GPIO_IRQ_BOTH BIT(1)

struct ch34x_gpio {
	struct ch34x_device *dev;
	struct gpio_chip chip;
	unsigned long input_pins;
#ifdef CONFIG_GPIOLIB_IRQCHIP
	/* USB completion and IRQ chip callbacks cannot take io_mutex. */
	raw_spinlock_t irq_lock;
	struct work_struct irq_work;
	/* Writers hold irq_lock. USB completion takes a lockless snapshot. */
	unsigned long irq_enabled;
	unsigned long irq_dirty;
	u8 irq_type[CH347F_GPIO_COUNT];
	bool irq_stopping;
#endif
};

static int gpio_base_num = -1;
module_param(gpio_base_num, int, 0600);
MODULE_PARM_DESC(gpio_base_num,
		 "GPIO base number (negative for dynamic allocation)");

static int ch347f_gpio_command_locked(struct ch34x_gpio *gpio, const u8 *config,
				      u8 *status)
{
	return ch34x_command_locked(gpio->dev, CH347F_CMD_GPIO, config,
				    CH347F_GPIO_COUNT, status,
				    CH347F_GPIO_COUNT);
}

static int ch347f_gpio_set_direction(struct gpio_chip *chip, unsigned int pin,
				     bool input, int value)
{
	struct ch34x_gpio *gpio = gpiochip_get_data(chip);
	u8 config[CH347F_GPIO_COUNT] = {};
	int ret;

	config[pin] = CH347F_GPIO_UPDATE;
	if (!input)
		config[pin] |= CH347F_GPIO_OUTPUT |
			       (value ? CH347F_GPIO_OUT_HIGH : 0);

	mutex_lock(&gpio->dev->io_mutex);
	ret = ch347f_gpio_command_locked(gpio, config, NULL);
	if (!ret)
		assign_bit(pin, &gpio->input_pins, input);
	mutex_unlock(&gpio->dev->io_mutex);
	return ret;
}

static int ch347f_gpio_get_direction(struct gpio_chip *chip, unsigned int pin)
{
	struct ch34x_gpio *gpio = gpiochip_get_data(chip);

	return test_bit(pin, &gpio->input_pins) ? GPIO_LINE_DIRECTION_IN :
						  GPIO_LINE_DIRECTION_OUT;
}

static int ch347f_gpio_direction_input(struct gpio_chip *chip, unsigned int pin)
{
	return ch347f_gpio_set_direction(chip, pin, true, 0);
}

static int ch347f_gpio_direction_output(struct gpio_chip *chip,
					unsigned int pin, int value)
{
	return ch347f_gpio_set_direction(chip, pin, false, value);
}

static int ch347f_gpio_get(struct gpio_chip *chip, unsigned int pin)
{
	struct ch34x_gpio *gpio = gpiochip_get_data(chip);
	const u8 config[CH347F_GPIO_COUNT] = {};
	u8 status[CH347F_GPIO_COUNT];
	int ret;

	mutex_lock(&gpio->dev->io_mutex);
	ret = ch347f_gpio_command_locked(gpio, config, status);
	mutex_unlock(&gpio->dev->io_mutex);
	return ret ? ret : !!(status[pin] & CH347F_GPIO_IN_HIGH);
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 17, 0)
static int ch347f_gpio_set(struct gpio_chip *chip, unsigned int pin, int value)
{
	return ch347f_gpio_direction_output(chip, pin, value);
}
#else
static void ch347f_gpio_set(struct gpio_chip *chip, unsigned int pin, int value)
{
	ch347f_gpio_direction_output(chip, pin, value);
}
#endif

#ifdef CONFIG_GPIOLIB_IRQCHIP
static void ch347f_gpio_queue_irq(struct ch34x_gpio *gpio, unsigned int pin)
{
	lockdep_assert_held(&gpio->irq_lock);
	if (gpio->irq_stopping)
		return;
	__set_bit(pin, &gpio->irq_dirty);
	schedule_work(&gpio->irq_work);
}

static void ch347f_gpio_irq_mask(struct irq_data *data)
{
	struct gpio_chip *chip = irq_data_get_irq_chip_data(data);
	struct ch34x_gpio *gpio = gpiochip_get_data(chip);
	unsigned int pin = irqd_to_hwirq(data);
	unsigned long flags;

	raw_spin_lock_irqsave(&gpio->irq_lock, flags);
	WRITE_ONCE(gpio->irq_enabled, gpio->irq_enabled & ~BIT(pin));
	ch347f_gpio_queue_irq(gpio, pin);
	raw_spin_unlock_irqrestore(&gpio->irq_lock, flags);
	gpiochip_disable_irq(chip, pin);
}

static void ch347f_gpio_irq_unmask(struct irq_data *data)
{
	struct gpio_chip *chip = irq_data_get_irq_chip_data(data);
	struct ch34x_gpio *gpio = gpiochip_get_data(chip);
	unsigned int pin = irqd_to_hwirq(data);
	unsigned long flags;

	gpiochip_enable_irq(chip, pin);
	raw_spin_lock_irqsave(&gpio->irq_lock, flags);
	WRITE_ONCE(gpio->irq_enabled, gpio->irq_enabled | BIT(pin));
	ch347f_gpio_queue_irq(gpio, pin);
	raw_spin_unlock_irqrestore(&gpio->irq_lock, flags);
}

static int ch347f_gpio_irq_set_type(struct irq_data *data, unsigned int type)
{
	struct gpio_chip *chip = irq_data_get_irq_chip_data(data);
	struct ch34x_gpio *gpio = gpiochip_get_data(chip);
	unsigned int pin = irqd_to_hwirq(data);
	unsigned long flags;
	u8 config = CH347F_GPIO_IRQ_ENABLE;

	switch (type) {
	case IRQ_TYPE_EDGE_FALLING:
		break;
	case IRQ_TYPE_EDGE_RISING:
		config |= CH347F_GPIO_IRQ_RISING;
		break;
	case IRQ_TYPE_EDGE_BOTH:
		config |= CH347F_GPIO_IRQ_BOTH;
		break;
	case IRQ_TYPE_LEVEL_LOW:
		config |= CH347F_GPIO_IRQ_LEVEL;
		break;
	case IRQ_TYPE_LEVEL_HIGH:
		config |= CH347F_GPIO_IRQ_LEVEL | CH347F_GPIO_IRQ_RISING;
		break;
	default:
		return -EINVAL;
	}

	raw_spin_lock_irqsave(&gpio->irq_lock, flags);
	gpio->irq_type[pin] = config;
	if (test_bit(pin, &gpio->irq_enabled))
		ch347f_gpio_queue_irq(gpio, pin);
	raw_spin_unlock_irqrestore(&gpio->irq_lock, flags);
	return 0;
}

static const struct irq_chip ch347f_gpio_irq_chip = {
	.name = "ch34x-mfd-gpio",
	.irq_mask = ch347f_gpio_irq_mask,
	.irq_unmask = ch347f_gpio_irq_unmask,
	.irq_disable = ch347f_gpio_irq_mask,
	.irq_set_type = ch347f_gpio_irq_set_type,
	.flags = IRQCHIP_IMMUTABLE,
	GPIOCHIP_IRQ_RESOURCE_HELPERS,
};

static void ch347f_gpio_irq_work(struct work_struct *work)
{
	struct ch34x_gpio *gpio =
		container_of(work, struct ch34x_gpio, irq_work);
	unsigned long flags;

	for (;;) {
		u8 config[CH347F_GPIO_COUNT] = {};
		unsigned int pin;
		bool enabled;
		u8 type;
		int ret;

		mutex_lock(&gpio->dev->io_mutex);
		raw_spin_lock_irqsave(&gpio->irq_lock, flags);
		if (!gpio->irq_dirty) {
			raw_spin_unlock_irqrestore(&gpio->irq_lock, flags);
			mutex_unlock(&gpio->dev->io_mutex);
			return;
		}
		pin = __ffs(gpio->irq_dirty);
		__clear_bit(pin, &gpio->irq_dirty);
		enabled = test_bit(pin, &gpio->irq_enabled);
		type = gpio->irq_type[pin];
		raw_spin_unlock_irqrestore(&gpio->irq_lock, flags);

		ret = 0;
		/* A line released from interrupt use may already be an output. */
		if (enabled || test_bit(pin, &gpio->input_pins)) {
			config[pin] = CH347F_GPIO_UPDATE | (enabled ? type : 0);
			ret = ch347f_gpio_command_locked(gpio, config, NULL);
			if (!ret)
				set_bit(pin, &gpio->input_pins);
		}
		mutex_unlock(&gpio->dev->io_mutex);
		if (ret && ret != -ENODEV && ret != -ESHUTDOWN)
			dev_err_ratelimited(
				gpio->chip.parent,
				"Failed to configure GPIO %u interrupt: %d\n",
				pin, ret);
	}
}

static void ch347f_gpio_stop_irqs(void *data)
{
	struct ch34x_gpio *gpio = data;
	unsigned long flags;

	/* The parent drains the USB interrupt URB before removing this child. */
	gpio->dev->gpio = NULL;
	raw_spin_lock_irqsave(&gpio->irq_lock, flags);
	gpio->irq_stopping = true;
	gpio->irq_dirty = 0;
	raw_spin_unlock_irqrestore(&gpio->irq_lock, flags);
	cancel_work_sync(&gpio->irq_work);
}
#endif

void ch34x_gpio_handle_interrupt(struct ch34x_device *dev, const u8 *buf,
				 int len)
{
#ifdef CONFIG_GPIOLIB_IRQCHIP
	struct ch34x_gpio *gpio = dev->gpio;
	unsigned long enabled;
	unsigned int pin;

	if (!gpio || !gpio->chip.irq.domain || len <= CH34X_FRAME_HEADER)
		return;

	enabled = READ_ONCE(gpio->irq_enabled);

	/* The USB parent stops the interrupt URB before removing the gpiochip. */
	for_each_set_bit(pin, &enabled, CH347F_GPIO_COUNT) {
		if (CH34X_FRAME_HEADER + pin >= (unsigned int)len)
			break;
		if (buf[CH34X_FRAME_HEADER + pin] & CH347F_GPIO_IRQ_PENDING)
			generic_handle_domain_irq_safe(gpio->chip.irq.domain,
						       pin);
	}
#endif
}

int ch34x_gpio_probe(struct device *dev, struct ch34x_device *ch34x)
{
	struct ch34x_gpio *gpio;
	struct gpio_chip *chip;
	int ret;

	gpio = devm_kzalloc(dev, sizeof(*gpio), GFP_KERNEL);
	if (!gpio)
		return -ENOMEM;

	gpio->dev = ch34x;
	gpio->input_pins = BIT(0) | BIT(5);
	chip = &gpio->chip;
	chip->label = "ch34x-mfd-gpio";
	chip->parent = dev;
	chip->owner = THIS_MODULE;
	chip->base = gpio_base_num;
	chip->ngpio = CH347F_GPIO_COUNT;
	chip->can_sleep = true;
	chip->get_direction = ch347f_gpio_get_direction;
	chip->direction_input = ch347f_gpio_direction_input;
	chip->direction_output = ch347f_gpio_direction_output;
	chip->get = ch347f_gpio_get;
	chip->set = ch347f_gpio_set;

#ifdef CONFIG_GPIOLIB_IRQCHIP
	raw_spin_lock_init(&gpio->irq_lock);
	INIT_WORK(&gpio->irq_work, ch347f_gpio_irq_work);
	if (ch34x->irq_urb) {
		gpio_irq_chip_set_chip(&chip->irq, &ch347f_gpio_irq_chip);
		/* USB completion dispatches events without a host parent IRQ. */
		chip->irq.handler = handle_simple_irq;
	}
#endif
	ret = devm_gpiochip_add_data(dev, chip, gpio);
#ifdef CONFIG_GPIOLIB_IRQCHIP
	if (ret)
		ch347f_gpio_stop_irqs(gpio);
	else if (ch34x->irq_urb) {
		/* Cancel pending IRQ work before devres removes the gpiochip. */
		ret = devm_add_action_or_reset(dev, ch347f_gpio_stop_irqs,
					       gpio);
		if (!ret)
			ch34x->gpio = gpio;
	}
#endif

	return ret;
}
