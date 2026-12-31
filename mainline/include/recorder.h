/* SPDX-License-Identifier: GPL-2.0-only */
/* What the camera was doing when it stopped, see arch/arm/mach-cxd90014/recorder.c. Costs a test of one word where there is no recorder. */
#ifndef _LINUX_RECORDER_H
#define _LINUX_RECORDER_H

#include <linux/io.h>
#include <linux/smp.h>
#include <linux/types.h>

/* Also in tools/recorder.py */
enum recorder_kind {
	RECORDER_IRQ = 1,	/* number, where it interrupted */
	RECORDER_SWITCH,	/* to this thread, the first 4 letters of its name */
	RECORDER_CHIP,		/* kind of the step, its first address */
	RECORDER_CHIP_CLOCK,	/* 1 on, 0 off */
	RECORDER_CARD,		/* command, argument. end: error */
	RECORDER_FRONT,		/* what is said about the flash. end: result */
	RECORDER_I2C,		/* address of the chip. end: result */
	RECORDER_END = 0x80,	/* what this kind began has ended */
};

struct recorder_event { u32 when, what, a, b; };	/* what: running number << 16 | kind << 8 | processor */

#if defined(CONFIG_ARCH_CXD90014) && defined(CONFIG_TRACEPOINTS)
extern u32 __iomem *recorder_traps;		/* one word for each processor: where the program is whose instruction the kernel does, or 0 */
void recorder_note(unsigned int kind, u32 a, u32 b);
void recorder_asked(void);	/* writes down what everybody does, and restarts the camera */

static inline void recorder_trap(u32 pc)
{
	u32 __iomem *trap = READ_ONCE(recorder_traps);

	if (trap)
		writel_relaxed(pc, trap + raw_smp_processor_id());
}
#else
static inline void recorder_note(unsigned int kind, u32 a, u32 b) {}
static inline void recorder_asked(void) {}
static inline void recorder_trap(u32 pc) {}
#endif
#endif
