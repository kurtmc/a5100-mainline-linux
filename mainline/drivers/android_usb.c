// SPDX-License-Identifier: GPL-2.0
/*
 * What Android wants to know about the USB cable: /sys/class/android_usb/android0/state, and a message when it changes.
 * Android's own kernels have this in the gadget code. Without the class Android 13 starts without its part for USB devices, and there is no MTP.
 * Here mainline/initramfs/usb.sh writes the state: DISCONNECTED, CONNECTED or CONFIGURED.
 */
#include <linux/device.h>
#include <linux/kdev_t.h>
#include <linux/module.h>

static char state[16] = "DISCONNECTED";
static struct device *android0;

static ssize_t state_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n", state);
}

static ssize_t state_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	char text[32], *words[] = { text, NULL };

	if (sscanf(buf, "%15s", state) != 1)
		return -EINVAL;
	snprintf(text, sizeof(text), "USB_STATE=%s", state);
	kobject_uevent_env(&dev->kobj, KOBJ_CHANGE, words);
	return count;
}
static DEVICE_ATTR_RW(state);

static struct attribute *android_usb_attrs[] = { &dev_attr_state.attr, NULL };
ATTRIBUTE_GROUPS(android_usb);

static const struct class android_usb = { .name = "android_usb", .dev_groups = android_usb_groups };

static int __init android_usb_init(void)
{
	int ret = class_register(&android_usb);

	if (ret)
		return ret;
	android0 = device_create(&android_usb, NULL, MKDEV(0, 0), NULL, "android0");
	if (IS_ERR(android0))
		class_unregister(&android_usb);
	return PTR_ERR_OR_ZERO(android0);
}
module_init(android_usb_init);

static void __exit android_usb_exit(void)
{
	device_unregister(android0);
	class_unregister(&android_usb);
}
module_exit(android_usb_exit);

MODULE_DESCRIPTION("USB state for Android");
MODULE_LICENSE("GPL");
