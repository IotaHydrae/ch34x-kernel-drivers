# CH347F Linux USB 转 SPI、I²C 和 GPIO 驱动

# 1 概述

插入 CH347F 后，Linux 可通过它使用 SPI、I²C 和 GPIO，包括 GPIO 中断。模块目前只匹配 CH347F 的 USB 接口 04，设备 ID 为 `1a86:55de`。

`usb.c` 管理 USB 传输和拔插。MFD 框架为同一个 USB 接口创建 `ch34x-gpio`、`ch34x-spi` 和 `ch34x-i2c` 三个 platform 子设备。各 platform 驱动注册自己的控制器，并通过 component 框架通知 USB 父驱动就绪。拔出时，USB 父驱动先停止传输，再移除子设备。

CH341、CH347T、CH339W、CH9341C 的协议代码仍保留，本次 MFD 重构未验证这些型号，USB 匹配已关闭。下文涉及其他型号的引脚和工作模式仅作历史硬件参考。

## 1.1 CH347F SPI接口

| PIN脚 | SPI功能脚 | GPIO复用脚 |
| :---: | :-------: | :--------: |
|  13   |   SCS0    |     -      |
|   7   |   SCS1    |     -      |
|  14   |    SCK    |     -      |
|  16   |   MOSI    |     -      |
|  15   |   MISO    |     -      |

## 1.2 CH347T SPI接口（历史参考）

| PIN脚 | SPI功能脚 | GPIO复用脚 |
| :---: | :-------: | :--------: |
|   5   |   SCS0    |   gpio2    |
|   9   |   SCS1    |   gpio5    |
|   6   |    SCK    |   gpio0    |
|   8   |   MOSI    |     -      |
|   7   |   MISO    |   gpio1    |

SPI接口特性：

- SPI模式0/1/2/3
- SPI时钟频率60MHz~218.75KHz
- MSB/LSB传输
- 8位/16位传输
- 2路片选
- 片选高/低有效

## 1.3 CH9341C SPI接口（历史参考）

| PIN脚 | SPI功能脚 | GPIO复用脚 |
| :---: | :-------: | :--------: |
|  24   |   SCS0    |     -      |
|  17   |   SCS1    |   GPIO4    |
|  16   |   SCS2    |   GPIO5    |
|  15   |   SCS3    |   GPIO6    |
|  25   |    SCK    |     -      |
|  26   |   MOSI    |     -      |
|   1   |   MISO    |     -      |

SPI接口特性：

- SPI模式0/3
- SPI时钟频率24MHz~750KHz
- MSB/LSB传输
- 8位传输
- 4路片选
- 片选高/低有效

## 1.4 CH347F I2C接口

| PIN脚 | I2C功能脚 | GPIO复用脚 |
| :---: | :-------: | :--------: |
|  11   |    SCL    |     -      |
|  12   |    SDA    |     -      |

## 1.5 CH347T I2C接口（历史参考）

| PIN脚 | I2C功能脚 | GPIO复用脚 |
| :---: | :-------: | :--------: |
|  11   |    SCL    |   GPIO3    |
|  12   |    SDA    |     -      |

CH347F/T 的硬件支持 20 kHz、100 kHz、400 kHz、750 kHz 和 1 MHz 等 I²C 时钟。CH347F 驱动默认使用 100 kHz。

## 1.6 CH9341C I2C接口（历史参考）

| PIN脚 | I2C功能脚 | GPIO复用脚 |
| :---: | :-------: | :--------: |
|  22   |    SCL    |     -      |
|  23   |    SDA    |     -      |

CH9341C 的硬件支持 20 kHz、100 kHz、400 kHz 和 750 kHz 的 I²C 时钟。

## 1.7 CH347F GPIO接口

| PIN脚 | GPIO复用脚 | GPIO中断                                     |
| :---: | :--------: | -------------------------------------------- |
|  17   |   gpio0    | 支持，注：gpio0和gpio1的中断功能无法同时使用 |
|  18   |   gpio1    | 支持，注：gpio0和gpio1的中断功能无法同时使用 |
|  10   |   gpio2    | 支持                                         |
|   9   |   gpio3    | 支持                                         |
|  23   |   gpio4    | 支持                                         |
|  24   |   gpio5    | 支持                                         |
|  25   |   gpio6    | 支持                                         |
|  26   |   gpio7    | 支持                                         |

CH347F的硬件接口支持GPIO0~GPIO7，引脚未与SPI和I2C复用，此驱动开放支持了所有GPIO。

## 1.8 CH347T GPIO接口（历史参考）

| PIN脚 | GPIO复用脚 | GPIO中断 |
| :---: | :--------: | -------- |
|  15   |   gpio4    | 支持     |
|   2   |   gpio6    | 支持     |
|  13   |   gpio7    | 支持     |

CH347T 的部分 GPIO 与 SPI 和 I²C 复用。旧版驱动提供 GPIO4、GPIO6 和 GPIO7。

## 1.9 CH9341C GPIO接口（历史参考）

| PIN脚 | GPIO复用脚 | GPIO中断 |
| :---: | :--------: | -------- |
|  21   |   GPIO0    | 支持     |
|  20   |   GPIO1    | 支持     |
|  19   |   GPIO2    | 支持     |
|  18   |   GPIO3    |          |
|  17   |   GPIO4    |          |
|  16   |   GPIO5    |          |
|  15   |   GPIO6    |          |
|  13   |   GPIO7    | 支持     |
|  12   |   GPIO8    | 支持     |
|  11   |   GPIO9    | 支持     |

# 2 驱动操作说明

编译需要目标内核的头文件，内核需启用 `CONFIG_MFD_CORE`。

- 使用“make”或者其他方式编译此驱动，如果动态编译成功会生成“ch34x-mfd.ko”驱动模块
- 使用“sudo make load”或“sudo insmod ch34x-mfd.ko”动态加载驱动，使用此方式加载SPI总线号和GPIO起始序号会自动分配，也可以通过增加参数进行指定。
- 如：“sudo insmod ch34x-mfd.ko spi_bus_num=3 gpio_base_num=60”
- 使用“sudo make unload”或“sudo rmmod ch34x-mfd”卸载驱动
- 使用“sudo make install”将驱动开机自动工作
- 使用“sudo make uninstall”卸载该驱动

用 `lsusb` 确认 CH347F 枚举为 `1a86:55de`，再查看 `dmesg` 和 `/sys/bus/usb/drivers/mphsi-ch34x/` 确认接口已绑定。三个 MFD 子设备位于该 USB 接口下。可在 `/sys/class/spi_master/`、`/sys/bus/i2c/devices/` 和 `/sys/class/gpio/` 查看相应控制器。

# 3 接口应用

## 3.1 匹配SPI设备驱动程序

通过芯片配合该厂商驱动程序，可在Linux系统扩展出一路新的SPI主机(SPI Controller)接口，由于该SPI主机不属于SOC内部资源，所以不能在DTS文件中描述该SPI主机的资源信息，本节介绍一种自动匹配设备驱动程序的方法，底层原理等同于使用DTS方式。

SPI 示例设备默认关闭。若要启用，在 `spi.c` 中注释掉 `#undef SPI_AUTOPROBE` 并重新编译。

```c
#define SPI_AUTOPROBE
//#undef SPI_AUTOPROBE
```

#### 3.1.1 添加从机

在 `ch34x_spi_platform_probe()` 中设置设备名称、片选、时钟和模式。下面以片选 0、3 MHz 和 CH347F 的 GPIO1 中断为例。设备不需要中断时可省略 IRQ 设置。使用主机 GPIO 时，将对应的 GPIO 编号传给 `gpio_to_irq()`。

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

## 3.2 用户态访问SPI接口

### 3.2.1 适配方法

已创建的 SPI 设备绑定到 `spidev` 后，用户空间可通过对应的设备节点访问它。相关内核源码和文档如下。

- drivers\spi\spidev.c：是Linux 内核的SPI用户空间驱动。可以在 /dev目录下创建字符设备（如 /dev/spidev0.0），为应用程序提供标准的ioctl接口，使其能够直接配置SPI参数（模式、频率等）并进行数据传输。它是进行SPI硬件原型验证和调试的底层基础设施。
- tools\spi\spidev_test.c：是一个配套的 用户空间测试程序（源码位于 tools/spi/）。它并非内核模块，而是一个使用 spidev驱动接口的示例工具。其作用是演示如何正确调用驱动 API，并方便开发者快速验证 SPI 总线的功能和连通性。

- Documentation\spi\spidev.rst：spidev模块应用说明文档。

### 3.2.2 功能验证

SPI 从设备绑定到 `spidev` 后，可在 `/dev` 中查看相应节点。

```
root@user:/dev# ls /dev/spidev*
/dev/spidev0.0
```

根据设备名称规则 ```/dev/spidev<bus>.<cs>```，```<bus>```是驱动自动选择的总线号，```<cs>``` 是芯片指定引脚的片选信号

如果设备尚未绑定，可手动绑定。以下以总线 0、片选 1 为例。

```
# echo spidev > /sys/class/spi_master/spi0/spi0.1/driver_override
# echo spi0.1 > /sys/bus/spi/drivers/spidev/bind
```

可用以下命令将该驱动下尚未绑定的 SPI 从设备绑定到 `spidev`。请在 root shell 中执行。

```sh
for spi_device in /sys/bus/usb/drivers/mphsi-ch34x/*/ch34x-spi.*/spi_master/spi*/spi*.*; do
    [ -e "$spi_device/driver_override" ] || continue
    [ -L "$spi_device/driver" ] && continue
    echo spidev > "$spi_device/driver_override"
    echo "${spi_device##*/}" > /sys/bus/spi/drivers/spidev/bind
done
```

标准I/O函数如 ```open```, ```ioctl``` 和```close``` 可以直接和该spi slave进行通讯，打开SPI设备：

```
int spi = open("/dev/spidev0.0", O_RDWR);
```

设备打开成功后，可以使用 ```ioctl```函数修改SPI配置和传输数据等。

```
uint8_t mode = SPI_MODE_0;
uint8_t lsb = SPI_LSB_FIRST;
...
ioctl(spi, SPI_IOC_WR_MODE, &mode);
ioctl(spi, SPI_IOC_WR_LSB_FIRST, &lsb);
```

函数 ```ioctl```传输数据示例：

```
uint8_t *mosi; // output data
uint8_t *miso; // input data
...
// fill mosi with output data
...
struct spi_ioc_transfer spi_trans;
memset(&spi_trans, 0, sizeof(spi_trans));

spi_trans.tx_buf = (unsigned long) mosi;
spi_trans.rx_buf = (unsigned long) miso;
spi_trans.len = len;

int status = ioctl (spi, SPI_IOC_MESSAGE(1), &spi_trans);

// use input data in miso
```

完整的SPIDEV设备操作示例，可以参考内核源码目录下的**\tools\spi\spidev_test.c**文件。

## 3.3 匹配I2C设备驱动程序

通过芯片配合该厂商驱动程序，可在Linux系统扩展出一路新的I2C主机(I2C adapter)接口，由于该I2C主机不属于SOC内部资源，所以不能在DTS文件中描述该SPI主机的资源信息，本节介绍一种匹配设备驱动程序的方法，底层原理等同于使用DTS方式。

I²C 示例设备默认关闭。若要启用，在 `i2c.c` 中注释掉 `#undef I2C_AUTOPROBE` 并重新编译。

```c
#define I2C_AUTOPROBE
//#undef I2C_AUTOPROBE
```

若目标驱动提供 `id_table`，在 `ch34x_i2c_platform_probe()` 中使用其中的设备名称。下面以地址 `0x50` 的 `at24` 设备为例，可按需使用 CH347F 的 GPIO2 作为中断。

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

如I2C设备驱动程序，不包含 id_table 成员，则需要主动添加匹配参数，并调整 `ch34x_i2c_platform_probe()` 中的设备名称。

```c
static const struct i2c_device_id xxx_i2c_id[] = {
	{ "ch934x", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, xxx_i2c_id);

static struct i2c_driver xxx_i2c_driver = {
    ...
    .id_table = xxx_i2c_id, /* 新增该项 */
    .probe = xxx_i2c_probe,
    .remove = xxx_i2c_remove,
};
```

## 3.4 使用i2c-tools工具

驱动创建I2C Controller完成后，可以使用i2c-tools工具进行总线与设备的调试。

可以参考Blog：https://blog.csdn.net/WCH_TechGroup/article/details/131538476

## 3.5 用户态访问GPIO接口

使用 sysfs 时，目标内核需启用 `CONFIG_GPIO_SYSFS`。若要在绑定时自动导出 GPIO，在 `gpio.c` 中注释掉 `#undef SYSFS_GPIO` 并重新编译。

```c
#define SYSFS_GPIO
// #undef SYSFS_GPIO
```

用户空间访问GPIO，可以使用```sysfs```，对驱动支持的GPIO，可在如下系统目录下查看。

```bash
/sys/class/gpio/<gpio>/
```

```<gpio>```是定义在驱动变量 ```cH347*_board_config```中的GPIO名称 ，目录包含

- ```value``` 文件用于配置或读取GPIO电平
- ```edge```文件用于配置GPIO中断使能以及中断类型
- ```direction```文件用于改变支持双向GPIO的引脚方向

**注：**对文件的读写操作，用户需要指定的读写权限。

当前支持的中断类型包括：

- ```rising``` 上升沿中断
- ```falling``` 下降沿中断
- ```both``` 双边沿中断

### 3.5.1 打开GPIO

使用GPIO前，需要先打开```value```文件

```c
int  fd;

if ((fd = open("/sys/class/gpio/<gpio>/value", O_RDWR)) == -1) 
{
    perror("open");
    return -1;
}
```

 ```<gpio>```是GPIO的名称

### 3.5.2 设置GPIO方向

配置GPIO方向为input或output，可在root权限下简单地写入```in```或```out```字符串到```direction```文件。

```bash
echo out > /sys/class/gpio/gpio4/direction
```

### 3.5.3 设置GPIO输出

文件```value```打开后，可使用标准I/O函数进行读写，配置GPIO输出电平，可简单使用```write```函数，写入后GPIO会立刻输出指定电平。

```c
if (write(fd, value ? "1" : "0", 1) == -1) 
{
    perror ("write");
	return -1;
}
```

### 3.5.4 读取GPIO电平

读取GPIO电平，可简单使用```read```函数：

```c
char buf;

if (read(fd, &buf, 1) == -1) 
{
    perror("read");
    return -1;
}

value = (buf == '0') ? 0 : 1;
```

每一次读操作后，需要将文件位置指针需要重新定位到首字节。

```c
if (lseek(fd, 0, SEEK_SET) == -1) {
    perror("lseek");
    return -1;
}
```

### 3.5.5 使用GPIO中断

完整的使用GPIO中断功能的驱动例程：

```c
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

#define GPIO_NUMBER 509 /* modify with actual gpio number */

static irqreturn_t gpio_interrupt(int irq, void *dev_id)
{
	printk("gpio_interrupt callback.\n");

	return IRQ_HANDLED;
}

static int __init ch34x_gpio_init(void)
{
	unsigned long flags = IRQF_TRIGGER_FALLING;
	int ret;
	int irq;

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
	int irq;

	irq = gpio_to_irq(GPIO_NUMBER);
	free_irq(irq, NULL);
	gpio_free(GPIO_NUMBER);
	printk("gpio driver exit.\n");
}

module_init(ch34x_gpio_init);
module_exit(ch34x_gpio_exit);

MODULE_LICENSE("GPL");

```

## 3.6 芯片工作模式参考

这些模式描述芯片本身的功能。当前驱动只绑定 CH347F 的 SPI、I²C 和 GPIO USB 接口。

**CH341支持3种工作模式**

- 模式0: [串口]
- 模式1: [SPI+ I2C + GPIO]
- 模式2: [打印口]

**CH347F支持1种工作模式**

- 模式0: [串口 + SPI + I2C + JTAG +SWD]	

**CH347T支持4种模式**

- 模式0: [串口* 2] VCP/CDC 驱动模式
- 模式1: [SPI + I2C + 串口* 1]  VCP 驱动模式
- 模式2: [SPI + I2C + 串口* 1] HID 驱动模式
- 模式3: [JTAG + 串口* 1]  VCP 驱动模式

**CH339W支持1种工作模式**

- 模式0: [串口 + SPI + I2C + JTAG + ...]	

**CH9341C支持1种工作模式**

- 模式0: [SPI + I2C + PWM + GPIO]	

有技术问题，可以发邮件至技术邮箱: tech@wch.cn