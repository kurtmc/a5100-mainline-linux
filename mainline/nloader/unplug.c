// SPDX-License-Identifier: GPL-2.0-only
/*
 * Tell Sony's 3.0 software that the USB cable is out while it is still in, so that live view can start and nobody has to pull it.
 * Sony's driver (drivers/usb/f_usb/usb_otg.c, published by Sony) reads the cable's power line when it changes and calls fusb_notify_vbus(). This makes the same call.
 * That function is not exported. It is found by its distance from one that is, and every word of both is compared first, so another kernel is left alone.
 * Built with -DPLUG it reports the cable as in again, so the laptop can fetch what was recorded.
 * Touches no register and no flash. The module never stays loaded.
 */
typedef unsigned int u32;
typedef unsigned char u8;

extern int printk(const char *fmt, ...);
extern int fusb_otg_get_vbus(void);

#define DISTANCE	0x598
#define STATE		(0x88 / 4)	/* fusb_device_control.vbus */
#define ON		0
#define OFF		1
#define LITERAL		12		/* the word after fusb_otg_get_vbus() that points to the driver's state */
#ifdef PLUG
#define NEW		ON
#define NAME		"a5100_plug"
#define SAID		"in"
#else
#define NEW		OFF
#define NAME		"a5100_unplug"
#define SAID		"out"
#endif
#define ECANCELED	125		/* done, and do not stay loaded */
#define EALREADY	114
#define ENODEV		19
#define ENOEXEC		8

static const u32 get_vbus[] = { 0xe1a0c00d, 0xe92dd800, 0xe24cb004, 0xe59f301c, 0xe5930000, 0xe3500000, 0x089da800, 0xe5900088, 0xe3500000, 0x03a00003, 0x13a00000, 0xe89da800, 0x403b5d1c };
static const u32 notify_vbus[] = { 0xe1a0c00d, 0xe92dd870, 0xe24cb004, 0xe24dd014, 0xe5903088, 0xe1a04000, 0xe1a05001, 0xe1530001, 0x0a00000c, 0xe3510000, 0xe3a03001, 0xe24b1028, 0xe3a06000, 0xe50b3028, 0x02833002, 0x150b6024, 0x050b3024, 0xe50b6020, 0xebffffb7, 0xe3550001, 0xe5845088, 0x0584608c, 0xe24bd018, 0xe89da870 };

int init_module(void)
{
	const u32 *get = (const u32 *)fusb_otg_get_vbus, *notify = get + DISTANCE / 4;
	u32 *fusb;

	for (u32 i = 0; i < sizeof(get_vbus) / 4; i++)
		if (get[i] != get_vbus[i])
			return -ENOEXEC;
	for (u32 i = 0; i < sizeof(notify_vbus) / 4; i++)
		if (notify[i] != notify_vbus[i])
			return -ENOEXEC;
	fusb = *(u32 **)get[LITERAL];
	if (!fusb)
		return -ENODEV;
	if (fusb[STATE] == NEW)
		return -EALREADY;
	((void (*)(u32 *, u32))notify)(fusb, NEW);
	printk("a5100-unplug: cable reported as " SAID "\n");
	return -ECANCELED;
}

__attribute__((section(".modinfo"), used, aligned(1)))
static const char modinfo[] = "license=GPL\0depends=\0vermagic=3.0.27_nl-rt106 SMP preempt mod_unload ARMv7 ";

struct module_record {
	u32 state, list[2];
	char name[56];
	u8 pad0[0xbc - 12 - 56];
	int (*init)(void);
	u8 pad1[0x12c - 0xc0];
};
_Static_assert(sizeof(struct module_record) == 0x12c, "module record size");
__attribute__((section(".gnu.linkonce.this_module"), used))
struct module_record __this_module = { .name = NAME, .init = init_module };
