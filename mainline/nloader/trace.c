// SPDX-License-Identifier: GPL-2.0-only
/*
 * Record every write of Sony's software to the picture hardware while it takes one photo. For Sony's 3.0 kernel, firmware 3.10. Writes nothing to flash.
 *
 * Sony's camera program runs inside the kernel and reaches the hardware through 1 MB sections of the page tables. This makes the sections of the picture hardware read only.
 * Each write then ends in the kernel's fault table, where trap() notes it, does it through a second mapping, and goes on behind the instruction.
 * A write that decode() does not know opens its section again for good, so Sony's software goes on and only the record of that section ends.
 * The kernel's page tables are copied for every process, so all copies are changed. They are found by comparing.
 *
 * The module presses the shutter button by pulling its lines low, as the button does. It prints where the record is, and stays loaded. tools/live_still.py reads it.
 */
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

extern int printk(const char *fmt, ...);
extern void *__arm_ioremap(u32 phys, u32 size, u32 type);
extern int smp_call_function(void (*fn)(void *), void *info, int wait);
extern u32 __get_free_pages(u32 flags, u32 order);
extern void msleep(u32 ms);

#include "trace_decode.h"

#define LINEAR		0x40000000u		/* physical = kernel address + this */
#define TEXT		0x40038000u
#define TEXT_END	0x40340000u
#define RAM_END		0x50000000u
#define READ_ONLY	0x8000u			/* APX of a section */
#define THREAD_SIZE	8192u
#define MB		0x100000u
#define ORDER		8			/* 1 MB at a time */
#define CHUNKS		20
#define WORDS		6
#define PER_CHUNK	(MB / 4 / WORDS)
#define FLAGS		0x12d0u			/* GFP_KERNEL, no warning, do not try hard */
#define TABLES		96
#define EINVAL		22
#define ENOMEM		12
#define HALF		(1u << 1)
#define FULL		(1u << 13)
#ifndef FOCUS_MS
#define FOCUS_MS	1500
#endif
#ifndef PRESS_MS
#define PRESS_MS	400
#endif
#ifndef AFTER_MS
#define AFTER_MS	2600
#endif

#define cp_read(crn, op1, crm, op2) ({ u32 v; asm volatile("mrc p15, " #op1 ", %0, " #crn ", " #crm ", " #op2 : "=r"(v)); v; })
#define cp_write(v, crn, op1, crm, op2) asm volatile("mcr p15, " #op1 ", %0, " #crn ", " #crm ", " #op2 : : "r"(v) : "memory")
#define barrier_all() asm volatile("dsb\n isb" : : : "memory")

/* The sections to record: serial ports and timers, timers, pins, clocks, the picture hardware, the sensor's front end. */
static struct region { u32 at; volatile u8 *map; volatile u32 on; } region[] = {
#ifdef REHEARSAL
	{ 0xf2000000 },
#endif
	{ 0xf2400000 }, { 0xf2800000 }, { 0xf2900000 }, { 0xf2a00000 },
	{ 0xf3000000 }, { 0xf3100000 }, { 0xf3200000 }, { 0xf3300000 }, { 0xf3400000 }, { 0xf3500000 }, { 0xf3600000 }, { 0xf3700000 },
	{ 0xf3800000 }, { 0xf3900000 }, { 0xf3a00000 }, { 0xf3b00000 }, { 0xf3c00000 }, { 0xf3d00000 }, { 0xf3e00000 }, { 0xf3f00000 }, { 0xfc000000 },
};
#define REGIONS (sizeof(region) / sizeof(region[0]))
static u8 which[256];				/* section (address bits 20 to 27) to region + 1 */
static u32 *table[TABLES], tables;		/* all copies of the first level page table */
static u32 *chunk[CHUNKS], chunks;
static volatile u32 next, odd_pc, odd_at, odd;	/* odd: writes that decode() did not know */
static volatile u32 late;			/* faults after a section was opened again */
#define SAVED(regs)	(regs)[-8]		/* where do_DataAbort() has put r5, which holds the status that the return uses */
static int (*old)(u32 at, u32 fsr, u32 *regs);
static volatile u32 *counter;			/* 2 MHz, the one Sony's picture code uses */
static volatile u32 *gpio;

static u32 stack_base(void) { u32 here; return (u32)&here & ~(THREAD_SIZE - 1); }

static u32 atomic_next(volatile u32 *p)
{
	u32 v, new, failed;

	do {
		asm volatile("ldrex %0, [%3]\n add %1, %0, #1\n strex %2, %1, [%3]" : "=&r"(v), "=&r"(new), "=&r"(failed) : "r"(p) : "memory", "cc");
	} while (failed);
	return v;
}

/* time in half us and the size of the write, address, value, code address, return address, task with processor and "in an interrupt" */
static void note(u32 time, u32 size, u32 at, u32 value, u32 pc, u32 lr)
{
	u32 n = atomic_next(&next), *p, base = stack_base();

	if (n >= chunks * PER_CHUNK)
		return;
	p = chunk[n / PER_CHUNK] + n % PER_CHUNK * WORDS;
	p[0] = (time & 0x3fffffff) | (size == 4 ? 0 : size == 2 ? 1u << 30 : 2u << 30);
	p[1] = at;
	p[2] = value;
	p[3] = pc;
	p[4] = lr;
	p[5] = *(u32 *)(base + 12) | (cp_read(c0, 0, c0, 5) & 3) | (*(u32 *)(base + 4) & 0x03ff0000 ? 4 : 0);
}

static void set_section(u32 *t, u32 index, u32 bits)
{
	t[index] = (t[index] & ~READ_ONLY) | bits;
	cp_write(&t[index], c7, 0, c10, 1);	/* clean, as the kernel does for its page tables */
}

static u32 *own_table(void) { return (u32 *)((cp_read(c2, 0, c0, 0) & ~0x3fffu) - LINEAR); }

/* Let this section be written again, everywhere. */
static void open_section(u32 index)
{
	for (u32 i = 0; i < tables; i++)
		set_section(table[i], index, 0);
	set_section(own_table(), index, 0);
	asm volatile("dsb" : : : "memory");
	cp_write(index << 20, c8, 0, c3, 3);	/* TLB entries of this address, on all processors */
	cp_write(index << 20, c8, 0, c7, 1);
	barrier_all();
}

/* In place of do_sect_fault(). regs: r0 to r15, status. Interrupts are off here. */
static int trap(u32 at, u32 fsr, u32 *regs)
{
	u32 i = at >= 0xf0000000u ? which[at >> 20 & 0xff] : 0, pc = regs[15], thumb = regs[16] >> 5 & 1, time;
	struct store s;
	struct region *r;

	if (!i || !(fsr & 0x800) || (regs[16] & 0x1f) != 0x13)
		return old(at, fsr, regs);
	r = &region[i - 1];
	if (!r->on || SAVED(regs) != regs[16] || !decode((void *)pc, thumb, regs, &s) || at - s.at >= s.size * s.count || (s.at ^ (s.at + s.size * s.count - 1)) >> 20) {
		if (r->on) {
			r->on = 0;
			odd_pc = pc;
			odd_at = at;
			odd++;
			note(*counter, 4, 0, at, pc | thumb, regs[14]);
		} else {
			late++;
		}
		open_section(at >> 20);
		return 0;		/* and the write is tried again */
	}
	time = *counter;
	for (i = 0; i < s.count; i++) {
		volatile u8 *to = r->map + (s.at & (MB - 1)) + i * s.size;

		if (s.size == 4)
			*(volatile u32 *)to = s.value[i];
		else if (s.size == 2)
			*(volatile u16 *)to = s.value[i];
		else
			*to = s.value[i];
	}
	for (i = 0; i < s.count; i++)
		note(time, s.size, s.at + i * s.size, s.value[i], pc | thumb, regs[14]);
	if (s.back < 15)
		regs[s.back] = s.base;
	regs[15] = pc + s.length;
	if (thumb)
		SAVED(regs) = regs[16] = after_it(regs[16]);
	return 0;
}

static void flush(void *unused)
{
	barrier_all();
	cp_write(0, c8, 0, c7, 0);
	barrier_all();
}

static void flush_all(void)
{
	smp_call_function(flush, 0, 1);
	flush(0);
}

/* A copy of the kernel's page table has the same entries for the kernel and all hardware. */
static int is_table(const u32 *t, const u32 *mine)
{
	for (u32 i = 0x400; i < 0x410; i++)
		if (t[i] != mine[i])
			return 0;
	for (u32 i = 0xf00; i < 0xfd0; i++)
		if ((t[i] ^ mine[i]) & ~(which[i & 0xff] ? READ_ONLY : 0))
			return 0;
	return 1;
}

static void find_tables(void)
{
	const u32 *mine = own_table();

	tables = 0;
	for (u32 a = 0x40000000u; a < RAM_END && tables < TABLES; a += 0x4000)
		if (is_table((u32 *)a, mine))
			table[tables++] = (u32 *)a;
}

static void protect(u32 bits)
{
	for (u32 i = 0; i < REGIONS; i++)
		if (!bits || region[i].on)
			for (u32 k = 0; k < tables; k++)
				set_section(table[k], region[i].at >> 20, bits);
	flush_all();
}

/* do_DataAbort() from Sony's sources. The kernels for normal use and for updates differ only in two calls and the address of the table. */
static const u32 abort_words[] = { 0xe1a0c00d, 0xe92dd9f0, 0xe24cb004, 0xe24dd08c, 0xe2015b01, 0xe201300f, 0xe59f7074, 0xe1a04001, 0xe1835325, 0xe3c11102, 0xe1a06000, 0xe1a08002, 0xe7973205, 0xe12fff33 };
static const char fault_name[] = "section permission fault";

static u32 *find_entry(void)
{
	for (const u32 *p = (u32 *)TEXT; p < (u32 *)TEXT_END; p++) {
		u32 i, *e;
		const char *name;

		for (i = 0; i < sizeof(abort_words) / 4 && p[i] == abort_words[i]; i++)
			;
		if (i < sizeof(abort_words) / 4)
			continue;
		if (p[37] < TEXT || p[37] >= 0x40400000u || p[37] & 3)
			return 0;
		e = (u32 *)(p[37] + 13 * 16);	/* function, signal, code, name */
		name = (const char *)e[3];
		if (e[0] < TEXT || e[0] >= TEXT_END || e[3] < TEXT || e[3] >= 0x40400000u)
			return 0;
		for (i = 0; i < sizeof(fault_name); i++)
			if (name[i] != fault_name[i])
				return 0;
		return e;
	}
	return 0;
}

static void line(u32 pin, int down)
{
	if (down) {
		gpio[0x48 / 4] = pin;		/* level low */
		gpio[0x04 / 4] = pin;		/* output */
	} else {
		gpio[0x08 / 4] = pin;		/* input again */
	}
}

static void mark(u32 what) { note(*counter, 4, 4, what, 0, 0); }

static void wait_ms(u32 ms)
{
	for (; ms >= 20 && next < chunks * PER_CHUNK; ms -= 20)
		msleep(10);			/* takes up to 20 ms with a 100 Hz tick */
}

#ifdef REHEARSAL
/* One of each kind of store, some of them under a condition. The emulator prints the writes that arrive. */
extern u32 trace_test(u32 at);
asm(".pushsection .text\n .syntax unified\n .thumb\n .align 2\n .type trace_test, %function\n trace_test:\n"
    " push {r4-r7, lr}\n movs r4, #0x44\n movs r5, #0x55\n movs r6, #0x66\n movw r7, #0x7777\n"
    " str r7, [r0]\n str r4, [r0, #4]\n strh r7, [r0, #8]\n strb.w r7, [r0, #10]\n strd r4, r5, [r0, #16]\n"
    " mov r1, r0\n adds r1, #32\n stmia r1!, {r4, r5, r6}\n str r7, [r1], #4\n str.w r6, [r1, #-4]!\n"
    " cmp r4, r4\n itete eq\n streq r7, [r0, #64]\n strne r4, [r0, #68]\n streq r5, [r0, #72]\n strne r6, [r0, #76]\n"
    " ite ne\n strne r7, [r0, #80]\n streq r4, [r0, #84]\n str r1, [r0, #88]\n"
    " subs r0, r1, r0\n pop {r4-r7, pc}\n .arm\n .popsection");
#endif

int init_module(void)
{
	u32 *entry = find_entry(), *mine = own_table(), comm_at = 0, seen[48], tasks = 0, count, bad = 0, before;

	if (!entry || cp_read(c2, 0, c0, 2) & 7 || (cp_read(c3, 0, c0, 0) >> 4 & 3) != 1 || cp_read(c1, 0, c0, 0) >> 29 & 1) {
		printk("a5100-trace: not the kernel this was made for: entry %p, ttbcr %x, domains %x, control %x\n", entry, cp_read(c2, 0, c0, 2), cp_read(c3, 0, c0, 0), cp_read(c1, 0, c0, 0));
		return -EINVAL;
	}
	for (u32 i = 0; i < REGIONS; i++) {
		if (mine[region[i].at >> 20] != (region[i].at | 0x11452)) {	/* 1 MB, device, kernel may read and write, same address */
			printk("a5100-trace: section %08x is mapped as %08x\n", region[i].at, mine[region[i].at >> 20]);
			return -EINVAL;
		}
		region[i].map = __arm_ioremap(region[i].at, MB, 0);
		if (!region[i].map)
			return -ENOMEM;
		if (region[i].at == 0xf2900000)
			gpio = (volatile u32 *)(region[i].map + 0x10000);
		if (region[i].at == 0xf3c00000)
			counter = (volatile u32 *)(region[i].map + 0x300e0);
	}
	while (chunks < CHUNKS && (chunk[chunks] = (u32 *)__get_free_pages(FLAGS, ORDER)))
		chunks++;
	for (u32 i = 0; i < 0x800 && !comm_at; i += 4)	/* where a task keeps its name: this one is called insmod */
		if (*(u32 *)(*(u32 *)(stack_base() + 12) + i) == 0x6d736e69)
			comm_at = i;
	for (u32 i = 0; i < REGIONS; i++)
		which[region[i].at >> 20 & 0xff] = i + 1;
	find_tables();
	printk("a5100-trace: %u MB for the record, %u page tables, handler %08x, name at %x\n", chunks, tables, entry[0], comm_at);
	if (chunks < 2 || tables < 2 || tables == TABLES)
		return -ENOMEM;

	old = (void *)entry[0];
	entry[0] = (u32)trap;
	barrier_all();
	mark(1);
	line(HALF, 1);
	wait_ms(FOCUS_MS);
	for (u32 i = 0; i < REGIONS; i++)
		region[i].on = 1;
	find_tables();
	protect(READ_ONLY);
	before = next;
	mark(2);
	wait_ms(200);
	mark(3);
	line(FULL, 1);
	wait_ms(PRESS_MS);
	line(FULL, 0);
	line(HALF, 0);
	mark(4);
#ifdef REHEARSAL
	{
		u32 (*volatile test)(u32) = trace_test, moved = test(0xf3700000);	/* a direct call cannot switch to Thumb in this kernel */

		printk("a5100-trace: test moved by %u, wants 44\n", moved);
		asm volatile("str pc, [%0]\n str %1, [%0, #4]" : : "r"(0xf3700060), "r"(0x99) : "memory");	/* decode() does not know the first */
	}
#endif
	wait_ms(AFTER_MS);
	mark(5);
	count = tables;
	for (u32 i = 0; i < REGIONS; i++)
		if (!region[i].on) {
			printk("a5100-trace: section %08x was opened early\n", region[i].at);
			bad++;
		}
	for (u32 i = 0; i < REGIONS; i++)
		region[i].on = 0;
	protect(0);
	for (u32 k = 0; k < 2; k++) {		/* processes that started meanwhile */
		msleep(20);
		find_tables();
		protect(0);
	}
	printk("a5100-trace: DONE, %u records of %u, first %u, %u bytes each, %u in a chunk, %u then %u tables, unknown %u at %08x pc %08x, late %u, opened early %u\n",
	       next, chunks * PER_CHUNK, before, WORDS * 4, PER_CHUNK, count, tables, odd, odd_at, odd_pc, late, bad);
	for (u32 i = 0; i < chunks; i++)
		printk("a5100-trace: chunk %u at %08x\n", i, (u32)chunk[i] + LINEAR);
	count = next < chunks * PER_CHUNK ? next : chunks * PER_CHUNK;
	for (u32 n = 0; n < count && comm_at; n++) {
		u32 task = chunk[n / PER_CHUNK][n % PER_CHUNK * WORDS + 5] & ~7u, k;

		for (k = 0; k < tasks && seen[k] != task; k++)
			;
		if (k < tasks || k == 48 || task < 0x40000000u || task >= RAM_END)
			continue;
		seen[tasks++] = task;
		printk("a5100-trace: task %08x %.15s\n", task, (const char *)(task + comm_at));
	}
	return 0;				/* stays loaded: a processor may still hold an old entry */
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
struct module_record __this_module = { .name = "a5100_trace", .init = init_module };
