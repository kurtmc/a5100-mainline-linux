// SPDX-License-Identifier: GPL-2.0
/*
 * Touch panel of the Sony ILCE-5100. Start and finger data are the ones Sony's camera program uses. The registers look like those of a Synaptics RMI4 chip, but Sony reads them at
 * fixed places, so this driver does it, too, and asks for new data all the time instead of using the interrupt.
 */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/input/touchscreen.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>

#define TOUCH_DATA	0x12	/* 0: interrupt, 1: state of the chip, 3 and 4: two bits for each finger, from 5: the fingers */
#define TOUCH_CONTROL	0x37
#define CONTROL_CONFIGURED	BIT(7)
#define TOUCH_REPORTING	0x6c	/* Sony sets bit 0. What it means is not known. */

#define HEAD		5
#define FINGERS		5
#define FINGER_SIZE	5
#define POLL_MS		20
#define STATE_MASK	3
#define STATE_PRESSED	1

static bool whole;
module_param(whole, bool, 0644);
MODULE_PARM_DESC(whole, "read all fingers every time, also when nobody touches the panel");

struct ilce5100_touch {
	struct i2c_client *client;
	struct input_dev *input;
	struct touchscreen_properties prop;
	int errors;
	bool touched;	/* the last look saw a finger, or one that goes away */
};

static void ilce5100_touch_poll(struct input_dev *input)
{
	struct ilce5100_touch *touch = input_get_drvdata(input);
	u8 data[HEAD + FINGERS * FINGER_SIZE];
	int i, ret;

	/* Most of the time nobody touches the panel, and the first bytes say so. All of it takes 3 ms on the bus. */
	ret = touch->touched || whole ? HEAD : i2c_smbus_read_i2c_block_data(touch->client, TOUCH_DATA, HEAD, data);
	if (ret == HEAD && !touch->touched && !whole && !data[3] && !data[4]) {
		touch->errors = 0;
		return;
	}
	if (ret == HEAD)
		ret = i2c_smbus_read_i2c_block_data(touch->client, TOUCH_DATA, sizeof(data), data);
	if (ret != sizeof(data)) {
		if (!touch->errors++)
			dev_warn(&touch->client->dev, "cannot read: %d\n", ret);
		return;
	}
	touch->errors = 0;
	touch->touched = data[3] || data[4];
	for (i = 0; i < FINGERS; i++) {
		const u8 *finger = data + HEAD + i * FINGER_SIZE;

		input_mt_slot(input, i);
		if (!input_mt_report_slot_state(input, MT_TOOL_FINGER, ((data[3 + i / 4] >> (i % 4 * 2)) & STATE_MASK) == STATE_PRESSED))
			continue;
		touchscreen_report_pos(input, &touch->prop, finger[0] << 4 | (finger[2] & 15), finger[1] << 4 | finger[2] >> 4, true);
	}
	input_mt_sync_frame(input);
	input_sync(input);
}

static int ilce5100_touch_set(struct i2c_client *client, u8 reg, u8 bits)
{
	int val = i2c_smbus_read_byte_data(client, reg);

	return val < 0 ? val : i2c_smbus_write_byte_data(client, reg, val | bits);
}

static int ilce5100_touch_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct ilce5100_touch *touch;
	struct gpio_desc *reset;
	int ret;

	touch = devm_kzalloc(dev, sizeof(*touch), GFP_KERNEL);
	if (!touch)
		return -ENOMEM;
	touch->client = client;
	reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(reset))
		return dev_err_probe(dev, PTR_ERR(reset), "no reset line\n");
	msleep(150);
	ret = ilce5100_touch_set(client, TOUCH_REPORTING, BIT(0));
	if (ret)
		return dev_err_probe(dev, ret, "no answer\n");
	msleep(100);
	ret = ilce5100_touch_set(client, TOUCH_CONTROL, CONTROL_CONFIGURED);
	if (ret)
		return ret;
	msleep(20);

	touch->input = devm_input_allocate_device(dev);
	if (!touch->input)
		return -ENOMEM;
	touch->input->name = "Sony ILCE-5100 touch panel";
	touch->input->id.bustype = BUS_I2C;
	input_set_drvdata(touch->input, touch);
	input_set_abs_params(touch->input, ABS_MT_POSITION_X, 0, 1023, 0, 0);
	input_set_abs_params(touch->input, ABS_MT_POSITION_Y, 0, 1023, 0, 0);
	touchscreen_parse_properties(touch->input, true, &touch->prop);
	ret = input_mt_init_slots(touch->input, FINGERS, INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (!ret)
		ret = input_setup_polling(touch->input, ilce5100_touch_poll);
	if (ret)
		return ret;
	input_set_poll_interval(touch->input, POLL_MS);
	return input_register_device(touch->input);
}

static const struct of_device_id ilce5100_touch_of_match[] = {
	{ .compatible = "sony,ilce-5100-touch" },
	{ }
};
MODULE_DEVICE_TABLE(of, ilce5100_touch_of_match);

static struct i2c_driver ilce5100_touch_driver = {
	.probe = ilce5100_touch_probe,
	.driver = {
		.name = "ilce5100-touch",
		.of_match_table = ilce5100_touch_of_match,
	},
};
module_i2c_driver(ilce5100_touch_driver);

MODULE_DESCRIPTION("Sony ILCE-5100 touch panel");
MODULE_LICENSE("GPL");
