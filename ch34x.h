/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CH34X_H
#define CH34X_H

#include <linux/mutex.h>
#include <linux/types.h>

#define CH34X_BUFFER_SIZE (64 * 1024)
#define CH34X_FRAME_HEADER 3

struct ch34x_gpio;
struct device;
struct urb;
struct usb_device;
struct usb_interface;

struct ch34x_device {
	struct usb_device *usb_dev;
	struct usb_interface *intf;

	/* Shared by all three controllers for a full command/reply. */
	struct mutex io_mutex;
	u8 *tx_buf;
	u8 *rx_buf;
	unsigned int bulk_in;
	unsigned int bulk_out;
	unsigned int reset_count;
	bool suspended;
	bool disconnected;

	struct urb *irq_urb;
	/* Published before IRQ submission, cleared after the URB is drained. */
	struct ch34x_gpio *gpio;
	int child_probe_result;
};

/* Hold io_mutex while using the shared buffers or these helpers. */
/* The frame length field can also carry SPI chip-select bits. */
u8 *ch34x_frame_init_locked(struct ch34x_device *dev, u8 opcode,
			    u16 length_field);
int ch34x_exchange_locked(struct ch34x_device *dev, size_t tx_len,
			  size_t rx_len);
/* After sending, read into the shared receive buffer while still locked. */
/* For nonzero len, return the first nonempty completion's byte count. */
int ch34x_usb_rx(struct ch34x_device *dev, u8 *buf, size_t len);
int ch34x_usb_rx_exact(struct ch34x_device *dev, u8 *buf, size_t len);
/* A NULL reply still drains the framed response from the device. */
int ch34x_command_locked(struct ch34x_device *dev, u8 opcode,
			 const void *payload, size_t payload_len, void *reply,
			 size_t reply_len);

int ch34x_gpio_probe(struct device *dev, struct ch34x_device *ch34x);
int ch34x_spi_probe(struct device *dev, struct ch34x_device *ch34x);
int ch34x_i2c_probe(struct device *dev, struct ch34x_device *ch34x);
void ch34x_gpio_handle_interrupt(struct ch34x_device *dev, const u8 *buf,
				 int len);

#endif
