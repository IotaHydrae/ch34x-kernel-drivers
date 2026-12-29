# CH347F Linux driver

This driver is developed and tested on the [Muse Lab CH347F USB-HS-Bridge board](https://github.com/wuxx/USB-HS-Bridge/blob/master/doc/ch347f-1.png). It matches the CH347F (`1a86:55de`, USB interface `04`) and provides SPI, I²C, and eight GPIO lines. Other chip models are unverified.

[中文](README.md)

## Build and load

Use kernel headers for Linux 6.1 or newer. The kernel needs USB, MFD (`CONFIG_MFD_CORE`), SPI, I²C, and GPIOLIB support. GPIO interrupts require `CONFIG_GPIOLIB_IRQCHIP`.

```sh
make
sudo insmod ./ch34x-mfd.ko
```

For clangd, run `make compile_commands.json` in the repository root. It uses the running kernel headers by default. Append `KERNELDIR=/path/to/kernel/build` to select another kernel build directory. The build tree must include the kernel script that generates the compilation database.

Run `i2cdetect -l` to list I²C buses and `gpioinfo` to find `ch34x-mfd-gpio`. To test SPI from userspace, create an SPI device and bind it to [spidev](https://docs.kernel.org/spi/spidev.html#device-creation-driver-binding). Run `sudo rmmod ch34x_mfd` to unload the driver.

## Muse Lab board wiring

| Test | Board labels and wiring |
| --- | --- |
| I²C | Connect `SCL`, `SDA`, and `G` to the clock, data, and ground of the AHT20 (7-bit address 0x38). Match the pull-up voltage to the board's I/O voltage. |
| SPI loopback | Connect `MO` (MOSI) to `MI` (MISO). Leave `SCK`, `CS0`, and `CS1` open. |
| GPIO loopback and interrupts | Connect `TDI` (GPIO6) to `TDO` (GPIO5) through a 1 kΩ resistor. Configure GPIO5 as an input before driving GPIO6. |

Select only one I/O voltage on the DIP switch. For 3.3 V logic, turn on only switch 4 (`3V3`). Disconnect power before wiring and remove external devices from the loopback pins.

The Muse Lab board passed SPI loopback on both chip selects (up to 4096 bytes), GPIO level readback and interrupts on both edges, and AHT20 temperature and humidity sampling. The four concurrent tests overlapped for about 19 seconds, and all 10 AHT20 samples passed CRC-8. Reading an unresponsive I²C address returned ENXIO, and subsequent AHT20 reads still worked.

An in-flight SPI transfer completed during unbind, and the driver rebound immediately afterward. An injected I²C probe failure removed all three child devices.
