// SPDX-License-Identifier: GPL-2.0-only
/*
 * Front and power controller of the Sony ILCE-5100, and its control wheel.
 *
 * The controller reports four buttons and the battery over serial port 3. The wheel is a counter in the processor. What is sent, and why nothing else may be sent, is in front.h (the same file as mainline/initramfs/front.h).
 *
 * Buttons: playback, Menu, power lever, and a switch that says that the flash is up: KEY_PROG1 stays pressed as long. The centre button is on an analog input, see the device tree. Sony's tables and a test by hand agree.
 *
 * Three files in sysfs are for the camera program (mainline/initramfs/serve.c):
 *   hold		1: send nothing, because a photo with the mechanical shutter needs the port (shutter.h). 0: go on. It goes on by itself after 40 s.
 *   lens_supply	reads 1, 0, or -1 for not known. 0: no power for the lens, to restart it when it is stuck. 1: power. It comes back by itself after 2 s.
 *   flash	0: the messages of a camera whose flash is down, whatever it is. This is how it starts, and how it goes on after "hold". 1: those that Sony sends while the flash is up, but only while it is up and the lens has power. 2: like 1, and the controller may charge it.
 *		1 and 2 become 0 by themselves when nobody has read this file for 0.5 s: then the camera program is gone, and live view with it.
 *		2 becomes 1 by itself after 5 s (then not again for 1 s), when the flash is pushed down, when the controller reports an error, and when nobody polls this driver any more.
 *		Reads which message is sent now, and what the controller says: "sends 2 up 1 charger 1 ready 1 error 0 02 00000000 10 00000000". charger: 0 off, 1 full, 2 charges, 3 not known.
 *
 * 1 and 2 are not safe yet: on 30 Dec 2026 the whole camera froze a few hundredths of a second after the first message of kind 1, and nobody knows why. Live view did not run then. Sony's software was only seen to send them in live view and right after a photo, so the camera program only asks for them in live view (strobe.h).
 *
 * insmod front-cxd90014.ko first_up=1 is for one test of that. Sony's software leaves the controller in the state of a flash that is up, and usually our first message ends that. With this the first one is of kind 1 already, if the flash is up, and the controller's state does not change. "flash" is 1 then. Off by default.
 *
 * Device tree:
 *	front@f2405600 {
 *		compatible = "sony,ilce-5100-front";
 *		reg = <0xf2405600 0x200>, <0xf2404000 0x100>, <0xf2910500 0x100>, <0xf2912500 0x100>, <0xf2a30000 0x100>;
 *	};
 */
#include <linux/delay.h>
#include <linux/devm-helpers.h>
#include <linux/input.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/property.h>
#include <linux/recorder.h>

#define POLL_MS		20	/* like Sony's software */
#define GIVE_UP		50	/* bad cycles in a row */
#define LOOK_MS		500	/* who wants something for the flash has to read "flash" at least so often */
#define ALONE_MS	100	/* so long after the last cycle the flash may not charge any more */

static struct {
	u32 start;
	void __iomem *regs;
} blocks[5];

static void __iomem *front_at(u32 addr)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(blocks) - 1; i++)
		if (addr - blocks[i].start < (i ? 0x100 : 0x200))
			break;
	return blocks[i].regs + (addr - blocks[i].start);
}

static u32 rd(u32 addr) { return readl(front_at(addr)); }
static void wr(u32 addr, u32 value) { writel(value, front_at(addr)); }
static u16 rd16(u32 addr) { return readw(front_at(addr)); }
static void wr16(u32 addr, u16 value) { writew(value, front_at(addr)); }
static void front_wait(unsigned int us) { fsleep(us); }

#include "front.h"

static bool first_up;
module_param(first_up, bool, 0444);
MODULE_PARM_DESC(first_up, "a flash that is up stays up for the controller from the first message on. For a test, see above");

struct front {
	struct device *dev;
	struct mutex lock;		/* one cycle at a time */
	struct front_state state;
	unsigned long when;		/* of the last good reply */
	bool known, spoke;		/* spoke: the first message is out */
	unsigned int bad;
	bool held, lens_off;
	unsigned long held_until, lens_off_until;
	struct front_flash flash;
	unsigned long looked;		/* when "flash" was read or written last */
	unsigned int sends;		/* the message for the flash in the last cycle */
	bool charges;			/* the controller may still have the permission */
	struct delayed_work alone;
	unsigned short count;
	struct input_dev *wheel;
};

/* Is the state from a moment ago? Whether the flash is up may change at any time. */
static bool front_fresh(struct front *f)
{
	return f->known && time_before(jiffies, f->when + msecs_to_jiffies(ALONE_MS));
}

/* After a photo live view does not run yet, so nothing is said about the flash until somebody asks for it again. */
static void front_go_on(struct front *f)
{
	if (f->held)
		front_flash_want(&f->flash, FLASH_REST, 0);
	f->held = false;
}

/* One cycle. Stops sending for good after many bad replies: then this is not the controller, or not the state, that front.h was written for. */
static int front_update(struct front *f)
{
	struct front_state now;
	bool first;
	int ret;

	guard(mutex)(&f->lock);
	if (f->bad >= GIVE_UP)
		return -EIO;
	if (f->held && time_before(jiffies, f->held_until))
		return 0;	/* the buttons stay as they were */
	front_go_on(f);
	if (f->lens_off && time_after(jiffies, f->lens_off_until))
		f->lens_off = false;
	first = first_up && !f->spoke;
	f->spoke = true;
	if (first)
		f->looked = jiffies;
	if (f->flash.want != FLASH_REST && time_after(jiffies, f->looked + msecs_to_jiffies(LOOK_MS)))
		front_flash_want(&f->flash, FLASH_REST, 0);
	f->sends = first ? FLASH_KEEP : front_flash_next(&f->flash, &f->state, front_fresh(f), jiffies_to_msecs(jiffies));
	if (f->sends == FLASH_CHARGE) {
		f->charges = true;
		mod_delayed_work(system_wq, &f->alone, msecs_to_jiffies(ALONE_MS));
	}
	recorder_note(RECORDER_FRONT, f->sends, f->lens_off);
	ret = front_cycle(&now, !f->lens_off, f->sends);
	recorder_note(RECORDER_FRONT | RECORDER_END, ret, ret ? 0 : now.percent | now.flash << 8 | (now.lens & 0xff) << 16);
	if (first) {
		f->sends = !ret && now.flash ? FLASH_UP : FLASH_REST;
		front_flash_want(&f->flash, f->sends, 0);
	}
	if (f->sends != FLASH_CHARGE && ret != -1)
		f->charges = false;	/* the message went out */
	if (ret) {
		front_flash_want(&f->flash, min(f->flash.want, FLASH_UP), 0);
		if (++f->bad == GIVE_UP)
			dev_err(f->dev, "no usable replies (%d), giving up\n", ret);
		return -EIO;
	}
	f->bad = 0;
	f->state = now;
	f->when = jiffies;
	f->known = true;
	return 0;
}

/* Whoever wanted the flash charged is gone, and so is everybody else who polls. The controller keeps what the last message said, so it needs one more. */
static void front_alone(struct work_struct *work)
{
	struct front *f = container_of(work, struct front, alone.work);

	scoped_guard(mutex, &f->lock) {
		if (!f->charges)
			return;
		front_flash_want(&f->flash, min(f->flash.want, FLASH_UP), 0);
	}
	front_update(f);
	if (f->charges && f->bad < GIVE_UP)
		mod_delayed_work(system_wq, &f->alone, msecs_to_jiffies(ALONE_MS));
}

static void front_poll(struct input_dev *input)
{
	struct front *f = input_get_drvdata(input);
	unsigned short count = rd16(WHEEL_COUNT);
	int steps = wheel_steps(count, &f->count);

	if (steps) {
		/* Above 0 is clockwise. REL_WHEEL is the one that Android reads from a rotary encoder. Below 0 it goes on in a list, as clockwise should. */
		input_report_rel(f->wheel, REL_DIAL, steps);
		input_report_rel(f->wheel, REL_WHEEL, -steps);
		input_sync(f->wheel);
	}
	if (front_update(f))
		return;
	input_report_key(input, KEY_POWER, f->state.power);
	input_report_key(input, KEY_PLAY, f->state.play);
	input_report_key(input, KEY_MENU, f->state.menu);
	input_report_key(input, KEY_PROG1, f->state.flash);
	input_sync(input);
}

static int front_open(struct input_dev *input)
{
	struct front *f = input_get_drvdata(input);

	/* Turns from before this moment do not count. */
	f->count = rd16(WHEEL_COUNT);
	return 0;
}

static ssize_t hold_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct front *f = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", f->held);
}

static ssize_t hold_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	struct front *f = dev_get_drvdata(dev);
	bool on;
	int ret = kstrtobool(buf, &on);

	if (ret)
		return ret;
	guard(mutex)(&f->lock);	/* a cycle that runs comes to its end first */
	f->held_until = jiffies + 40 * HZ;
	if (!on)
		front_go_on(f);
	f->held = on;
	if (on && f->flash.want != FLASH_REST) {	/* the messages of a photo with the flash allow it, too */
		f->charges = true;
		mod_delayed_work(system_wq, &f->alone, 40 * HZ + msecs_to_jiffies(ALONE_MS));
	}
	return count;
}
static DEVICE_ATTR_RW(hold);

static ssize_t lens_supply_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct front *f = dev_get_drvdata(dev);

	/* Nobody may be reading the buttons. */
	if (!f->known || time_after(jiffies, f->when + msecs_to_jiffies(POLL_MS)))
		front_update(f);
	return sysfs_emit(buf, "%d\n", f->known ? f->state.lens : -1);
}

static ssize_t lens_supply_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	struct front *f = dev_get_drvdata(dev);
	bool on;
	int ret = kstrtobool(buf, &on);

	if (ret)
		return ret;
	guard(mutex)(&f->lock);
	f->lens_off_until = jiffies + 2 * HZ;
	f->lens_off = !on;
	return count;
}
static DEVICE_ATTR_RW(lens_supply);

static ssize_t flash_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct front *f = dev_get_drvdata(dev);

	scoped_guard(mutex, &f->lock)
		f->looked = jiffies;
	/* Nobody may be reading the buttons. */
	if (!f->known || time_after(jiffies, f->when + msecs_to_jiffies(POLL_MS)))
		front_update(f);
	guard(mutex)(&f->lock);
	return sysfs_emit(buf, "sends %u up %u charger %u ready %u error %u 02 %08x 10 %08x\n", f->sends, f->state.flash, f->state.charger, f->state.ready, f->state.wrong, f->state.blocks, f->state.photo);
}

static ssize_t flash_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	struct front *f = dev_get_drvdata(dev);
	unsigned int want;
	int ret = kstrtouint(buf, 10, &want);

	if (ret)
		return ret;
	if (want > FLASH_CHARGE)
		return -EINVAL;
	guard(mutex)(&f->lock);
	if (want == FLASH_CHARGE && (!front_fresh(f) || !f->state.flash || f->state.wrong))
		return -ENXIO;
	f->looked = jiffies;
	return front_flash_want(&f->flash, want, jiffies_to_msecs(jiffies)) ? -EBUSY : count;
}
static DEVICE_ATTR_RW(flash);

static struct attribute *front_attrs[] = { &dev_attr_hold.attr, &dev_attr_lens_supply.attr, &dev_attr_flash.attr, NULL };
ATTRIBUTE_GROUPS(front);

static int battery_get(struct power_supply *psy, enum power_supply_property what, union power_supply_propval *val)
{
	struct front *f = power_supply_get_drvdata(psy);

	/* Nobody may be reading the buttons. The first reply is an old one, so ask twice. */
	if (!f->known || time_after(jiffies, f->when + 5 * HZ)) {
		front_update(f);
		msleep(POLL_MS);
		if (front_update(f))
			return -ENODATA;
	}
	guard(mutex)(&f->lock);
	switch (what) {
	case POWER_SUPPLY_PROP_CAPACITY:
		if (f->state.percent > 100)
			return -ENODATA;
		val->intval = f->state.percent;
		return 0;
	case POWER_SUPPLY_PROP_PRESENT:
		val->intval = f->state.source == 1;
		return 0;
	case POWER_SUPPLY_PROP_SCOPE:
		val->intval = POWER_SUPPLY_SCOPE_SYSTEM;
		return 0;
	case POWER_SUPPLY_PROP_STATUS:
		/* Which bits tell that it charges is not known. */
		val->intval = POWER_SUPPLY_STATUS_UNKNOWN;
		return 0;
	default:
		return -EINVAL;
	}
}

static const enum power_supply_property battery_properties[] = {
	POWER_SUPPLY_PROP_CAPACITY, POWER_SUPPLY_PROP_PRESENT, POWER_SUPPLY_PROP_SCOPE, POWER_SUPPLY_PROP_STATUS,
};

static const struct power_supply_desc battery = {
	.name = "battery",
	.type = POWER_SUPPLY_TYPE_BATTERY,
	.properties = battery_properties,
	.num_properties = ARRAY_SIZE(battery_properties),
	.get_property = battery_get,
};

static int front_probe(struct platform_device *pdev)
{
	static const int keys[] = { KEY_POWER, KEY_PLAY, KEY_MENU, KEY_PROG1 };
	struct device *dev = &pdev->dev;
	struct power_supply_config config = {};
	struct power_supply *psy;
	struct input_dev *input;
	struct resource *res;
	struct front *f;
	int i, ret;

	f = devm_kzalloc(dev, sizeof(*f), GFP_KERNEL);
	if (!f)
		return -ENOMEM;
	f->dev = dev;
	platform_set_drvdata(pdev, f);
	ret = devm_mutex_init(dev, &f->lock);
	if (ret)
		return ret;
	ret = devm_delayed_work_autocancel(dev, &f->alone, front_alone);
	if (ret)
		return ret;
	/* Pins and clocks belong to other drivers too, so nothing is claimed. Their set and clear registers need no lock. */
	for (i = 0; i < ARRAY_SIZE(blocks); i++) {
		res = platform_get_resource(pdev, IORESOURCE_MEM, i);
		if (!res)
			return -EINVAL;
		blocks[i].start = res->start;
		blocks[i].regs = devm_ioremap(dev, res->start, resource_size(res));
		if (!blocks[i].regs)
			return -ENOMEM;
	}
	dev_info(dev, "wheel counter %s\n", wheel_start() ? "was running" : "started");

	f->wheel = devm_input_allocate_device(dev);
	input = devm_input_allocate_device(dev);
	if (!f->wheel || !input)
		return -ENOMEM;
	f->wheel->name = "ilce5100-wheel";
	f->wheel->id.bustype = BUS_HOST;
	input_set_capability(f->wheel, EV_REL, REL_DIAL);
	input_set_capability(f->wheel, EV_REL, REL_WHEEL);
	ret = input_register_device(f->wheel);
	if (ret)
		return ret;

	input->name = "ilce5100-front";
	input->id.bustype = BUS_HOST;
	input->open = front_open;
	for (i = 0; i < ARRAY_SIZE(keys); i++)
		input_set_capability(input, EV_KEY, keys[i]);
	input_set_drvdata(input, f);
	ret = input_setup_polling(input, front_poll);
	if (ret)
		return ret;
	input_set_poll_interval(input, POLL_MS);
	ret = input_register_device(input);
	if (ret)
		return ret;

	config.drv_data = f;
	config.fwnode = dev_fwnode(dev);
	psy = devm_power_supply_register(dev, &battery, &config);
	return PTR_ERR_OR_ZERO(psy);
}

/* The controller must not keep the permission to charge. */
static void front_remove(struct platform_device *pdev)
{
	struct front *f = platform_get_drvdata(pdev);

	scoped_guard(mutex, &f->lock) {
		front_flash_want(&f->flash, FLASH_REST, 0);
		f->held = false;
	}
	if (f->charges)
		front_update(f);
}

static const struct of_device_id front_of_match[] = {
	{ .compatible = "sony,ilce-5100-front" },
	{ }
};
MODULE_DEVICE_TABLE(of, front_of_match);

static struct platform_driver front_driver = {
	.probe = front_probe,
	.remove = front_remove,
	.driver = { .name = "front-cxd90014", .of_match_table = front_of_match, .suppress_bind_attrs = true, .dev_groups = front_groups },
};
module_platform_driver(front_driver);

MODULE_DESCRIPTION("Buttons, control wheel and battery of the Sony ILCE-5100");
MODULE_LICENSE("GPL");
