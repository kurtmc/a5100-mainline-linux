// SPDX-License-Identifier: GPL-2.0-only
/*
 * Start another kernel from RAM on the running mainline kernel, without restarting the camera. Never touches flash.
 * insmod a5100_reload.ko image=/tmp/payload.bin sum=0x... [dry=1]. stub.S is the one that starts mainline from Sony's kernel.
 * Everything the jump needs lies above Linux's memory: the image at 0x91000000, the stub and page table at 0x90f00000.
 */
#include <linux/io.h>
#include <linux/kernel_read_file.h>
#include <linux/module.h>
#include <linux/stop_machine.h>
#include <linux/vmalloc.h>
#include <asm/barrier.h>
#include <asm/cp15.h>

#define RAM		0x80000000u
#define PARK_PAGE	RAM
#define TARGET		(RAM + (64u << 20))	/* the kernel looks for its RAM base in the 128 MB it starts in */
#define AREA		0x90f00000u
#define STUB		AREA
#define PARAMS		(AREA + 0x2000)
#define TABLE		(AREA + 0x4000)
#define IMAGE		0x91000000u
#define MAX_IMAGE	(16u << 20)
#define WATCHDOG_US	(90 * 1000 * 1000)
#define SECTION		0x1140eu		/* shared, write-back, kernel read, write and execute */

struct params { u32 src, dst, size, park, wdt_us, release, parked[4]; };
extern const u8 stub_start[], stub_end[];

static char *image = "/tmp/payload.bin";
module_param(image, charp, 0);
static uint sum;
module_param(sum, uint, 0);
static bool dry;
module_param(dry, bool, 0);

static int go(void *unused)
{
	u32 ttbr, cpu;

	asm volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(cpu));
	asm volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(ttbr));
	asm volatile("cpsid if" : : : "memory");
	dsb(); isb();
	asm volatile("mcr p15, 0, %0, c2, c0, 0" : : "r"((ttbr & 0x3fff) | TABLE) : "memory");
	isb();
	asm volatile("mcr p15, 0, %0, c8, c7, 0\n mcr p15, 0, %0, c7, c5, 6" : : "r"(0) : "memory");
	dsb(); isb();
	register u32 r0 asm("r0") = PARAMS;
	register u32 r1 asm("r1") = cpu & 3;
	register u32 r2 asm("r2") = STUB;
	asm volatile("bx %2" : : "r"(r0), "r"(r1), "r"(r2) : "memory");
	unreachable();
}

static u32 checksum(const u32 *p, u32 size)
{
	u32 s = 0, i;

	for (i = 0; i < size / 4; i++)
		s = rol32(s, 1) + p[i];
	return s;
}

static int __init reload_init(void)
{
	void *data = NULL, __iomem *area, *img;
	u32 ttbr, ttbcr, size, *pgd;
	ssize_t n;

	if (num_online_cpus() != 4 || pfn_valid(__phys_to_pfn(AREA)))
		return pr_err("a5100-reload: not the expected memory or core layout\n"), -EINVAL;
	n = kernel_read_file_from_path(image, 0, &data, MAX_IMAGE, NULL, READING_KEXEC_IMAGE);
	if (n < 0)
		return n;
	size = n;
	if (size & 31 || ((u32 *)data)[9] != 0x016f2818 || checksum(data, size) != sum) {
		pr_err("a5100-reload: %u bytes with checksum %08x are not the expected kernel\n", size, checksum(data, size));
		vfree(data);
		return -EINVAL;
	}
	area = ioremap(AREA, 0x8000);
	img = ioremap(IMAGE, size);
	if (!area || !img)
		return -ENOMEM;
	memcpy_toio(img, data, size);
	memcpy_toio(area, stub_start, stub_end - stub_start);
	struct params p = { .src = IMAGE, .dst = TARGET, .size = size, .park = PARK_PAGE, .wdt_us = WATCHDOG_US };
	memcpy_toio(area + PARAMS - AREA, &p, sizeof(p));
	asm volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(ttbr));
	asm volatile("mrc p15, 0, %0, c2, c0, 2" : "=r"(ttbcr));
	pgd = phys_to_virt(ttbr & ~0x3fffu);
	memcpy_toio(area + TABLE - AREA, pgd, 0x4000);
	writel((AREA & 0xfff00000) | SECTION, area + TABLE - AREA + (AREA >> 20) * 4);
	memcpy_fromio(data, img, size);
	pr_info("a5100-reload: %u bytes, checksum in place %08x, ttbr %08x, ttbcr %x, old entry %08x\n", size, checksum(data, size), ttbr, ttbcr, pgd[AREA >> 20]);
	if (checksum(data, size) != sum || ttbcr & 7) {
		vfree(data); iounmap(area); iounmap(img);
		return -EIO;
	}
	vfree(data);
	if (dry) {
		pr_info("a5100-reload: dry run passed, nothing started\n");
		iounmap(area); iounmap(img);
		return -ECANCELED;
	}
	pr_info("a5100-reload: starting the new kernel\n");
	mb();
	stop_machine(go, NULL, cpu_online_mask);	/* no interrupt is active on any core this way */
	return 0;
}
module_init(reload_init);
MODULE_DESCRIPTION("Start another kernel on the ILCE-5100 without a restart");
MODULE_LICENSE("GPL");
