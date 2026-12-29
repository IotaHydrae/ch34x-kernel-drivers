# CH347F Linux USB to SPI, I²C, and GPIO Driver

## 1. Overview

The CH347F adds SPI, I²C, and GPIO with interrupts to a Linux host. This module currently matches only USB ID `1a86:55de`, interface 04, on the CH347F.

`usb.c` manages USB transfers and hotplug. The MFD framework creates `ch34x-gpio`, `ch34x-spi`, and `ch34x-i2c` platform devices under the same USB interface. Each platform driver registers its controller and reports readiness to the USB parent through the Linux component framework. On disconnect, the USB parent stops transfers and then removes the child devices.

The protocol code for CH341, CH347T, CH339W, and CH9341C remains in the tree. These chips are unverified with the MFD changes and USB matching is disabled for them. Their pinouts and operating modes remain as historical hardware reference.

### 1.1 CH347F SPI Interface

| **Pin** | **SPI Function** | **Multiplexed GPIO** |
| :-----: | :--------------: | :------------------: |
|   13    |       SCS0       |          -           |
|    7    |       SCS1       |          -           |
|   14    |       SCK        |          -           |
|   16    |       MOSI       |          -           |
|   15    |       MISO       |          -           |

### 1.2 CH347T SPI Interface (Historical Reference)

| **Pin** | **SPI Function** | **Multiplexed GPIO** |
| :-----: | :--------------: | :------------------: |
|    5    |       SCS0       |        GPIO2         |
|    9    |       SCS1       |        GPIO5         |
|    6    |       SCK        |        GPIO0         |
|    8    |       MOSI       |          -           |
|    7    |       MISO       |        GPIO1         |

**SPI Features:**

- SPI Modes: 0 / 1 / 2 / 3
- Clock Frequency: 218.75 kHz – 60 MHz
- Bit Ordering: MSB / LSB first
- Transfer Width: 8-bit / 16-bit
- Chip Select: 2 channels (Active High or Active Low)

### 1.3 CH9341C SPI Interface (Historical Reference)

| **Pin** | **SPI Function** | **Multiplexed GPIO** |
| :-----: | :--------------: | :------------------: |
|   24    |       SCS0       |          -           |
|   17    |       SCS1       |        GPIO4         |
|   16    |       SCS2       |        GPIO5         |
|   15    |       SCS3       |        GPIO6         |
|   25    |       SCK        |          -           |
|   26    |       MOSI       |          -           |
|    1    |       MISO       |          -           |

**SPI Features:**

- SPI Modes: 0 / 3
- Clock Frequency: 750 kHz – 24 MHz
- Bit Ordering: MSB / LSB first
- Transfer Width: 8-bit
- Chip Select: 4 channels (Active High or Active Low)

### 1.4 CH347F I2C Interface

| **Pin** | **I2C Function** | **Multiplexed GPIO** |
| :-----: | :--------------: | :------------------: |
|   11    |       SCL        |          -           |
|   12    |       SDA        |          -           |

### 1.5 CH347T I2C Interface (Historical Reference)

| **Pin** | **I2C Function** | **Multiplexed GPIO** |
| :-----: | :--------------: | :------------------: |
|   11    |       SCL        |        GPIO3         |
|   12    |       SDA        |          -           |

The CH347F/T hardware supports I²C clocks of 20 kHz, 100 kHz, 400 kHz, 750 kHz, and 1 MHz. The CH347F driver defaults to 100 kHz.

### 1.6 CH9341C I2C Interface (Historical Reference)

| **Pin** | **I2C Function** | **Multiplexed GPIO** |
| :-----: | :--------------: | :------------------: |
|   22    |       SCL        |          -           |
|   23    |       SDA        |          -           |

The CH9341C hardware supports I²C clocks of 20 kHz, 100 kHz, 400 kHz, and 750 kHz.

### 1.7 CH347F GPIO Interface

| **Pin** | **Multiplexed GPIO** | **GPIO Interrupt**                                           |
| :-----: | :------------------: | ------------------------------------------------------------ |
|   17    |        GPIO0         | Supported *(Note: GPIO0 and GPIO1 cannot be used for interrupts simultaneously)* |
|   18    |        GPIO1         | Supported *(Note: GPIO0 and GPIO1 cannot be used for interrupts simultaneously)* |
|   10    |        GPIO2         | Supported                                                    |
|    9    |        GPIO3         | Supported                                                    |
|   23    |        GPIO4         | Supported                                                    |
|   24    |        GPIO5         | Supported                                                    |
|   25    |        GPIO6         | Supported                                                    |
|   26    |        GPIO7         | Supported                                                    |

*Hardware supports GPIO0–GPIO7 without pin multiplexing conflicts against SPI/I2C; all GPIOs are exposed by this driver.*

### 1.8 CH347T GPIO Interface (Historical Reference)

| **Pin** | **Multiplexed GPIO** | **GPIO Interrupt** |
| :-----: | :------------------: | :----------------: |
|   15    |        GPIO4         |     Supported      |
|    2    |        GPIO6         |     Supported      |
|   13    |        GPIO7         |     Supported      |

*Some CH347T GPIOs share pins with SPI and I²C. The previous driver exposed GPIO4, GPIO6, and GPIO7.*

### 1.9 CH9341C GPIO Interface (Historical Reference)

| **Pin** | **Multiplexed GPIO** | **GPIO Interrupt** |
| ------- | -------------------- | ------------------ |
| 21      | GPIO0                | Supported          |
| 20      | GPIO1                | Supported          |
| 19      | GPIO2                | Supported          |
| 18      | GPIO3                | -                  |
| 17      | GPIO4                | -                  |
| 16      | GPIO5                | -                  |
| 15      | GPIO6                | -                  |
| 13      | GPIO7                | Supported          |
| 12      | GPIO8                | Supported          |
| 11      | GPIO9                | Supported          |

## 2. Driver Build & Operations

Building requires headers for the target kernel. The kernel must enable `CONFIG_MFD_CORE`.

- **Build Driver**: Run `make`. Upon successful dynamic compilation, `ch34x-mfd.ko` is generated.

- **Load Driver**: Run `sudo make load` or `sudo insmod ch34x-mfd.ko`. SPI bus numbers and GPIO base numbers are automatically assigned by default. Specific values can be passed via parameters:

  Bash

  ```
  sudo insmod ch34x-mfd.ko spi_bus_num=3 gpio_base_num=60
  ```

- **Unload Driver**: Run `sudo make unload` or `sudo rmmod ch34x-mfd`.

- **Install (Auto-load on boot)**: Run `sudo make install`.

- **Uninstall**: Run `sudo make uninstall`.

**Hardware Verification:**

Use `lsusb` to check that the CH347F enumerates as `1a86:55de`. Check `dmesg` and `/sys/bus/usb/drivers/mphsi-ch34x/` to confirm the driver bound to the interface. The three MFD devices appear below that interface. Check `/sys/class/spi_master/`, `/sys/bus/i2c/devices/`, and `/sys/class/gpio/` for the corresponding controllers.

## 3. Interface Applications

### 3.1 Matching SPI Device Drivers

Because this extended SPI master controller is not an internal SoC hardware block, its resources cannot be declared directly in the Device Tree Source (DTS). Instead, the driver supports auto-matching via hardcoded device definitions, achieving the same result as DTS-based probing.

The example SPI device is disabled by default. To enable it, comment out `#undef SPI_AUTOPROBE` in `spi.c` and rebuild.

```
#define SPI_AUTOPROBE
//#undef SPI_AUTOPROBE
```

#### 3.1.1 Adding an SPI Slave Device

Set the device name, chip select, clock, and mode in `ch34x_spi_platform_probe()`. This example uses chip select 0, a 3 MHz clock, and GPIO1 on the CH347F as the interrupt. Omit the IRQ setup if the device does not use an interrupt. For a host GPIO, pass its GPIO number to `gpio_to_irq()`.

```c
static int ch34x_spi_platform_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct ch34x_device *ch34x_dev = dev_get_drvdata(dev->parent);
	/* ... */
#ifdef SPI_AUTOPROBE
	struct spi_board_info ch34x_spi_slaves[4] = { 0 };
	struct spi_device *slave;
	int gpio_index = 1, irq;

	ch34x_spi_slaves[0].bus_num = ch34x_dev->master->bus_num;
	strcpy(ch34x_spi_slaves[0].modalias, "spidev");
	ch34x_spi_slaves[0].chip_select = 0;
	ch34x_spi_slaves[0].max_speed_hz = 3000000;
	ch34x_spi_slaves[0].mode = SPI_MODE_0;
	if (gpio_index < ch34x_dev->gpio_num) {
		irq = gpio_to_irq(ch34x_dev->gpio.base + gpio_index);
		if (irq > 0)
			ch34x_spi_slaves[0].irq = irq;
	}
	slave = spi_new_device(ch34x_dev->master, &ch34x_spi_slaves[0]);
	if (slave)
		dev_info(dev, "SPI device %s created\n", dev_name(&slave->dev));
#endif
	return 0;
}
```

### 3.2 Accessing SPI from User Space

#### 3.2.1 Adaptation Method

User-space applications can communicate via the standard `spidev` driver:

- `drivers/spi/spidev.c`: Kernel user-space SPI driver providing character devices (e.g., `/dev/spidev0.0`) and standard `ioctl` APIs.
- `tools/spi/spidev_test.c`: Kernel sample utility to test and verify SPI bus connectivity.
- `Documentation/spi/spidev.rst`: Documentation for `spidev`.

#### 3.2.2 Verification & Operations

Once an SPI device is created and bound to `spidev`, its node appears under `/dev/`.

```
root@user:/dev# ls /dev/spidev*
/dev/spidev0.0
```

Naming format: `/dev/spidev<bus>.<cs>`, where `<bus>` is the dynamically assigned SPI bus number and `<cs>` is the chip select index.

An unbound device can be bound manually. This example uses chip select 1 on bus 0.

```
echo spidev > /sys/class/spi_master/spi0/spi0.1/driver_override
echo spi0.1 > /sys/bus/spi/drivers/spidev/bind
```

To bind the unbound SPI devices on this driver to `spidev`, run the following in a root shell.

```sh
for spi_device in /sys/bus/usb/drivers/mphsi-ch34x/*/ch34x-spi.*/spi_master/spi*/spi*.*; do
    [ -e "$spi_device/driver_override" ] || continue
    [ -L "$spi_device/driver" ] && continue
    echo spidev > "$spi_device/driver_override"
    echo "${spi_device##*/}" > /sys/bus/spi/drivers/spidev/bind
done
```

**C Application Example:**

```
int spi = open("/dev/spidev0.0", O_RDWR);

uint8_t mode = SPI_MODE_0;
uint8_t lsb = SPI_LSB_FIRST;

ioctl(spi, SPI_IOC_WR_MODE, &mode);
ioctl(spi, SPI_IOC_WR_LSB_FIRST, &lsb);

// Transferring data:
struct spi_ioc_transfer spi_trans;
memset(&spi_trans, 0, sizeof(spi_trans));

spi_trans.tx_buf = (unsigned long)mosi;
spi_trans.rx_buf = (unsigned long)miso;
spi_trans.len = len;

int status = ioctl(spi, SPI_IOC_MESSAGE(1), &spi_trans);
```

### 3.3 Matching I2C Device Drivers

The example I²C device is disabled by default. To enable it, comment out `#undef I2C_AUTOPROBE` in `i2c.c` and rebuild.

```
#define I2C_AUTOPROBE
//#undef I2C_AUTOPROBE
```

If the target driver provides an `id_table`, use a matching device name in `ch34x_i2c_platform_probe()`. This example configures an `at24` at address `0x50` and uses GPIO2 on the CH347F when an interrupt is needed.

```c
static int ch34x_i2c_platform_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct ch34x_device *ch34x_dev = dev_get_drvdata(dev->parent);
	/* ... */
#ifdef I2C_AUTOPROBE
	struct i2c_board_info ch34x_i2c_slaves[3] = { 0 };
	struct i2c_client *client;
	int gpio_index = 2, irq;

	strcpy(ch34x_i2c_slaves[0].type, "at24");
	ch34x_i2c_slaves[0].addr = 0x50;
	if (gpio_index < ch34x_dev->gpio_num) {
		irq = gpio_to_irq(ch34x_dev->gpio.base + gpio_index);
		if (irq > 0)
			ch34x_i2c_slaves[0].irq = irq;
	}
	client = i2c_new_client_device(&ch34x_dev->adapter,
				       &ch34x_i2c_slaves[0]);
	if (IS_ERR_OR_NULL(client)) {
		retval = client ? PTR_ERR(client) : -ENODEV;
		goto remove_adapter;
	}
#endif
	/* ... */
}
```

If the target driver lacks an `id_table`, add one to the driver:

```
static const struct i2c_device_id xxx_i2c_id[] = {
    { "ch934x", 0 },
    { }
};
MODULE_DEVICE_TABLE(i2c, xxx_i2c_id);

static struct i2c_driver xxx_i2c_driver = {
    ...
    .id_table = xxx_i2c_id, /* Add this line */
    .probe = xxx_i2c_probe,
    .remove = xxx_i2c_remove,
};
```

### 3.4 Using `i2c-tools`

Once the I2C controller is registered, standard utilities such as `i2cdetect`, `i2cdump`, `i2cget`, and `i2cset` can be used to scan and debug devices on the bus.

### 3.5 Accessing GPIO from User Space

Sysfs requires `CONFIG_GPIO_SYSFS` in the target kernel. To export GPIOs automatically during binding, comment out `#undef SYSFS_GPIO` in `gpio.c` and rebuild.

```
#define SYSFS_GPIO
// #undef SYSFS_GPIO
```

Sysfs paths are created under `/sys/class/gpio/<gpio>/` with the following control files:

- `value`: Reads or writes the logic level (0 or 1).
- `edge`: Configures interrupt trigger types (`rising`, `falling`, `both`).
- `direction`: Configures pin direction (`in` or `out`).

#### 3.5.1 Opening GPIO

```
int fd = open("/sys/class/gpio/<gpio>/value", O_RDWR);
if (fd == -1) {
    perror("open");
    return -1;
}
```

#### 3.5.2 Setting Direction

```
echo out > /sys/class/gpio/gpio4/direction
```

#### 3.5.3 Writing Output

```
if (write(fd, value ? "1" : "0", 1) == -1) {
    perror("write");
    return -1;
}
```

#### 3.5.4 Reading Input

```
char buf;
if (read(fd, &buf, 1) == -1) {
    perror("read");
    return -1;
}
value = (buf == '0') ? 0 : 1;

// Reset offset for subsequent reads:
lseek(fd, 0, SEEK_SET);
```

#### 3.5.5 Kernel GPIO Interrupt Example

```
#include <linux/bitops.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/gpio.h>
#include <linux/of_gpio.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/uaccess.h>
#include <linux/irq.h>
#include <linux/timer.h>
#include <linux/interrupt.h>

#define GPIO_NUMBER 509 /* Replace with target system GPIO number */

static irqreturn_t gpio_interrupt(int irq, void *dev_id)
{
    printk("gpio_interrupt callback.\n");
    return IRQ_HANDLED;
}

static int __init ch34x_gpio_init(void)
{
    unsigned long flags = IRQF_TRIGGER_FALLING;
    int ret, irq;

    irq = gpio_to_irq(GPIO_NUMBER);
    printk("irq: %d\n", irq);

    ret = gpio_request(GPIO_NUMBER, "gpioint");
    if (ret) {
        printk("gpio_request failed.\n");
        goto exit;
    }

    ret = gpio_direction_input(GPIO_NUMBER);
    if (ret) {
        printk("gpio_direction_input failed.\n");
        gpio_free(GPIO_NUMBER);
        goto exit;
    }

    irq_set_irq_type(irq, flags);
    ret = request_irq(irq, gpio_interrupt, 0, "gpio_handler", NULL);
    printk("%s - request_irq = %d result = %d\n", __func__, irq, ret);

exit:
    return ret;
}

static void __exit ch34x_gpio_exit(void)
{
    int irq = gpio_to_irq(GPIO_NUMBER);
    free_irq(irq, NULL);
    gpio_free(GPIO_NUMBER);
    printk("gpio driver exit.\n");
}

module_init(ch34x_gpio_init);
module_exit(ch34x_gpio_exit);

MODULE_LICENSE("GPL");
```

### 3.6 Chip Operating Mode Reference

These modes describe hardware capabilities. The current driver binds only to the CH347F USB interface for SPI, I²C, and GPIO.

- **CH341**: Supports 3 operating modes
  - Mode 0: [UART]
  - Mode 1: [SPI + I2C + GPIO]
  - Mode 2: [Printer Port]
- **CH347F**: Supports 1 operating mode
  - Mode 0: [UART + SPI + I2C + JTAG + SWD]
- **CH347T**: Supports 4 operating modes
  - Mode 0: [UART * 2] (VCP / CDC mode)
  - Mode 1: [SPI + I2C + UART * 1] (VCP mode)
  - Mode 2: [SPI + I2C + UART * 1] (HID mode)
  - Mode 3: [JTAG + UART * 1] (VCP mode)
- **CH339W**: Supports 1 operating mode
  - Mode 0: [UART + SPI + I2C + JTAG + ...]
- **CH9341C**: Supports 1 operating mode
  - Mode 0: [SPI + I2C + PWM + GPIO]

For technical support, contact: **tech@wch.cn**