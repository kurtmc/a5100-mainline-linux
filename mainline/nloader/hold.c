// SPDX-License-Identifier: GPL-2.0-only
/* Test: does the picture survive when all of Sony's software stops for a moment? */
typedef unsigned int u32;
typedef unsigned char u8;

extern int printk(const char *fmt, ...);
extern void *__arm_ioremap(u32 phys, u32 size, u32 mtype);
extern int smp_call_function(void (*fn)(void *), void *arg, int wait);
extern void *memcpy(void *to, const void *from, u32 size);


#define ECANCELED	125

extern void __udelay(unsigned long usecs);

/* Stop every core for HOLD_MS with interrupts off, then let Sony's software go on. Shorter than its 500 ms watchdog. Writes nothing. */
static void hold(void *unused)
{
	u32 flags;

	asm volatile("mrs %0, cpsr\n cpsid if" : "=r"(flags) : : "memory");
	for (u32 i = 0; i < HOLD_MS; i++)
		__udelay(1000);
	asm volatile("msr cpsr_c, %0" : : "r"(flags) : "memory");
}

int init_module(void)
{
	printk("a5100-hold: %d ms\n", HOLD_MS);
	smp_call_function(hold, 0, 0);
	hold(0);
	printk("a5100-hold: over\n");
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
struct module_record __this_module = { .name = "a5100_hold", .init = init_module };
