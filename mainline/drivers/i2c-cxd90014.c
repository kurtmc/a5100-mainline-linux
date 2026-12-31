// SPDX-License-Identifier: GPL-2.0
/*
 * I2C controller of the Sony CXD90014. The order of the register accesses is the one of Sony's own driver. It moves at most 16 bytes at a time, and this driver sleeps as long as that takes and
 * asks then whether it is done. The touch panel is read all the time: asking every 100 us woke a processor up 900 times a second.
 */
#include <linux/bits.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/recorder.h>

#define I2C_STATUS	0x00
#define STATUS_ERROR		BIT(5)	/* no answer, or another master won. Write it back to clear it */
#define I2C_COMMAND	0x04
#define COMMAND_START		BIT(0)
#define COMMAND_STOP		BIT(1)
#define COMMAND_SEND		BIT(2)
#define COMMAND_RECEIVE		BIT(3)
#define COMMAND_GO		BIT(7)
#define I2C_COUNT	0x08	/* bytes - 1. Bits 7:4: bytes that were moved - 1 */
#define I2C_FIFO	0x0c
#define I2C_CLOCK_HIGH	0x10
#define I2C_CLOCK_LOW	0x14
#define I2C_ENABLE	0x1c
#define I2C_FINISH	0x20
#define I2C_PREPARE	0x24
#define I2C_FLAG	0x28	/* 1 at the end of a piece. Write 1 to clear it */
#define I2C_FLAG_ENABLE	0x2c
#define I2C_OWN		0x34
#define I2C_LINES	0x38	/* the state of the two lines, 3 when nobody uses the bus */
#define I2C_BUSY	BIT(15)	/* in every register: a write is not finished */

#define FIFO_SIZE	16
#define CLOCK_100KHZ	0x35	/* Sony's value for slow devices */
#define BYTE_US		88	/* a little less than the 9 clocks that a byte takes */

struct cxd90014_i2c {
	struct i2c_adapter adapter;
	void __iomem *base;
};

static int cxd90014_i2c_ready(struct cxd90014_i2c *i2c, u32 reg)
{
	u16 val;

	/* To sleep for so short a time costs more than to wait. */
	if (!readw_poll_timeout_atomic(i2c->base + reg, val, !(val & I2C_BUSY), 1, 20))
		return 0;
	return readw_poll_timeout(i2c->base + reg, val, !(val & I2C_BUSY), 50, 5000);
}

static int cxd90014_i2c_write(struct cxd90014_i2c *i2c, u32 reg, u16 val)
{
	int ret = cxd90014_i2c_ready(i2c, reg);

	if (!ret)
		writew(val, i2c->base + reg);
	return ret;
}

static int cxd90014_i2c_piece(struct cxd90014_i2c *i2c, u16 command, u8 *buf, int len)
{
	void __iomem *base = i2c->base;
	u16 val;
	int i, ret;

	writew(1, base + I2C_PREPARE);
	if (command & COMMAND_SEND)
		for (i = 0; i < len; i++)
			writew(buf[i], base + I2C_FIFO);
	ret = cxd90014_i2c_write(i2c, I2C_COUNT, len - 1);
	if (!ret && readw(base + I2C_FLAG))
		ret = cxd90014_i2c_write(i2c, I2C_FLAG, 1);
	if (!ret)
		ret = cxd90014_i2c_write(i2c, I2C_COMMAND, COMMAND_GO | command);
	if (!ret) {
		fsleep(len * BYTE_US);
		ret = readw_poll_timeout(base + I2C_FLAG, val, val & 1, 100, 30000);
	}
	if (!ret)
		ret = cxd90014_i2c_ready(i2c, I2C_FLAG);
	if (ret)
		return ret;
	writew(readw(base + I2C_FLAG) | 1, base + I2C_FLAG);
	if (readw(base + I2C_STATUS) & STATUS_ERROR) {
		writew(STATUS_ERROR, base + I2C_STATUS);
		return -ENXIO;
	}
	if (((readw(base + I2C_COUNT) >> 4) & 15) != len - 1)
		return -EIO;
	if (command & COMMAND_RECEIVE)
		for (i = 0; i < len; i++)
			buf[i] = readw(base + I2C_FIFO);
	return 0;
}

static int cxd90014_i2c_message(struct cxd90014_i2c *i2c, struct i2c_msg *msg, bool last)
{
	u8 out[FIFO_SIZE] = { i2c_8bit_addr_from_msg(msg) };
	int at = 0, len, ret;

	if (msg->flags & I2C_M_RD) {
		ret = cxd90014_i2c_piece(i2c, COMMAND_START | COMMAND_SEND, out, 1);
		for (; !ret && at < msg->len; at += len) {
			len = min(msg->len - at, FIFO_SIZE);
			ret = cxd90014_i2c_piece(i2c, COMMAND_RECEIVE | (at + len == msg->len && last ? COMMAND_STOP : 0), msg->buf + at, len);
		}
		return ret;
	}
	memcpy(out + 1, msg->buf, msg->len);
	return cxd90014_i2c_piece(i2c, COMMAND_START | COMMAND_SEND | (last ? COMMAND_STOP : 0), out, msg->len + 1);
}

static int cxd90014_i2c_xfer(struct i2c_adapter *adapter, struct i2c_msg *msgs, int num)
{
	struct cxd90014_i2c *i2c = i2c_get_adapdata(adapter);
	void __iomem *base = i2c->base;
	int i, ret;

	recorder_note(RECORDER_I2C, msgs->addr, num);
	ret = cxd90014_i2c_write(i2c, I2C_ENABLE, 1);
	if (!ret)
		ret = cxd90014_i2c_ready(i2c, I2C_ENABLE);
	if (ret)
		goto out;
	writew(1, base + I2C_FLAG_ENABLE);
	ret = cxd90014_i2c_write(i2c, I2C_CLOCK_HIGH, CLOCK_100KHZ);
	if (!ret)
		ret = cxd90014_i2c_write(i2c, I2C_CLOCK_LOW, CLOCK_100KHZ);
	if (!ret && readw(base + I2C_LINES) != 3)
		ret = -EBUSY;
	if (!ret) {
		writew(1, base + I2C_OWN);
		for (i = 0; !ret && i < num; i++)
			ret = cxd90014_i2c_message(i2c, &msgs[i], i == num - 1);
	}
	writew(0, base + I2C_OWN);
	writew(1, base + I2C_FINISH);
	writew(0, base + I2C_FLAG_ENABLE);
	cxd90014_i2c_write(i2c, I2C_ENABLE, 0);
out:
	recorder_note(RECORDER_I2C | RECORDER_END, ret, 0);
	return ret ?: num;
}

static u32 cxd90014_i2c_functionality(struct i2c_adapter *adapter)
{
	return I2C_FUNC_I2C | (I2C_FUNC_SMBUS_EMUL & ~I2C_FUNC_SMBUS_QUICK);
}

static const struct i2c_algorithm cxd90014_i2c_algorithm = {
	.xfer = cxd90014_i2c_xfer,
	.functionality = cxd90014_i2c_functionality,
};

static const struct i2c_adapter_quirks cxd90014_i2c_quirks = {
	.flags = I2C_AQ_NO_ZERO_LEN,
	.max_write_len = FIFO_SIZE - 1,
};

static int cxd90014_i2c_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct clk_bulk_data *clks;
	struct cxd90014_i2c *i2c;
	int ret;

	i2c = devm_kzalloc(dev, sizeof(*i2c), GFP_KERNEL);
	if (!i2c)
		return -ENOMEM;
	i2c->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(i2c->base))
		return PTR_ERR(i2c->base);
	ret = devm_clk_bulk_get_all_enabled(dev, &clks);
	if (ret < 0)
		return dev_err_probe(dev, ret, "no clocks\n");
	i2c->adapter.owner = THIS_MODULE;
	i2c->adapter.algo = &cxd90014_i2c_algorithm;
	i2c->adapter.quirks = &cxd90014_i2c_quirks;
	i2c->adapter.dev.parent = dev;
	i2c->adapter.dev.of_node = dev->of_node;
	strscpy(i2c->adapter.name, "cxd90014");
	i2c_set_adapdata(&i2c->adapter, i2c);
	return devm_i2c_add_adapter(dev, &i2c->adapter);
}

static const struct of_device_id cxd90014_i2c_of_match[] = {
	{ .compatible = "sony,cxd90014-i2c" },
	{ }
};
MODULE_DEVICE_TABLE(of, cxd90014_i2c_of_match);

static struct platform_driver cxd90014_i2c_driver = {
	.probe = cxd90014_i2c_probe,
	.driver = {
		.name = "i2c-cxd90014",
		.of_match_table = cxd90014_i2c_of_match,
	},
};
module_platform_driver(cxd90014_i2c_driver);

MODULE_DESCRIPTION("Sony CXD90014 I2C controller");
MODULE_LICENSE("GPL");
