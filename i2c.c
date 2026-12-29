/*
 * CH347F USB to I2C adapter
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

#include <linux/device.h>
#include <linux/i2c.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/usb.h>

#include "ch34x.h"

#define CH347F_I2C_PACKET_SIZE 512
#define CH347F_I2C_MAX_COUNT 63
#define CH347F_I2C_STREAM 0xaa
#define CH347F_I2C_START 0x74
#define CH347F_I2C_STOP 0x75
#define CH347F_I2C_OUT 0x80
#define CH347F_I2C_IN 0xc0
#define CH347F_I2C_END 0x00
#define CH347F_I2C_SET_100KHZ 0x61
#define CH347F_I2C_NO_STRETCH 0x16
#define CH347F_I2C_ACK 0x01

static const struct i2c_adapter_quirks ch347f_i2c_quirks = {
	.flags = I2C_AQ_COMB_WRITE_THEN_READ | I2C_AQ_NO_CLK_STRETCH,
	.max_write_len = CH34X_BUFFER_SIZE - 5,
	.max_read_len = CH34X_BUFFER_SIZE - 5,
	.max_comb_1st_msg_len = CH34X_BUFFER_SIZE - 3,
	.max_comb_2nd_msg_len = CH34X_BUFFER_SIZE - 5,
};

static int ch347f_i2c_check_msgs(const struct i2c_msg *msgs, int num)
{
	int i;

	/* Zero-length messages work on their own as SMBus QUICK. */
	if (num == 2 && (!msgs[0].len || !msgs[1].len))
		return -EOPNOTSUPP;

	for (i = 0; i < num; i++) {
		/* The core handles PEC and provides any DMA-safe buffers. */
		if (msgs[i].flags &
		    ~(I2C_M_RD | I2C_M_DMA_SAFE | I2C_CLIENT_PEC))
			return -EOPNOTSUPP;
		if (msgs[i].addr > 0x7f)
			return -EINVAL;
	}
	return 0;
}

/* Pad the current packet when needed and start each packet with STREAM. */
static int ch347f_i2c_packet_room(u8 *cmd, size_t *pos, size_t needed)
{
	size_t room = CH347F_I2C_PACKET_SIZE - *pos % CH347F_I2C_PACKET_SIZE;

	/* The transfer buffer holds a whole number of packets. */
	if (*pos >= CH34X_BUFFER_SIZE)
		return -EMSGSIZE;
	if (room < needed) {
		memset(cmd + *pos, CH347F_I2C_END, room);
		*pos += room;
		if (*pos == CH34X_BUFFER_SIZE)
			return -EMSGSIZE;
		room = CH347F_I2C_PACKET_SIZE;
	}
	if (room == CH347F_I2C_PACKET_SIZE) {
		cmd[(*pos)++] = CH347F_I2C_STREAM;
		room--;
	}
	return room;
}

static int ch347f_i2c_encode_write(u8 *cmd, size_t *pos, u8 addr,
				   const u8 *data, size_t len)
{
	bool send_addr = true;

	do {
		size_t count;
		int room;

		room = ch347f_i2c_packet_room(cmd, pos, 3);
		if (room < 0)
			return room;
		/* Leave space for the OUT command and one spare byte. */
		count = min3((size_t)(room - 2), (size_t)CH347F_I2C_MAX_COUNT,
			     len + send_addr);
		cmd[(*pos)++] = CH347F_I2C_OUT | count;
		if (send_addr) {
			cmd[(*pos)++] = addr;
			count--;
			send_addr = false;
		}
		if (count) {
			memcpy(cmd + *pos, data, count);
			data += count;
			*pos += count;
			len -= count;
		}
	} while (len);
	return 0;
}

/* len is nonzero. packet_reply includes ACK bytes in the initial reply. */
static int ch347f_i2c_encode_read(u8 *cmd, size_t *pos, size_t len,
				  size_t packet_reply)
{
	int room;

	while (len > 1) {
		size_t count = min_t(size_t, len - 1, CH347F_I2C_MAX_COUNT);

		room = ch347f_i2c_packet_room(cmd, pos, 2);
		if (room < 0)
			return room;
		/* Keep one byte free in a reply packet for the final IN. */
		if (packet_reply + count >= CH347F_I2C_PACKET_SIZE) {
			memset(cmd + *pos, CH347F_I2C_END, room);
			*pos += room;
			packet_reply = 0;
			continue;
		}
		cmd[(*pos)++] = CH347F_I2C_IN | count;
		len -= count;
		packet_reply += count;
	}
	room = ch347f_i2c_packet_room(cmd, pos, 2);
	if (room < 0)
		return room;
	/* IN without a count reads the final byte and sends NACK. */
	cmd[(*pos)++] = CH347F_I2C_IN;
	return 0;
}

static int ch347f_i2c_encode(u8 *cmd, const struct i2c_msg *msg,
			     size_t write_len, size_t read_len, bool restart,
			     size_t ack_len)
{
	size_t pos = 0;
	u8 addr = (msg->addr << 1) | (msg->flags & I2C_M_RD);
	int room, ret;

	cmd[pos++] = CH347F_I2C_STREAM;
	cmd[pos++] = CH347F_I2C_START;
	ret = ch347f_i2c_encode_write(cmd, &pos, addr, msg->buf, write_len);
	if (ret)
		return ret;
	if (restart) {
		room = ch347f_i2c_packet_room(cmd, &pos, 4);
		if (room < 0)
			return room;
		cmd[pos++] = CH347F_I2C_START;
		cmd[pos++] = CH347F_I2C_OUT | 1;
		cmd[pos++] = addr | 1;
	}
	if (read_len) {
		ret = ch347f_i2c_encode_read(cmd, &pos, read_len, ack_len);
		if (ret)
			return ret;
	}

	room = ch347f_i2c_packet_room(cmd, &pos, 2);
	if (room < 0)
		return room;
	cmd[pos++] = CH347F_I2C_STOP;
	cmd[pos++] = CH347F_I2C_END;
	return pos;
}

static int ch347f_i2c_read_reply(struct ch34x_device *dev, size_t reply_len,
				 size_t ack_len, bool restart,
				 struct i2c_msg *read_msg)
{
	u8 *reply = dev->rx_buf;
	const u8 *bad_ack;
	int actual, ret;

	actual = ch34x_usb_rx(dev, reply, reply_len);
	if (actual < 0)
		return actual;
	/* An address NACK can end the reply after a single zero byte. */
	if (actual == 1 && !reply[0])
		return -ENXIO;
	ret = ch34x_usb_rx_exact(dev, reply + actual, reply_len - actual);
	if (ret)
		return ret;

	bad_ack = memchr_inv(reply, CH347F_I2C_ACK, ack_len);
	if (bad_ack) {
		if (*bad_ack)
			return -EPROTO;
		if (bad_ack == reply ||
		    (restart && bad_ack == reply + ack_len - 1))
			return -ENXIO;
		return -EREMOTEIO;
	}
	if (read_msg && read_msg->len)
		memcpy(read_msg->buf, reply + ack_len, read_msg->len);
	return 0;
}

static int ch34x_i2c_xfer(struct i2c_adapter *adapter, struct i2c_msg *msgs,
			  int num)
{
	struct ch34x_device *dev = adapter->algo_data;
	struct i2c_msg *read_msg = NULL;
	size_t write_len, read_len, ack_len, reply_len;
	bool restart;
	int cmd_len, ret;

	ret = ch347f_i2c_check_msgs(msgs, num);
	if (ret)
		return ret;

	/* The adapter quirks enforce a single message or same-address write/read. */
	if (num == 2)
		read_msg = &msgs[1];
	else if (msgs[0].flags & I2C_M_RD)
		read_msg = &msgs[0];
	write_len = msgs[0].flags & I2C_M_RD ? 0 : msgs[0].len;
	read_len = read_msg ? read_msg->len : 0;
	restart = num == 2;
	ack_len = 1 + write_len + restart;
	reply_len = ack_len + read_len;
	if (reply_len > CH34X_BUFFER_SIZE)
		return -EMSGSIZE;

	mutex_lock(&dev->io_mutex);
	cmd_len = ch347f_i2c_encode(dev->tx_buf, msgs, write_len, read_len,
				    restart, ack_len);
	if (cmd_len < 0) {
		ret = cmd_len;
		goto unlock;
	}
	ret = ch34x_exchange_locked(dev, cmd_len, 0);
	if (!ret)
		ret = ch347f_i2c_read_reply(dev, reply_len, ack_len, restart,
					    read_msg);
unlock:
	mutex_unlock(&dev->io_mutex);
	return ret ? ret : num;
}

static u32 ch34x_i2c_func(struct i2c_adapter *adapter)
{
	return I2C_FUNC_I2C | I2C_FUNC_SMBUS_EMUL;
}

static const struct i2c_algorithm ch34x_i2c_algorithm = {
	.master_xfer = ch34x_i2c_xfer,
	.functionality = ch34x_i2c_func,
};

static int ch347f_i2c_set_option_locked(struct ch34x_device *dev, u8 option)
{
	dev->tx_buf[0] = CH347F_I2C_STREAM;
	dev->tx_buf[1] = option;
	dev->tx_buf[2] = CH347F_I2C_END;
	return ch34x_exchange_locked(dev, 3, 0);
}

int ch34x_i2c_probe(struct device *dev, struct ch34x_device *ch34x)
{
	struct i2c_adapter *adapter;
	int ret;

	adapter = devm_kzalloc(dev, sizeof(*adapter), GFP_KERNEL);
	if (!adapter)
		return -ENOMEM;

	mutex_lock(&ch34x->io_mutex);
	ret = ch347f_i2c_set_option_locked(ch34x, CH347F_I2C_SET_100KHZ);
	if (!ret)
		ret = ch347f_i2c_set_option_locked(ch34x,
						   CH347F_I2C_NO_STRETCH);
	mutex_unlock(&ch34x->io_mutex);
	if (ret)
		return dev_err_probe(dev, ret,
				     "Failed to configure I2C controller\n");

	adapter->owner = THIS_MODULE;
	adapter->algo = &ch34x_i2c_algorithm;
	adapter->algo_data = ch34x;
	adapter->quirks = &ch347f_i2c_quirks;
	adapter->dev.parent = dev;
	snprintf(adapter->name, sizeof(adapter->name),
		 "ch34x-mfd-i2c at bus %03d device %03d",
		 ch34x->usb_dev->bus->busnum, ch34x->usb_dev->devnum);
	return devm_i2c_add_adapter(dev, adapter);
}
