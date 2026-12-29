# CH347F Linux 驱动

本工程使用 [Muse Lab CH347F USB-HS-Bridge 开发板](https://github.com/wuxx/USB-HS-Bridge/blob/master/doc/ch347f-1.png) 开发和测试。驱动只匹配 CH347F（`1a86:55de`，USB 接口 `04`），提供 SPI、I²C 和 8 路 GPIO。其他型号未经验证。

[English](README_EN.md)

## 编译和加载

需要 Linux 6.1 或更新版本的内核头文件，以及 USB、MFD（`CONFIG_MFD_CORE`）、SPI、I²C 和 GPIOLIB 支持。GPIO 中断需要 `CONFIG_GPIOLIB_IRQCHIP`。

```sh
make
sudo insmod ./ch34x-mfd.ko
```

用 clangd 时，在仓库根目录运行 `make compile_commands.json`。默认使用当前内核头文件，也可追加 `KERNELDIR=/path/to/kernel/build` 指定其他内核构建目录。该目标需要内核构建目录提供编译数据库生成脚本。

用 `i2cdetect -l` 查看 I²C 总线，用 `gpioinfo` 找到 `ch34x-mfd-gpio`。SPI 用户态测试需先创建 SPI 外设并绑定 [spidev](https://docs.kernel.org/spi/spidev.html#device-creation-driver-binding)。卸载用 `sudo rmmod ch34x_mfd`。

## Muse Lab 开发板接线

| 测试 | 板上丝印和接法 |
| --- | --- |
| I²C | `SCL`、`SDA`、`G` 分别接 AHT20（7 位地址 0x38）的时钟、数据和地。上拉电压应与开发板的 I/O 电平一致。 |
| SPI 回环 | 短接 `MO`（MOSI）和 `MI`（MISO）。`SCK`、`CS0`、`CS1` 留空。 |
| GPIO 回环和中断 | `TDI`（GPIO6）经 1 kΩ 接 `TDO`（GPIO5）。先将 GPIO5 设为输入，再驱动 GPIO6。 |

板上拨码一次只选一个 I/O 电压。用 3.3 V 逻辑时只打开第 4 位（`3V3`）。断电接线，回环时断开相应引脚上的外部设备。

Muse Lab 板上验证了 SPI 双片选回环（最长 4096 字节）、GPIO 电平和双边沿中断，以及 AHT20 温湿度采样。四路并发重叠约 19 秒，10 帧 AHT20 数据均通过 CRC-8 校验。访问无应答的 I²C 地址返回 ENXIO，随后 AHT20 仍可读取。

SPI 传输中解绑时，当前传输可以完成，随后可立即重绑。注入 I²C 探测失败后，三个子设备会全部清理。
