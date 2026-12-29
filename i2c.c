/*
 * MPHSI I2C driver layer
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

#include "ch34x.h"

#define I2C_AUTOPROBE
#undef I2C_AUTOPROBE

static int ch34x_i2c_check_dev(struct ch34x_device *ch34x_dev, u8 addr)
{
	int retval;

	ch34x_dev->bulkout_buf[0] = CH341_CMD_I2C_STREAM;
	ch34x_dev->bulkout_buf[1] = CH341_CMD_I2C_STM_STA;
	ch34x_dev->bulkout_buf[2] =
		CH341_CMD_I2C_STM_OUT; /* NOTE: must be zero length otherwise it
					  messes up the device */
	ch34x_dev->bulkout_buf[3] = (addr << 1) | 0x01;
	ch34x_dev->bulkout_buf[4] = CH341_CMD_I2C_STM_IN;
	ch34x_dev->bulkout_buf[5] = CH341_CMD_I2C_STM_STO;
	ch34x_dev->bulkout_buf[6] = CH341_CMD_I2C_STM_END;

	retval = ch34x_usb_transfer(ch34x_dev, CH_ALL, 6, 2);
	if (retval < 0)
		goto exit;

	if (ch34x_dev->chiptype == CHIP_CH341) {
		if (ch34x_dev->bulkin_buf[0] & 0x80) {
			retval = -ETIMEDOUT;
			goto exit;
		}
	} else {
		if (ch34x_dev->bulkin_buf[0] == 0x00) {
			retval = -ETIMEDOUT;
			goto exit;
		}
	}
exit:
	return retval;
}

static int ch341_i2c_stream(struct ch34x_device *ch34x_dev, u32 txlen,
			    void *txbuf, u32 rxlen, void *rxbuf)
{
	int i, j, len;
	int retval = 0;
	u8 *io = ch34x_dev->bulkout_buf;

	i = 0;
	io[i++] = CH341_CMD_I2C_STREAM;
	io[i++] = CH341_CMD_I2C_STM_STA;

	if (txlen) {
		for (j = 0; j < txlen;) {
			len = CH341_USB_MAX_BULK_SIZE -
			      i % CH341_USB_MAX_BULK_SIZE;
			if (len <= 2) {
				while (len--)
					io[i++] = CH341_CMD_I2C_STM_END;
				len = CH341_USB_MAX_BULK_SIZE;
			}
			if (len >= CH341_USB_MAX_BULK_SIZE) {
				io[i++] = CH341_CMD_I2C_STREAM;
				len = CH341_USB_MAX_BULK_SIZE - 1;
			}
			len--;
			len--;
			if (len > txlen - j)
				len = txlen - j;
			io[i++] = (u8)(CH341_CMD_I2C_STM_OUT | len);
			while (len--)
				io[i++] = *((u8 *)txbuf + j++);
		}
	}

	if (rxlen) {
		len = CH341_USB_MAX_BULK_SIZE -
		      i % CH341_USB_MAX_BULK_SIZE;
		if (len <= 3) {
			while (len--)
				io[i++] = CH341_CMD_I2C_STM_END;
			len = CH341_USB_MAX_BULK_SIZE;
		}
		if (len >= CH341_USB_MAX_BULK_SIZE)
			io[i++] = CH341_CMD_I2C_STREAM;
		if (txlen > 1) {
			io[i++] = CH341_CMD_I2C_STM_STA;
			io[i++] = (u8)(CH341_CMD_I2C_STM_OUT | 1);
			io[i++] = *(u8 *)txbuf | 0x01;
		} else if (txlen) {
			i--;
			io[i++] = *(u8 *)txbuf | 0x01;
		}
		for (j = 1; j < rxlen;) {
			len = CH341_USB_MAX_BULK_SIZE -
			      i % CH341_USB_MAX_BULK_SIZE;
			if (len <= 1) {
				if (len)
					io[i++] = CH341_CMD_I2C_STM_END;
				len = CH341_USB_MAX_BULK_SIZE;
			}
			if (len >= CH341_USB_MAX_BULK_SIZE)
				io[i++] = CH341_CMD_I2C_STREAM;
			len = (rxlen - j) >= CH341_USB_MAX_BULK_SIZE ?
				      CH341_USB_MAX_BULK_SIZE :
				      (rxlen - j);
			io[i++] = (u8)(CH341_CMD_I2C_STM_IN | len);
			j += len;
			if (len >= CH341_USB_MAX_BULK_SIZE) {
				io[i] = CH341_CMD_I2C_STM_END;
				i += CH341_USB_MAX_BULK_SIZE -
				     i % CH341_USB_MAX_BULK_SIZE;
			}
		}
		len = CH341_USB_MAX_BULK_SIZE -
		      i % CH341_USB_MAX_BULK_SIZE;
		if (len <= 1) {
			if (len)
				io[i++] = CH341_CMD_I2C_STM_END;
			len = CH341_USB_MAX_BULK_SIZE;
		}
		if (len >= CH341_USB_MAX_BULK_SIZE)
			io[i++] = CH341_CMD_I2C_STREAM;
		io[i++] = CH341_CMD_I2C_STM_IN;
	}
	len = CH341_USB_MAX_BULK_SIZE - i % CH341_USB_MAX_BULK_SIZE;
	if (len <= 1) {
		if (len)
			io[i++] = CH341_CMD_I2C_STM_END;
		len = CH341_USB_MAX_BULK_SIZE;
	}
	if (len >= CH341_USB_MAX_BULK_SIZE)
		io[i++] = CH341_CMD_I2C_STREAM;
	io[i++] = CH341_CMD_I2C_STM_STO;
	io[i++] = CH341_CMD_I2C_STM_END;
	len = 0;

	if (rxlen) {
		len = ch34x_usb_transfer(ch34x_dev, CH_ALL, i, rxlen);
		if (len != rxlen) {
			retval = -EPROTO;
			goto error;
		}
		memcpy(rxbuf, ch34x_dev->bulkin_buf, rxlen);
	} else {
		len = ch34x_usb_transfer(ch34x_dev, CH_ALL, i, 0);
		if (len != i) {
			retval = -EPROTO;
			goto error;
		}
	}
error:
	return retval;
}

static int ch347_i2c_stream(struct ch34x_device *ch34x_dev, u32 txlen,
			    void *txbuf, u32 rxlen, void *rxbuf)
{
	int i, j, k, len;
	int retval = 0;
	int ackbits = 0;
	int t_ackbits;
	int packnum = 1;
	int readnum = 0;
	u8 *io = ch34x_dev->bulkout_buf;

	i = 0;
	ackbits = 0;
	io[i++] = CH341_CMD_I2C_STREAM;
	io[i++] = CH341_CMD_I2C_STM_STA;

	if (txlen) {
		for (j = 0; j < txlen;) {
			len = CH347_USB_BULK_EPSIZE -
			      i % CH347_USB_BULK_EPSIZE;
			if (len <= 2) {
				while (len--)
					io[i++] = CH341_CMD_I2C_STM_END;
				len = CH347_USB_BULK_EPSIZE;
			}
			if (len >= CH347_USB_BULK_EPSIZE) {
				io[i++] = CH341_CMD_I2C_STREAM;
				len = CH347_USB_BULK_EPSIZE - 1;
				packnum++;
			}
			len--;
			len--;
			if (len > CH347_CMD_I2C_STM_MAX)
				len = CH347_CMD_I2C_STM_MAX;
			if (len > txlen - j)
				len = txlen - j;
			io[i++] = (u8)(CH341_CMD_I2C_STM_OUT | len);
			ackbits += len;
			while (len--)
				io[i++] = *((u8 *)txbuf + j++);
		}
	}

	if (rxlen) {
		len = CH347_USB_BULK_EPSIZE - i % CH347_USB_BULK_EPSIZE;
		if (len <= 3) {
			while (len--)
				io[i++] = CH341_CMD_I2C_STM_END;
			len = CH347_USB_BULK_EPSIZE;
		}
		if (len >= CH347_USB_BULK_EPSIZE)
			io[i++] = CH341_CMD_I2C_STREAM;
		if (txlen > 1) {
			io[i++] = CH341_CMD_I2C_STM_STA;
			io[i++] = (u8)(CH341_CMD_I2C_STM_OUT | 1);
			io[i++] = *(u8 *)txbuf | 0x01;
			ackbits += 1;
		} else if (txlen) {
			i--;
			io[i++] = *(u8 *)txbuf | 0x01;
		}
		t_ackbits = ackbits;
		for (j = 1; j < rxlen;) {
			len = CH347_USB_BULK_EPSIZE -
			      i % CH347_USB_BULK_EPSIZE;
			if (len <= 1) {
				if (len)
					io[i++] = CH341_CMD_I2C_STM_END;
				len = CH347_USB_BULK_EPSIZE;
			}
			if (len >= CH347_USB_BULK_EPSIZE) {
				io[i++] = CH341_CMD_I2C_STREAM;
				packnum++;
			}
			len = (rxlen - j) >= CH347_CMD_I2C_STM_MAX ?
				      CH347_CMD_I2C_STM_MAX :
				      (rxlen - j);
			if ((readnum + len) >=
			    (CH347_USB_BULK_EPSIZE - t_ackbits)) {
				len = CH347_USB_BULK_EPSIZE -
				      i % CH347_USB_BULK_EPSIZE;
				while (len--)
					io[i++] = CH341_CMD_I2C_STM_END;
				readnum = 0;
				t_ackbits = 0;
				continue;
			}
			io[i++] = (u8)(CH341_CMD_I2C_STM_IN | len);
			j += len;
			readnum += len;
		}
		len = CH347_USB_BULK_EPSIZE - i % CH347_USB_BULK_EPSIZE;
		if (len <= 1) {
			if (len)
				io[i++] = CH341_CMD_I2C_STM_END;
			len = CH347_USB_BULK_EPSIZE;
		}
		if (len >= CH347_USB_BULK_EPSIZE)
			io[i++] = CH341_CMD_I2C_STREAM;
		io[i++] = CH341_CMD_I2C_STM_IN;
	}
	len = CH347_USB_BULK_EPSIZE - i % CH347_USB_BULK_EPSIZE;
	if (len <= 1) {
		if (len)
			io[i++] = CH341_CMD_I2C_STM_END;
		len = CH347_USB_BULK_EPSIZE;
	}
	if (len >= CH347_USB_BULK_EPSIZE)
		io[i++] = CH341_CMD_I2C_STREAM;
	io[i++] = CH341_CMD_I2C_STM_STO;
	io[i++] = CH341_CMD_I2C_STM_END;
	len = 0;

	if (rxlen) {
		len = ch34x_usb_transfer(ch34x_dev, CH_ALL, i,
					 rxlen + ackbits);
		if (len != (rxlen + ackbits)) {
			retval = -EPROTO;
			goto error;
		}

		for (k = 0; k < ackbits; k++) {
			if (ch34x_dev->bulkin_buf[k] != 0x01) {
				retval = -EPROTO;
				goto error;
			}
		}
		len -= ackbits;
		memmove(ch34x_dev->bulkin_buf,
			ch34x_dev->bulkin_buf + ackbits, len);
		memcpy(rxbuf, ch34x_dev->bulkin_buf, rxlen);
	} else {
		len = ch34x_usb_transfer(ch34x_dev, CH_ALL, i, ackbits);
		if (len != ackbits) {
			retval = -EPROTO;
			goto error;
		}

		for (k = 0; k < ackbits; k++) {
			if (ch34x_dev->bulkin_buf[k] != 0x01) {
				retval = -EPROTO;
				goto error;
			}
		}
	}
error:
	return retval;
}

static int ch9341_i2c_stream(struct ch34x_device *ch34x_dev, u32 txlen,
			     void *txbuf, u32 rxlen, void *rxbuf)
{
	int i;
	int retval = 0;
	int ackbits = 0;
	int t_ackbits;
	u8 *io = ch34x_dev->bulkout_buf;

	u32 windex = 0, rindex = 0;
	u32 wlen_single = 0, rlen_single = 0;
	bool tstart, tstop;
	u32 ilen, olen, tlen;
	bool lastwrite = false, lastread = false;
	bool firstwrite = true, firstread = false;

	if (txlen && rxlen) {
		firstread = true;
	}

retry:
	if ((windex + CH9341_I2C_MAX_LENGTH) >= txlen) {
		wlen_single = txlen - windex;
		lastwrite = true;
	} else
		wlen_single = CH9341_I2C_MAX_LENGTH;

	if (lastwrite) {
		if ((rindex + CH9341_I2C_MAX_LENGTH) >= rxlen) {
			rlen_single = rxlen - rindex;
			lastread = true;
		} else
			rlen_single = CH9341_I2C_MAX_LENGTH;
	} else
		rlen_single = 0;

	if (firstwrite) {
		tstart = true;
		firstwrite = false;
	} else
		tstart = false;

	if (rxlen == 0) {
		if (lastwrite)
			tstop = true;
		else
			tstop = false;
	} else {
		if (lastread) {
			tstop = true;
		} else
			tstop = false;
	}

	i = 0;
	ackbits = 0;
	io[i++] = CH9341_CMD_I2C_STREAM;
	io[i++] = (u8)~CH9341_CMD_I2C_STREAM;
	io[i++] = 0x00;
	io[i++] = 0x00;

	if (tstart) {
		io[i++] = 0x00;
		io[i++] = CH9341_CMD_I2C_NEW_STM_START << 3;
	}

	if (wlen_single) {
		if (tstart) {
			io[i++] = 0x00;
			io[i++] = (u8)((CH9341_CMD_I2C_NEW_STM_ADDR << 3) |
				       0x00);
			io[i++] = *(u8 *)txbuf;
			tlen = wlen_single - 1;
			io[i++] = (u8)tlen;
			io[i++] = (u8)((CH9341_CMD_I2C_NEW_STM_OUT << 3) |
				       (tlen >> 8));
			memcpy(io + i, txbuf + 1, tlen);
			i += tlen;
			ackbits += wlen_single;

		} else {
			tlen = wlen_single;
			io[i++] = (u8)tlen;
			io[i++] = (u8)((CH9341_CMD_I2C_NEW_STM_OUT << 3) |
				       (tlen >> 8));
			memcpy(io + i, txbuf + windex, tlen);
			i += tlen;
			ackbits += wlen_single;
		}
	}

	if (rlen_single) {
		if (firstread) {
			firstread = false;
			io[i++] = 0x00;
			io[i++] = CH9341_CMD_I2C_NEW_STM_START
				  << 3;
			io[i++] = 0x00;
			io[i++] = (u8)((CH9341_CMD_I2C_NEW_STM_ADDR << 3) |
				       0x00);
			io[i++] = *(u8 *)txbuf | 0x01;
			ackbits += 1;
		}

		io[i++] = (u8)rlen_single;
		if (tstop) {
			io[i++] = (u8)((CH9341_CMD_I2C_NEW_STM_IN_NACK
					<< 3) |
				       (rlen_single >> 8));
		} else
			io[i++] =
				(u8)((CH9341_CMD_I2C_NEW_STM_IN_ACK << 3) |
				     (rlen_single >> 8));
	}

	if (tstop) {
		io[i++] = 0x00;
		io[i++] = CH9341_CMD_I2C_NEW_STM_STOP << 3;
	}

	ilen = i;

	io[2] = (u8)(ilen - 4);
	io[3] = (u8)((ilen - 4) >> 8);

	if (rlen_single) {
		olen = rlen_single + CH9341_CMD_HEADER + 2;
		retval = ch34x_usb_transfer(ch34x_dev, CH_I2C, ilen, olen);
		if (retval != olen) {
			retval = -EPROTO;
			goto exit;
		}

		t_ackbits = ch34x_dev->bulkin_buf[CH9341_CMD_HEADER] |
			    (ch34x_dev->bulkin_buf[CH9341_CMD_HEADER + 1]
			     << 8);
		if (t_ackbits != ackbits) {
			retval = -EPROTO;
			goto exit;
		}

		olen -= CH9341_CMD_HEADER + 2;
		memcpy(rxbuf + rindex,
		       ch34x_dev->bulkin_buf + CH9341_CMD_HEADER + 2,
		       olen);

		windex += wlen_single;
		rindex += rlen_single;
		if (windex >= txlen && rindex >= rxlen) {
			goto exit;
		} else {
			goto retry;
		}
	} else {
		olen = CH9341_CMD_HEADER + 2;
		retval = ch34x_usb_transfer(ch34x_dev, CH_I2C, ilen, olen);
		if (retval != olen) {
			retval = -EPROTO;
			goto exit;
		}

		t_ackbits = ch34x_dev->bulkin_buf[CH9341_CMD_HEADER] |
			    (ch34x_dev->bulkin_buf[CH9341_CMD_HEADER + 1]
			     << 8);
		if (t_ackbits != ackbits) {
			retval = -EPROTO;
			goto exit;
		}
		windex += wlen_single;
		if (windex >= txlen && rindex >= rxlen) {
			goto exit;
		} else {
			goto retry;
		}
	}
exit:
	return retval;
}

static int ch34x_i2c_xfer(struct i2c_adapter *adapter,
			  struct i2c_msg *msgs, int num)
{
	struct ch34x_device *ch34x_dev =
		(struct ch34x_device *)adapter->algo_data;
	int retval;
	u8 *txbuf;

	txbuf = kmalloc(MAX_BUFFER_LENGTH * 2, GFP_KERNEL);
	if (!txbuf)
		return -ENOMEM;

	mutex_lock(&ch34x_dev->io_mutex);

	if (ch34x_dev->chiptype == CHIP_CH341) {
		retval = ch34x_i2c_check_dev(ch34x_dev, msgs[0].addr);
		if (retval < 0)
			goto exit;
	}

	if (num == 1) {
		/* Size larger than endpoint max transfer size */
		if ((msgs[0].len + 5) > MAX_BUFFER_LENGTH) {
			retval = -EINVAL;
			goto exit;
		}

		if (msgs[0].flags & I2C_M_RD) {
			txbuf[0] = (msgs[0].addr << 1) | 0x01;
			if (ch34x_dev->chiptype == CHIP_CH341)
				retval = ch341_i2c_stream(ch34x_dev, 0x01,
							  txbuf,
							  msgs[0].len,
							  msgs[0].buf);
			else if (ch34x_dev->chiptype == CHIP_CH9341C)
				retval = ch9341_i2c_stream(ch34x_dev, 0x01,
							   txbuf,
							   msgs[0].len,
							   msgs[0].buf);
			else
				retval = ch347_i2c_stream(ch34x_dev, 0x01,
							  txbuf,
							  msgs[0].len,
							  msgs[0].buf);
			if (retval < 0)
				goto exit;
		} else {
			txbuf[0] = msgs[0].addr << 1;
			memcpy(&txbuf[1], msgs[0].buf, msgs[0].len);
			if (ch34x_dev->chiptype == CHIP_CH341)
				retval = ch341_i2c_stream(ch34x_dev,
							  msgs[0].len + 1,
							  txbuf, 0, NULL);
			else if (ch34x_dev->chiptype == CHIP_CH9341C)
				retval = ch9341_i2c_stream(ch34x_dev,
							   msgs[0].len + 1,
							   txbuf, 0, NULL);
			else
				retval = ch347_i2c_stream(ch34x_dev,
							  msgs[0].len + 1,
							  txbuf, 0, NULL);
			if (retval < 0)
				goto exit;
		}
	} else if (num == 2) {
		if (!(msgs[0].flags & I2C_M_RD) &&
		    (msgs[1].flags & I2C_M_RD)) {
			/* Size larger than endpoint max transfer size */
			if (((msgs[0].len + 3) > MAX_BUFFER_LENGTH) ||
			    ((msgs[1].len + 5) > MAX_BUFFER_LENGTH)) {
				retval = -EIO;
				goto exit;
			}
			txbuf[0] = msgs[0].addr << 1;
			memcpy(&txbuf[1], msgs[0].buf, msgs[0].len);
			if (ch34x_dev->chiptype == CHIP_CH341)
				retval = ch341_i2c_stream(
					ch34x_dev, msgs[0].len + 1, txbuf,
					msgs[1].len, msgs[1].buf);
			else if (ch34x_dev->chiptype == CHIP_CH9341C)
				retval = ch9341_i2c_stream(
					ch34x_dev, msgs[0].len + 1, txbuf,
					msgs[1].len, msgs[1].buf);
			else
				retval = ch347_i2c_stream(
					ch34x_dev, msgs[0].len + 1, txbuf,
					msgs[1].len, msgs[1].buf);
			if (retval < 0)
				goto exit;
		} else {
			retval = -EIO;
			goto exit;
		}
	} else {
		dev_err(&adapter->dev,
			"This case(num > 2) has not been support now\n");
		retval = -EIO;
		goto exit;
	}

exit:
	mutex_unlock(&ch34x_dev->io_mutex);
	kfree(txbuf);
	return retval < 0 ? retval : num;
}

static u32 ch34x_i2c_func(struct i2c_adapter *adap)
{
	return I2C_FUNC_I2C | I2C_FUNC_SMBUS_EMUL;
}

static const struct i2c_algorithm ch34x_i2c_algorithm = {
	.master_xfer = ch34x_i2c_xfer,
	.functionality = ch34x_i2c_func,
};

static int ch34x_mphsi_i2c_init(struct ch34x_device *ch34x_dev, u8 speed)
{
	int retval;
	u32 i2c_clock;
	int i = 0;

	if ((ch34x_dev->chiptype == CHIP_CH347T &&
	     ch34x_dev->firmver < 0x0341) ||
	    ch34x_dev->chiptype == CHIP_CH341 ||
	    ch34x_dev->chiptype == CHIP_CH9341C) {
		if (speed > 3)
			return -EINVAL;
	}

	switch (speed) {
	case I2C_SPEED_20K:
		i2c_clock = 20 * 1000;
		break;
	case I2C_SPEED_50K:
		i2c_clock = 50 * 1000;
		break;
	case I2C_SPEED_100K:
		i2c_clock = 100 * 1000;
		break;
	case I2C_SPEED_200K:
		i2c_clock = 200 * 1000;
		break;
	case I2C_SPEED_400K:
		i2c_clock = 400 * 1000;
		break;
	case I2C_SPEED_750K:
		i2c_clock = 750 * 1000;
		break;
	case I2C_SPEED_1M:
		i2c_clock = 1000 * 1000;
		break;
	}

	mutex_lock(&ch34x_dev->io_mutex);

	if (ch34x_dev->chiptype == CHIP_CH9341C) {
		ch34x_dev->bulkout_buf[i++] = CH9341_CMD_I2C_INIT;
		ch34x_dev->bulkout_buf[i++] = (u8)~CH9341_CMD_I2C_INIT;
		ch34x_dev->bulkout_buf[i++] = 10;
		ch34x_dev->bulkout_buf[i++] = 0;
		ch34x_dev->bulkout_buf[i++] = 0;
		ch34x_dev->bulkout_buf[i++] = i2c_clock;
		ch34x_dev->bulkout_buf[i++] = i2c_clock >> 8;
		ch34x_dev->bulkout_buf[i++] = i2c_clock >> 16;
		ch34x_dev->bulkout_buf[i++] = i2c_clock >> 24;
		ch34x_dev->bulkout_buf[i++] = BIT(5);
		i += 4;
		retval = ch34x_usb_transfer(ch34x_dev, CH_I2C, i, 5);
		if (retval != 5)
			retval = -EPROTO;
		else if (ch34x_dev->bulkin_buf[0] == CH9341_CMD_I2C_INIT &&
			 ch34x_dev->bulkin_buf[4] == 0x00)
			retval = 0;
		else
			retval = -EIO;
	} else {
		/* Set ch34x I2C speed */
		ch34x_dev->bulkout_buf[0] = CH341_CMD_I2C_STREAM;
		ch34x_dev->bulkout_buf[1] = CH341_CMD_I2C_STM_SET | speed;
		ch34x_dev->bulkout_buf[2] = CH341_CMD_I2C_STM_END;
		retval = ch34x_usb_transfer(ch34x_dev, CH_ALL, 3, 0);
		if (retval < 0)
			retval = -EIO;
		else
			retval = 0;
	}

	mutex_unlock(&ch34x_dev->io_mutex);
	return retval;
}

static int ch34x_mphsi_i2c_setstretch(struct ch34x_device *ch34x_dev,
				      bool enable)
{
	int retval;

	if ((ch34x_dev->firmver < 0x0341) &&
	    (ch34x_dev->chiptype != CHIP_CH347F))
		return 0;

	mutex_lock(&ch34x_dev->io_mutex);

	/* Set ch34x I2C speed */
	ch34x_dev->bulkout_buf[0] = CH341_CMD_I2C_STREAM;
	if (enable)
		ch34x_dev->bulkout_buf[1] = CH347_CMD_I2C_STRETCH_Y;
	else
		ch34x_dev->bulkout_buf[1] = CH347_CMD_I2C_STRETCH_N;
	ch34x_dev->bulkout_buf[2] = CH341_CMD_I2C_STM_END;
	retval = ch34x_usb_transfer(ch34x_dev, CH_ALL, 3, 0);
	if (retval < 0)
		retval = -EIO;
	else
		retval = 0;

	mutex_unlock(&ch34x_dev->io_mutex);
	return retval;
}

static int ch34x_i2c_platform_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct ch34x_device *ch34x_dev = dev_get_drvdata(dev->parent);
	int retval;
#ifdef I2C_AUTOPROBE
	struct i2c_board_info ch34x_i2c_slaves[3] = { 0 };
	struct i2c_client *client;
	int gpio_index;
	int irq;
#endif

	if (!ch34x_dev)
		return -ENODEV;

	if (ch34x_dev->chiptype == CHIP_CH347F &&
	    !ch347_func_switch(ch34x_dev, 3)) {
		dev_err(dev, "CH347F switch I2C failed\n");
		return -EPROTO;
	}

	retval = ch34x_mphsi_i2c_init(ch34x_dev, I2C_SPEED_100K);
	if (retval < 0) {
		dev_err(dev, "Init I2C speed failed\n");
		return retval;
	}

	if ((ch34x_dev->chiptype == CHIP_CH347T &&
	     ch34x_dev->firmver >= 0x0341) ||
	    ch34x_dev->chiptype == CHIP_CH347F) {
		retval = ch34x_mphsi_i2c_setstretch(ch34x_dev, false);
		if (retval < 0) {
			dev_err(dev, "Set I2C stretch function failed\n");
			return retval;
		}
	}

	/* Setup I2C adapter description */
	ch34x_dev->adapter.owner = THIS_MODULE;
	ch34x_dev->adapter.class = 0;
	ch34x_dev->adapter.algo = &ch34x_i2c_algorithm;
	ch34x_dev->adapter.algo_data = ch34x_dev;
	ch34x_dev->adapter.dev.parent = dev;
	snprintf(ch34x_dev->adapter.name, sizeof(ch34x_dev->adapter.name),
		 "ch34x-mphsi-i2c at bus %03d device %03d",
		 ch34x_dev->usb_dev->bus->busnum,
		 ch34x_dev->usb_dev->devnum);

	/* Attach to I2C layer */
	retval = i2c_add_adapter(&ch34x_dev->adapter);
	if (retval < 0) {
		dev_err(dev, "Register I2C controller failed\n");
		return retval;
	}

	DEV_INFO(CH34X_USBDEV, "I2C controller connected to I2C bus %d",
		 ch34x_dev->adapter.nr);

	/* Create I2C slaves */
#ifdef I2C_AUTOPROBE
	/*
	 * The modalias parameter should match with the driver name of I2C device driver, such as:
	 * 
	 * static const struct i2c_device_id at24_ids[] = {
	 *     { "at24", 0 },
	 * };
	 * 
	 */
	strcpy(ch34x_i2c_slaves[0].type, "at24");
	/* I2C device address, generally specified by the device side, can be obtained using i2c-tools */
	ch34x_i2c_slaves[0].addr = 0x50;

	/**
	 * If the I2C device driver uses interrupt I/O, there are two cases:
	 * Case 1: Using extended GPIO of chip as the interrupt I/O
	 *      The gpio_index variable indicates the hardware GPIO pin index of chip
	 *      (CH347F: 0-7, corresponding to GPIO0~7; CH347T: 0-2, corresponding to GPIO4/6/7;
	 *       CH9341C: 0/1/2/7/8/9, corresponding to GPIO0/1/2/7/8/9)
	 * Case 2: Using the SoC's GPIO as the interrupt I/O
	 *      The gpio_index variable indicates the corresponding GPIO number.
	 *      Generally, you can view the gpiochip/base+index value in the system's /sys/class/gpio directory
	 * 
	 * Example 1: Using GPIO2 of CH347F as the interrupt I/O
	 * gpio_index = 2;
	 * ch34x_i2c_slaves[0].irq = gpio_to_irq(ch34x_dev->gpio.base + gpio_index);
	 * 
	 * Example 2: Using the SoC's GPIO as the interrupt I/O
	 * gpio_index = 505;
	 * ch34x_i2c_slaves[0].irq = gpio_to_irq(gpio_index);
	 * 
	 * Note: If the I2C device driver does not require interrupt I/O, ignore the above instructions!
	 */
	gpio_index = 2;
	if (gpio_index < ch34x_dev->gpio_num) {
		irq = gpio_to_irq(ch34x_dev->gpio.base + gpio_index);
		if (irq > 0)
			ch34x_i2c_slaves[0].irq = irq;
	}

	/* Create and register a new I2C device */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 2, 0)
	client = i2c_new_client_device(&ch34x_dev->adapter,
				       &ch34x_i2c_slaves[0]);
#else
	client = i2c_new_device(&ch34x_dev->adapter, &ch34x_i2c_slaves[0]);
#endif
	if (IS_ERR_OR_NULL(client)) {
		dev_err(dev, "Add new I2C client failed\n");
		retval = client ? PTR_ERR(client) : -ENODEV;
		goto remove_adapter;
	}

	/**
	* If using a 1-master-to-multiple-slave configuration, 
	* you can continue adding the above code to create and register more I2C devices.
	*/
#endif

	platform_set_drvdata(pdev, ch34x_dev);
	retval = component_add(dev, &ch34x_function_ops);
	if (retval) {
		platform_set_drvdata(pdev, NULL);
		goto remove_adapter;
	}

	return 0;

remove_adapter:
	i2c_del_adapter(&ch34x_dev->adapter);
	return retval;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 12, 0)
static void ch34x_i2c_platform_remove(struct platform_device *pdev)
#else
static int ch34x_i2c_platform_remove(struct platform_device *pdev)
#endif
{
	struct ch34x_device *ch34x_dev = platform_get_drvdata(pdev);

	component_del(&pdev->dev, &ch34x_function_ops);
	i2c_del_adapter(&ch34x_dev->adapter);
	platform_set_drvdata(pdev, NULL);
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 12, 0)
	return 0;
#endif
}

struct platform_driver ch34x_i2c_driver = {
	.probe = ch34x_i2c_platform_probe,
	.remove = ch34x_i2c_platform_remove,
	.driver = {
		.name = CH34X_I2C_CELL,
		.suppress_bind_attrs = true,
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 5, 0)
		.probe_type = PROBE_FORCE_SYNCHRONOUS,
#endif
	},
};
