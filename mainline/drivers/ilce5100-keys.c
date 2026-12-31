// SPDX-License-Identifier: GPL-2.0-only
/*
 * The shutter and movie buttons of the Sony ILCE-5100, for whom a photographer does not wait.
 *
 * gpio-keys-polled looks at them every 10 ms from a workqueue. While other programs use all processors, that comes late. This does the same from the interrupt of a timer: it looks every 4 ms, and after a change every ms until it is
 * certain. No interrupt of the pins themselves is used: which registers it needs was never seen in Sony's software, and it would win 2 ms.
 *
 * The device tree node is that of gpio-keys-polled with another "compatible". With the old name the old driver takes it again.
 */
#include <linux/gpio/consumer.h>
#include <linux/hrtimer.h>
#include <linux/input.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/property.h>

#define KEYS		4
#define LOOK_US		4000
#define SURE_US		1000
#define DOWN_LOOKS	2	/* so many in a row say that it is pressed */
#define UP_LOOKS	10	/* a contact that opens can close again for some ms */

struct ilce5100_keys {
	struct input_dev *input;
	struct hrtimer timer;
	unsigned int count;
	struct {
		struct gpio_desc *pin;
		unsigned int code, looks;
		bool down;
		ktime_t since;
	} key[KEYS];
};

static enum hrtimer_restart ilce5100_keys_look(struct hrtimer *timer)
{
	struct ilce5100_keys *k = container_of(timer, struct ilce5100_keys, timer);
	ktime_t now = ktime_get();
	bool unsure = false;

	for (unsigned int i = 0; i < k->count; i++) {
		if ((gpiod_get_value(k->key[i].pin) > 0) == k->key[i].down) {
			k->key[i].looks = 0;
			continue;
		}
		if (!k->key[i].looks++)
			k->key[i].since = now;
		if (k->key[i].looks < (k->key[i].down ? UP_LOOKS : DOWN_LOOKS)) {
			unsure = true;
			continue;
		}
		k->key[i].looks = 0;
		k->key[i].down = !k->key[i].down;
		input_set_timestamp(k->input, k->key[i].since);
		input_report_key(k->input, k->key[i].code, k->key[i].down);
		input_sync(k->input);
	}
	hrtimer_forward_now(timer, us_to_ktime(unsure ? SURE_US : LOOK_US));
	return HRTIMER_RESTART;
}

static int ilce5100_keys_open(struct input_dev *input)
{
	struct ilce5100_keys *k = input_get_drvdata(input);

	for (unsigned int i = 0; i < k->count; i++) {	/* the input core has let go of all of them */
		k->key[i].down = false;
		k->key[i].looks = 0;
	}
	hrtimer_start(&k->timer, us_to_ktime(SURE_US), HRTIMER_MODE_REL_HARD);
	return 0;
}

static void ilce5100_keys_close(struct input_dev *input)
{
	struct ilce5100_keys *k = input_get_drvdata(input);

	hrtimer_cancel(&k->timer);
}

static int ilce5100_keys_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct ilce5100_keys *k = devm_kzalloc(dev, sizeof(*k), GFP_KERNEL);

	if (!k)
		return -ENOMEM;
	k->input = devm_input_allocate_device(dev);
	if (!k->input)
		return -ENOMEM;
	device_for_each_child_node_scoped(dev, child) {
		unsigned int n = k->count;

		if (n == KEYS)
			return dev_err_probe(dev, -EINVAL, "more than %d buttons\n", KEYS);
		k->key[n].pin = devm_fwnode_gpiod_get(dev, child, NULL, GPIOD_IN, NULL);
		if (IS_ERR(k->key[n].pin))
			return dev_err_probe(dev, PTR_ERR(k->key[n].pin), "no pin\n");
		if (gpiod_cansleep(k->key[n].pin) || fwnode_property_read_u32(child, "linux,code", &k->key[n].code))
			return dev_err_probe(dev, -EINVAL, "a button that does not fit\n");
		input_set_capability(k->input, EV_KEY, k->key[n].code);
		k->count++;
	}
	k->input->name = pdev->name;	/* "keys-gpio", as before: Android and the camera program look for it */
	k->input->phys = "gpio-keys-polled/input0";
	k->input->id.bustype = BUS_HOST;
	k->input->id.vendor = k->input->id.product = 1;
	k->input->id.version = 0x0100;
	k->input->open = ilce5100_keys_open;
	k->input->close = ilce5100_keys_close;
	input_set_drvdata(k->input, k);
	hrtimer_setup(&k->timer, ilce5100_keys_look, CLOCK_MONOTONIC, HRTIMER_MODE_REL_HARD);
	return input_register_device(k->input);
}

static const struct of_device_id ilce5100_keys_of_match[] = {
	{ .compatible = "sony,ilce-5100-keys" },
	{ }
};
MODULE_DEVICE_TABLE(of, ilce5100_keys_of_match);

static struct platform_driver ilce5100_keys_driver = {
	.probe = ilce5100_keys_probe,
	.driver = { .name = "ilce5100-keys", .of_match_table = ilce5100_keys_of_match },
};
module_platform_driver(ilce5100_keys_driver);

MODULE_DESCRIPTION("Sony ILCE-5100 shutter and movie buttons");
MODULE_LICENSE("GPL");
