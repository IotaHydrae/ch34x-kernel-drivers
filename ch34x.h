#ifndef _CH34X_H
#define _CH34X_H

#include <linux/kernel.h>
#include <linux/errno.h>
#include <linux/module.h>
#include <linux/types.h>
#include <linux/slab.h>
#include <linux/usb.h>
#include <linux/version.h>

#define CH34X_USBDEV (&(ch34x_dev->intf->dev))

#define CH34X_GPIO_CELL "ch34x-gpio"
#define CH34X_SPI_CELL "ch34x-spi"
#define CH34X_I2C_CELL "ch34x-i2c"

#define MAX_BUFFER_LENGTH (64 * 1024)

#define CH34X_SPI_MAX_XFER_SIZE (64 * 1024 - 16 * USB20_CMD_HEADER)

#define CH341_USB_MAX_BULK_SIZE 32

#define CH341_CMD_SPI_STREAM 0xA8 /* CH341 SPI command */
#define CH341_CMD_UIO_STREAM 0xAB /* UIO command */

#define CH341_SPI_MAX_NUM_DEVICES 3
#define CH341_SPI_MIN_FREQ 400
#define CH341_SPI_MAX_FREQ 1e6

#define CH341_CMD_UIO_STM_IN 0x00
#define CH341_CMD_UIO_STM_OUT 0x80
#define CH341_CMD_UIO_STM_DIR 0x40
#define CH341_CMD_UIO_STM_END 0x20

#define CH341_CMD_I2C_STREAM 0xAA
#define CH341_CMD_I2C_STM_STA 0x74
#define CH341_CMD_I2C_STM_STO 0x75
#define CH341_CMD_I2C_STM_OUT 0x80
#define CH341_CMD_I2C_STM_IN 0xC0
#define CH341_CMD_I2C_STM_SET 0x60
#define CH341_CMD_I2C_STM_END 0x00

#define CH347_SPI_MAX_BULK_SIZE (4096 - USB20_CMD_HEADER)
#define CH347_USB_BULK_EPSIZE 512
#define CH347_USB_MAX_INTR_SIZE 512

#define CH347_SPI_MAX_NUM_DEVICES 2
#define CH347_SPI_MIN_FREQ 218750
#define CH347_SPI_MAX_FREQ 60e6

#define SCK_BIT (1 << 3)
#define MOSI_BIT (1 << 5)
#define MISO_BIT (1 << 7)

#define SET_CS 0

#define SPI_CPOL_Low ((u16)0x0000)
#define SPI_CPOL_High ((u16)0x0002)

#define SPI_CPHA_1Edge ((u16)0x0000)
#define SPI_CPHA_2Edge ((u16)0x0001)

#define USB20_CMD_HEADER 3
#define USB20_CMD_SPI_INIT 0xC0
#define USB20_CMD_SPI_CONTROL 0xC1
#define USB20_CMD_SPI_RD_WR 0xC2
#define USB20_CMD_SPI_BLCK_RD 0xC3
#define USB20_CMD_SPI_BLCK_WR 0xC4
#define USB20_CMD_INFO_RD 0xCA
#define USB20_CMD_SPI_CLK_INIT 0xE1
#define USB20_CMD_FUNC_SWITCH 0xE2

#define CH347_CMD_I2C_STM_MAX 0x3F
#define CH347_CMD_I2C_STRETCH_Y 0x15
#define CH347_CMD_I2C_STRETCH_N 0x16

#define I2C_SPEED_100K 1

#define DEFAULT_TIMEOUT 1000
#define CH34X_NW 4

#ifndef USB_DEVICE_INTERFACE_NUMBER
#define USB_DEVICE_INTERFACE_NUMBER(vend, prod, num)   \
	.match_flags = USB_DEVICE_ID_MATCH_DEVICE |    \
		       USB_DEVICE_ID_MATCH_INT_NUMBER, \
	.idVendor = (vend), .idProduct = (prod),       \
	.bInterfaceNumber = (num)
#endif

typedef enum _CHIP_TYPE {
	CHIP_CH341 = 0,
	CHIP_CH347F = 1,
	CHIP_CH347T = 2,
} CHIP_TYPE;

struct ch34x_device;
struct ch34x_gpio;
struct i2c_adapter;
struct ch34x_spi;
struct platform_driver;

struct ch34x_wb {
	struct ch34x_device *instance;
	unsigned char *buf;
	dma_addr_t dmah;
	int len;
	int use;
	struct urb *urb;
};

/* Device specific structure */
struct ch34x_device {
	struct mutex io_mutex;
	struct usb_device *usb_dev; /* usb device */
	struct usb_interface *intf; /* usb interface */

	const struct usb_endpoint_descriptor *bulk_in;
	const struct usb_endpoint_descriptor *bulk_out;
	const struct usb_endpoint_descriptor *intr_in;

	u8 *bulkin_buf; /* usb bulk in buffer */
	u8 *bulkout_buf; /* usb bulk out buffer */
	u8 *intrin_buf; /* usb interrupt in buffer */
	wait_queue_head_t wq_send; /* for usb write */
	struct ch34x_wb wb[CH34X_NW];
	int transmitting;
	unsigned int susp_count; /* number of suspended interfaces */
	bool disconnecting; /* device is being disconnected */
	bool intr_enabled;
	bool resetting;
	spinlock_t write_lock;

	struct urb *intr_urb;

	CHIP_TYPE chiptype;
	u16 firmver;
	struct ch34x_gpio *gpio;
	struct ch34x_spi *spi;
	struct i2c_adapter *i2c;
};

extern struct platform_driver ch34x_gpio_driver;
extern struct platform_driver ch34x_spi_driver;
extern struct platform_driver ch34x_i2c_driver;

int ch34x_gpio_register(struct ch34x_device *ch34x_dev);
void ch34x_gpio_unregister(struct ch34x_device *ch34x_dev);
int ch34x_spi_register(struct ch34x_device *ch34x_dev);
void ch34x_spi_unregister(struct ch34x_device *ch34x_dev);
int ch34x_i2c_register(struct ch34x_device *ch34x_dev);
void ch34x_i2c_unregister(struct ch34x_device *ch34x_dev);

int ch34x_usb_transfer(struct ch34x_device *ch34x_dev, int out_len, int in_len);
bool ch347_func_switch(struct ch34x_device *ch34x_dev, int index);
int ch34x_gpio_irq(struct ch34x_device *ch34x_dev, unsigned int offset);
void ch34x_gpio_handle_interrupt(struct ch34x_device *ch34x_dev, const u8 *buf,
				 int len);

#endif
