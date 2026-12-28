// SPDX-License-Identifier: GPL-2.0-only
/*
 * Start the mainline kernel from RAM on Sony's NORMAL-boot 3.0.27 kernel (reached through service mode), which has no kexec.
 * Never touches flash. The power controller stays in its normal state, so the display and imaging rails stay powered.
 *
 * The kernel image must already sit at IMAGE (physical) in the offline secgrp region, written there over service mode.
 * The stub, params and a page-table copy live at AREA (also offline secgrp), clear of where the kernel lands.
 * PAYLOAD_SIZE and PAYLOAD_SUM name the one image this will start; anything else is refused.
 * DRY_RUN validates everything (map, checksum, table) and returns without jumping.
 *
 * Built without Sony's headers; the module record layout is copied from the camera's own modules, vermagic matched.
 */
typedef unsigned int u32;
typedef unsigned char u8;

extern int printk(const char *fmt, ...);
extern void *__arm_ioremap(u32 phys, u32 size, u32 mtype);
extern int smp_call_function(void (*fn)(void *), void *arg, int wait);
extern void *memcpy(void *to, const void *from, u32 size);

extern const u8 stub_start[], stub_end[];

#define LINEAR		0x40000000u	/* physical minus virtual of lowmem (PAGE_OFFSET 0x40000000, RAM base 0x80000000) */
#define RAM		0x80000000u
#define PARK_PAGE	RAM
#define TARGET		(RAM + (64u << 20))	/* where the mainline kernel is placed and entered: 0x84000000 */
#define AREA		0x90f00000u		/* offline secgrp: stub + params + table, untouched by the copy to TARGET */
#define STUB		AREA
#define PARAMS		(AREA + 0x2000u)
#define TABLE		(AREA + 0x4000u)
#define IMAGE		0x91000000u		/* offline secgrp: the staged kernel image */
#define PL310		0xf8002000u
#define MT_DEVICE	0u
#define SECTION		0x1140eu		/* 1 MB section: shared, kernel rwx (same as the reload module) */
#define LINE		32
#ifndef WATCHDOG_US
#define WATCHDOG_US	(90 * 1000 * 1000)
#endif
#define EINVAL		22
#define ENOMEM		12
#define ECANCELED	125

/* The picture hardware, for check.h: all blocks. The per-core watchdog keeps running during the check, so a hang restarts the camera. */
#include "blocks.h"
static struct block { u32 at, size; volatile u8 *map; } blocks[] = { BLOCK_LIST, { 0xf2402000, 0x1000 }, { 0xf8000000, 0x1000 } };
#define BLOCKS (sizeof(blocks) / sizeof(blocks[0]))
static u32 watchdog_count;

static volatile u32 *reg(u32 a)
{
	for (u32 i = 0; i < BLOCKS; i++)
		if (a - blocks[i].at < blocks[i].size)
			return (volatile u32 *)(blocks[i].map + (a - blocks[i].at));
	return (volatile u32 *)blocks[BLOCKS - 1].map;	/* never reached: check_test.c runs the same code with the same list */
}

static u32 rd(u32 a) { u32 v = *reg(a); asm volatile("dmb" : : : "memory"); return v; }
static void wr(u32 a, u32 v) { asm volatile("dsb" : : : "memory"); *reg(a) = v; }

/* What Sony's kernel does on every timer tick (watchdog_tick in its wdt.c), only after its software was stopped. There are two kinds of watchdog, 500 ms each: one per core, and one for the
 * whole camera that only core 0 feeds. Core 0 does not take ticks during the check, so the core that runs the check feeds that one. */
static void pet(void)
{
	if (watchdog_count)
		*reg(0xf8000620) = watchdog_count;
	*reg(0xf2402004) = 0x10;
}

#define cp_read(crn, op1, crm, op2) ({ u32 v; \
	asm volatile("mrc p15, " #op1 ", %0, " #crn ", " #crm ", " #op2 : "=r"(v)); v; })

/* Hold the other three processors and keep this one, for a few ms, then let Sony's software go on. */
#include "profile.h"
#define THREAD_SIZE	0x2000u
static volatile u32 held, let_go;
static volatile struct profile *profile;
static u32 comm_at;	/* where a task keeps its name */

static u32 stack_base(void) { u32 here; return (u32)&here & ~(THREAD_SIZE - 1); }
static u32 current_task(void) { return *(u32 *)(stack_base() + 12); }	/* struct thread_info: flags, preempt_count, addr_limit, task */
static int is_code(u32 v) { return (v >= 0x3f000000u && v < 0x40700000u && (v < 0x40000000u || v >= 0x40008000u)) || (v & 1 && v >= 0x43541000u && v < 0x43b70000u); }

/* What this processor did when the interrupt came. The registers are on the stack: r0 to r12, sp, lr, pc, psr, r0 again. sp points just behind them if the kernel was interrupted. */
static void record(void)
{
	u32 now = *reg(0xf3c300e0), sync_at = *reg(0xf3c30038), end = stack_base() + THREAD_SIZE, n, failed, calls = 0;
	static volatile u32 next;
	volatile struct profile_entry *e;
	u32 *w;

	if (!profile)
		return;
	do {
		asm volatile("ldrex %0, [%2]\n add %0, %0, #1\n strex %1, %0, [%2]" : "=&r"(n), "=&r"(failed) : "r"(&next) : "memory", "cc");
	} while (failed);
	if (n > PROFILE_MAX) {
		profile->lost = n - PROFILE_MAX;
		return;
	}
	e = &profile->entry[n - 1];
	e->at = (now - sync_at) / 2 | *reg(0xf3402028) << 31;
	e->cpu = cp_read(c0, 0, c0, 5) & 3;
	e->task = current_task();
	for (w = (u32 *)&w; (u32)(w + 18) <= end; w++)
		if (((w[16] & 0x1f) == 0x13 && w[13] - (u32)(w + 18) <= 8) || ((w[16] & 0x1f) == 0x10 && end - (u32)(w + 18) <= 8))
			break;
	if ((u32)(w + 18) > end)
		return;
	e->r0 = w[0];
	e->r4 = w[4];
	e->lr = w[14];
	e->pc = w[15];
	e->psr = w[16];
	if ((w[16] & 0x1f) == 0x13)
		for (w += 18; (u32)w < end && calls < PROFILE_CALLS; w++)
			if (is_code(*w))
				e->call[calls++] = *w;
	profile->count = n;
}

/* The names of all tasks in the records. */
static void name_tasks(void)
{
	for (u32 i = 0; i < profile->count && comm_at; i++) {
		u32 task = profile->entry[i].task, k;

		for (k = 0; k < profile->tasks && profile->name[k].task != task; k++)
			;
		if (k < profile->tasks || k == PROFILE_TASKS || !task)
			continue;
		profile->name[k].task = task;
		for (u32 c = 0; c < 4; c++)
			profile->name[k].comm[c] = *(u32 *)(task + comm_at + 4 * c);
		profile->tasks = k + 1;
	}
}

/* The profile starts empty. This task is the one that loads the module, which tells where a task keeps its name. */
static void profile_begin(volatile void *map)
{
	volatile u32 *p = map;
	u32 task = current_task();

	for (u32 i = 0; i < PROFILE_SIZE / 4; i++)
		p[i] = 0;
	for (u32 at = 0; at < 0x800 && !comm_at; at += 4)
		if (*(u32 *)(task + at) == 0x6d736e69 && (*(u32 *)(task + at + 4) & 0xffffff) == 0x646f)	/* "insmod" */
			comm_at = at;
	profile = map;
	profile->magic = PROFILE_MAGIC;
}

/* Other tasks of Sony's software cannot take this processor while this is on. */
static void keep_processor(int on) { *(volatile u32 *)(stack_base() + 4) += on ? 1 : -1; asm volatile("" : : : "memory"); }

static void count_held(u32 by)
{
	u32 v, failed;

	do {
		asm volatile("ldrex %0, [%2]\n add %0, %0, %3\n strex %1, %0, [%2]" : "=&r"(v), "=&r"(failed) : "r"(&held), "r"(by) : "memory", "cc");
	} while (failed);
	asm volatile("dmb" : : : "memory");
}

static void hold(void *unused)	/* in an interrupt, so nothing else runs here */
{
	count_held(1);
	record();
	while (!let_go)
		asm volatile("" : : : "memory");
	count_held(-1u);
}

/* Returns how many processors it holds. */
static u32 freeze(void)
{
	let_go = 0;
	asm volatile("dsb" : : : "memory");
	smp_call_function(hold, 0, 0);
	asm volatile("cpsid i" : : : "memory");
	for (u32 round = 0; held < 3 && round < 100000; round++)
		asm volatile("" : : : "memory");
	return held;
}

static void thaw(void)
{
	let_go = 1;
	asm volatile("dsb" : : : "memory");
	for (u32 round = 0; held && round < 2000000; round++)
		asm volatile("" : : : "memory");
	asm volatile("cpsie i" : : : "memory");
}

static void alone(void) { asm volatile("cpsid i" : : : "memory"); }
static void together(void) { asm volatile("cpsie i" : : : "memory"); }

/* The two raw pictures. A mark in every 16 KB shows afterwards which parts were written after Sony's software stopped. Only in the part that live view uses, the rest holds the results of develop.c. */
#define RAW		0x94a28000u
#define RAW_SIZE	0x562000u
static volatile u32 *raw;

static void mark_raw(void)
{
	for (u32 b = 0; raw && b < 2; b++)
		for (u32 i = 0; i < 570 * 1152 / 4; i += 0x4000 / 4)
			raw[(0x800 + b * 0x2b0800) / 4 + i] = 0x5a5ac3c3;
}

#include "check.h"
static volatile struct check_log *check_log;
static volatile struct shots *shots;

struct params { u32 src, dst, size, park, wdt_us, release, parked[4]; };

#define cp_write(v, crn, op1, crm, op2) \
	asm volatile("mcr p15, " #op1 ", %0, " #crn ", " #crm ", " #op2 : : "r"(v) : "memory")
#define barrier_all() asm volatile("dsb\n isb" : : : "memory")

static u32 stub_phys = STUB, params_phys = PARAMS, table_phys = TABLE;

static u32 checksum(const volatile u32 *p, u32 size)
{
	u32 sum = 0;

	for (u32 i = 0; i < size / 4; i++)
		sum = (sum << 1 | sum >> 31) + p[i];
	return sum;
}

static volatile u32 checked;

static void go(void *unused)
{
	u32 cpu = cp_read(c0, 0, c0, 5) & 3;
	u32 ttbr = cp_read(c2, 0, c0, 0);
	u32 count;

	asm volatile("cpsid if" : : : "memory");
	/* Core 0 starts mainline and gives up if the others do not park in time. If the check runs on another core, wait here until it is over. */
	count = *reg(0xf8000620);
	while (!cpu && !checked)
		if (count)
			*reg(0xf8000620) = count;
	barrier_all();
	cp_write((ttbr & 0x3fff) | table_phys, c2, 0, c0, 0);
	barrier_all();
	cp_write(0, c8, 0, c7, 0);		/* flush TLB */
	cp_write(0, c7, 0, c5, 6);		/* flush branch predictor */
	barrier_all();
	register u32 r0 asm("r0") = params_phys;
	register u32 r1 asm("r1") = cpu;
	register u32 r2 asm("r2") = stub_phys;
	asm volatile("bx %2" : : "r"(r0), "r"(r1), "r"(r2) : "memory");
	__builtin_unreachable();
}

int init_module(void)
{
	u32 size = PAYLOAD_SIZE, good;
	volatile u8 *area = __arm_ioremap(AREA, 0x8000, MT_DEVICE);
	volatile u8 *img = __arm_ioremap(IMAGE, size, MT_DEVICE);
	u32 ttbr = cp_read(c2, 0, c0, 0);
	u32 *pgd = (u32 *)((ttbr & ~0x3fffu) - LINEAR);	/* current L1 table, lowmem-mapped */
	u32 sum, i;

	if (!area || !img)
		return -ENOMEM;

	sum = checksum((u32 *)img, size);
	printk("a5100-nload: image at %08x, %u bytes, checksum %08x (want %08x), ttbr %08x, ttbcr %x\n",
	       IMAGE, size, sum, PAYLOAD_SUM, ttbr, cp_read(c2, 0, c0, 2));
	if (sum != PAYLOAD_SUM || (cp_read(c2, 0, c0, 2) & 7)) {
		printk("a5100-nload: wrong image or split TTBR, nothing started\n");
		return -EINVAL;
	}

	/* stub into AREA+0 */
	for (i = 0; i < (u32)(stub_end - stub_start); i++)
		area[i] = stub_start[i];
	/* params into AREA+0x2000 */
	{
		struct params p = { .src = IMAGE, .dst = TARGET, .size = size, .park = PARK_PAGE, .wdt_us = WATCHDOG_US };
		volatile u8 *d = area + (PARAMS - AREA);
		for (i = 0; i < sizeof(p); i++)
			d[i] = ((u8 *)&p)[i];
	}
	/* page-table copy into AREA+0x4000, then an identity section for the stub's own megabyte */
	{
		volatile u32 *t = (u32 *)(area + (TABLE - AREA));
		for (i = 0; i < 0x4000 / 4; i++)
			t[i] = pgd[i];
		t[AREA >> 20] = (AREA & 0xfff00000u) | SECTION;
	}
	barrier_all();	/* the ioremap mappings are uncached, so the stub/params/table are already in RAM; the stub cleans the caches before copying.
			 * Never write PL310+0x77c on a running system: it discards the L2 cache without saving it, which reset the camera. */

#ifdef DRY_RUN
	printk("a5100-nload: dry run passed, nothing started\n");
	return -ECANCELED;
#endif
	for (u32 i = 0; i < BLOCKS; i++)
		if (!(blocks[i].map = __arm_ioremap(blocks[i].at, blocks[i].size, MT_DEVICE)))
			return -ENOMEM;
	if (!(check_log = __arm_ioremap(CHECK_LOG, CHECK_SIZE, MT_DEVICE)) || !(shots = __arm_ioremap(SHOT_LOG, SHOT_SIZE, MT_DEVICE)) || !(area = __arm_ioremap(PROFILE_LOG, PROFILE_SIZE, MT_DEVICE)))
		return -ENOMEM;
	profile_begin(area);
	raw = __arm_ioremap(RAW, RAW_SIZE, MT_DEVICE);	/* only for the marks, so it may fail */
	printk("a5100-nload: starting the mainline kernel\n");
	good = check_sony(check_log, shots);	/* returns at the moment to stop Sony's software, so nothing slow may follow */
#ifdef REHEARSAL
	for (u32 i = 0; i < 24; i++) {	/* there is no picture cycle in the emulator, so try the freeze by itself */
		check_log->held[freeze() & 3]++;
		for (volatile u32 k = 0; k < 1000000; k++)
			;
		thaw();
	}
	check_log->still_held = held;
	name_tasks();
#endif
#ifdef REHEARSAL	/* the emulated kernel does not start the watchdog that is on after a normal start (cxd90014_wdt_start in Sony's wdt.c) */
	*reg(0xf2402000) = 0x80000012;
	*reg(0xf2402008) = 500500;
	*reg(0xf2402000) = 0x80001012;
#endif
	smp_call_function(go, 0, 0);
	asm volatile("cpsid if" : : : "memory");
	watchdog_count = *reg(0xf8000620);
	check_stopped(check_log, shots, good);
	checked = 1;
	asm volatile("dsb" : : : "memory");
	go(0);
	return 0;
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
struct module_record __this_module = { .name = "a5100_nload", .init = init_module };
