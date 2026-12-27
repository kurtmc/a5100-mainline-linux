// SPDX-License-Identifier: GPL-2.0-only
/*
 * Starts another kernel from RAM on Sony's 3.0.27 kernel, which has no kexec. Never touches flash.
 * For the camera's update mode only: there Linux leaves everything above 0x82d90000 unused. The kernel must already
 * have been copied to STAGING through /dev/mem. PAYLOAD_SIZE and PAYLOAD_SUM say which one, anything else is refused.
 * Built without Sony's headers, so the module record layout below is copied from the camera's own modules.
 */
typedef unsigned int u32;
typedef unsigned char u8;

extern int printk(const char *fmt, ...);
extern u32 __get_free_pages(u32 gfp, u32 order);
extern void free_pages(u32 addr, u32 order);
extern int smp_call_function(void (*fn)(void *), void *arg, int wait);
extern void *memcpy(void *to, const void *from, u32 size);

extern const u8 stub_start[], stub_end[];

#define LINEAR		0x40000000u	/* physical minus virtual address of lowmem */
#define RAM		0x80000000u
#define PARK_PAGE	RAM
#define STAGING		(RAM + (64u << 20))	/* must be in the first 128 MB, where the kernel looks for its RAM base */
#define PL310		0xf8002000u	/* mapped one to one by Sony's kernel */
#define GFP_KERNEL	0xd0
#define LINE		32
#ifndef WATCHDOG_US
#define WATCHDOG_US	(90 * 1000 * 1000)
#endif
/* Memory type, access and sharing bits. Sony maps lowmem in 16 MB supersections, so the base cannot be copied. */
#define SECTION_ATTRS	0x0001fdee
#define EINVAL		22
#define ENOMEM		12
#define ECANCELED	125

struct params {
	u32 src, dst, size, park, wdt_us, release, parked[4];
};

#define cp_read(crn, op1, crm, op2) ({ u32 v; \
	asm volatile("mrc p15, " #op1 ", %0, " #crn ", " #crm ", " #op2 : "=r"(v)); v; })
#define cp_write(v, crn, op1, crm, op2) \
	asm volatile("mcr p15, " #op1 ", %0, " #crn ", " #crm ", " #op2 : : "r"(v) : "memory")
#define barrier_all() asm volatile("dsb\n isb" : : : "memory")

static volatile u32 *reg(u32 addr) { return (volatile u32 *)addr; }

static u32 translate(u32 virt)
{
	cp_write(virt, c7, 0, c8, 0);
	barrier_all();
	u32 par = cp_read(c7, 0, c4, 0);
	if (par & 1)
		return 0;
	u32 offset = par & 2 ? 0xffffff : 0xfff;	/* supersection or page */
	return (par & ~offset) | (virt & offset);
}

static void clean(u32 virt, u32 size)
{
	for (u32 a = virt; a < virt + size; a += LINE)
		cp_write(a, c7, 0, c14, 1);
	barrier_all();
	if (!(*reg(PL310 + 0x100) & 1))
		return;
	for (u32 a = virt; a < virt + size; a += LINE)
		*reg(PL310 + 0x7f0) = a + LINEAR;
	*reg(PL310 + 0x730) = 0;
	while (*reg(PL310 + 0x730) & 1)
		;
	barrier_all();
}

static u32 table_phys, stub_phys, params_phys;

static void go(void *unused)
{
	u32 cpu = cp_read(c0, 0, c0, 5) & 3;

	asm volatile("cpsid if" : : : "memory");
	barrier_all();
	cp_write((cp_read(c2, 0, c0, 0) & 0x3fff) | table_phys, c2, 0, c0, 0);
	barrier_all();
	cp_write(0, c8, 0, c7, 0);
	cp_write(0, c7, 0, c5, 6);
	barrier_all();
	register u32 r0 asm("r0") = params_phys;
	register u32 r1 asm("r1") = cpu;
	register u32 r2 asm("r2") = stub_phys;
	asm volatile("bx %2" : : "r"(r0), "r"(r1), "r"(r2) : "memory");
	__builtin_unreachable();
}

static u32 checksum(const u32 *p, u32 size)
{
	u32 sum = 0;

	for (u32 i = 0; i < size / 4; i++)
		sum = (sum << 1 | sum >> 31) + p[i];
	return sum;
}

int init_module(void)
{
	u32 size = PAYLOAD_SIZE, stub_size = stub_end - stub_start, buffer = STAGING - LINEAR;
	u32 pgd = (cp_read(c2, 0, c0, 0) & ~0x3fffu) - LINEAR;
	u32 table = __get_free_pages(GFP_KERNEL, 2);
	u32 page = __get_free_pages(GFP_KERNEL, 0);
	int err = -ENOMEM;

	if (!table || !page)
		goto fail;

	table_phys = table + LINEAR;
	stub_phys = page + LINEAR;
	params_phys = stub_phys + ((stub_size + 31) & ~31u);
	u32 section = ((u32 *)pgd)[page >> 20];
	printk("a5100-boot: payload %u bytes at %08x, stub %08x, table %08x, section %08x, ttbcr %x\n",
	       size, translate(buffer), stub_phys, table_phys, section, cp_read(c2, 0, c0, 2));

	err = -EINVAL;
	if (translate(buffer) != STAGING || translate(buffer + size) != STAGING + size || translate(page) != stub_phys || translate(pgd) != pgd + LINEAR ||
	    (section & 3) != 2 || cp_read(c2, 0, c0, 2) & 7) {
		printk("a5100-boot: this kernel's memory layout is not the expected one, nothing started\n");
		goto fail;
	}

	u32 sum = checksum((void *)buffer, size);
	if (sum != PAYLOAD_SUM) {
		printk("a5100-boot: the kernel in RAM has checksum %08x, not %08x, nothing started\n", sum, PAYLOAD_SUM);
		goto fail;
	}
	memcpy((void *)page, stub_start, stub_size);
	*(struct params *)(params_phys - LINEAR) = (struct params){
		.src = STAGING, .dst = STAGING, .size = size, .park = PARK_PAGE, .wdt_us = WATCHDOG_US,
	};
	memcpy((void *)table, (void *)pgd, 16384);
	((u32 *)table)[stub_phys >> 20] = (stub_phys & 0xfff00000) | (section & SECTION_ATTRS);
	clean(buffer, size);
	clean(table, 16384);
	clean(page, 4096);

#ifdef DRY_RUN
	printk("a5100-boot: dry run passed, nothing started\n");
	err = -ECANCELED;
	goto fail;
#endif
	printk("a5100-boot: starting the new kernel\n");
	smp_call_function(go, 0, 0);
	go(0);
fail:
	if (table)
		free_pages(table, 2);
	if (page)
		free_pages(page, 0);
	return err;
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
struct module_record __this_module = { .name = "a5100_boot", .init = init_module };
