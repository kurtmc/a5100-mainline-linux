/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copied into one page and entered by every core, identity mapped, interrupts off.
 * r0 = physical address of params, r1 = core number.
 * Cores 1 to 3 park. Core 0 cleans and disables the L2 cache, moves the kernel into place and starts it.
 */
#define P_SRC		0x00
#define P_DST		0x04
#define P_SIZE		0x08
#define P_PARK		0x0c
#define P_WDT_US	0x10
#define P_RELEASE	0x14
#define P_PARKED	0x18

#define PARK_MAILBOX	0x100
#define PARK_PRESENT	0x120

#define PL310		0xf8002000
#define WDT		0xf2402000
#define CPU_WDT		0xf8000620		/* one per core, all at this address */
#define MISC_RSTREQ_SET	0xf2915044

	.arch	armv7-a
	.arm
	.section .rodata
	.align	5
	.globl	stub_start, stub_end
stub_start:
	cpsid	if
	mov	r10, r0
	mov	r11, r1

	mrc	p15, 0, r0, c1, c0, 0
	bic	r0, r0, #0x1800			@ I cache, branch prediction
	bic	r0, r0, #0x0004			@ D cache
	mcr	p15, 0, r0, c1, c0, 0
	isb

	mov	r0, #0				@ clean and invalidate L1 by set and way
	mcr	p15, 2, r0, c0, c0, 0
	isb
	mrc	p15, 1, r1, c0, c0, 0
	and	r2, r1, #7
	add	r2, r2, #4
	ubfx	r3, r1, #3, #10
	ubfx	r4, r1, #13, #15
	clz	r5, r3
1:	mov	r6, r3
2:	lsl	r7, r6, r5
	orr	r7, r7, r4, lsl r2
	mcr	p15, 0, r7, c7, c14, 2
	subs	r6, r6, #1
	bge	2b
	subs	r4, r4, #1
	bge	1b
	clrex
	dsb

	mrc	p15, 0, r0, c1, c0, 1		@ leave the coherent group
	bic	r0, r0, #0x40
	mcr	p15, 0, r0, c1, c0, 1
	isb
	mrc	p15, 0, r0, c1, c0, 0		@ MMU off
	bic	r0, r0, #1
	mcr	p15, 0, r0, c1, c0, 0
	isb
	mov	r0, #0
	mcr	p15, 0, r0, c8, c7, 0
	mcr	p15, 0, r0, c7, c5, 0
	mcr	p15, 0, r0, c7, c5, 6
	dsb
	isb

	ldr	r9, =CPU_WDT			@ after a normal start Sony gives every core a 500 ms watchdog
	ldr	r1, =0x12345678			@ this pair of values switches it back to a plain timer
	str	r1, [r9, #0x14]
	ldr	r1, =0x87654321
	str	r1, [r9, #0x14]
	str	r0, [r9, #0x08]			@ and this stops it
	dsb

	cmp	r11, #0
	beq	boot_core

	add	r0, r10, #P_PARKED
	mov	r1, #1
	str	r1, [r0, r11, lsl #2]
	dsb
3:	ldr	r1, [r10, #P_RELEASE]
	cmp	r1, #0
	beq	3b
	ldr	r0, [r10, #P_PARK]
	bx	r0

boot_core:
	ldr	r9, =WDT			@ restart the camera if the new kernel hangs
	mov	r0, #0
	str	r0, [r9, #0x00]
	mov	r0, #0x11
	str	r0, [r9, #0x04]
	ldr	r0, =0x80000012
	str	r0, [r9, #0x00]
	ldr	r1, [r10, #P_WDT_US]
	str	r1, [r9, #0x08]
	orr	r0, r0, #0x1000
	str	r0, [r9, #0x00]
	dsb

	mov	r3, #0x4000000			@ wait for the other cores, or give up and restart
4:	ldr	r0, [r10, #(P_PARKED + 4)]
	ldr	r1, [r10, #(P_PARKED + 8)]
	ldr	r2, [r10, #(P_PARKED + 12)]
	and	r0, r0, r1
	ands	r0, r0, r2
	bne	5f
	subs	r3, r3, #1
	bne	4b
	ldr	r9, =MISC_RSTREQ_SET
	mov	r0, #0x11
	str	r0, [r9]
	dsb
	b	.

5:	ldr	r9, =PL310
	ldr	r0, [r9, #0x100]
	tst	r0, #1
	beq	7f
	ldr	r1, =0xffff
	ldr	r0, [r9, #0x104]
	tst	r0, #0x10000
	moveq	r1, #0xff
	str	r1, [r9, #0x7fc]
6:	ldr	r0, [r9, #0x7fc]
	tst	r0, r1
	bne	6b
	mov	r0, #0
	str	r0, [r9, #0x730]
8:	ldr	r1, [r9, #0x730]
	tst	r1, #1
	bne	8b
	str	r0, [r9, #0x100]
	dsb

7:	ldr	r0, [r10, #P_SRC]
	ldr	r1, [r10, #P_DST]
	ldr	r2, [r10, #P_SIZE]
	bl	copy
	adr	r0, park_start
	ldr	r1, [r10, #P_PARK]
	ldr	r2, =(park_end - park_start)
	bl	copy

	ldr	r8, [r10, #P_PARK]
	mov	r0, #0
	add	r1, r8, #PARK_MAILBOX
	add	r2, r8, #(PARK_PRESENT + 16)
9:	str	r0, [r1], #4
	cmp	r1, r2
	blo	9b
	dsb
	mov	r0, #1
	str	r0, [r10, #P_RELEASE]
	dsb
10:	ldr	r0, [r8, #(PARK_PRESENT + 4)]	@ this page is reused once the kernel starts
	ldr	r1, [r8, #(PARK_PRESENT + 8)]
	ldr	r2, [r8, #(PARK_PRESENT + 12)]
	and	r0, r0, r1
	ands	r0, r0, r2
	beq	10b

	ldr	lr, [r10, #P_DST]
	mov	r0, #0
	mvn	r1, #0
	mov	r2, #0
	mcr	p15, 0, r0, c7, c5, 0
	dsb
	isb
	bx	lr

copy:	ldr	r3, [r0], #4
	str	r3, [r1], #4
	subs	r2, r2, #4
	bgt	copy
	bx	lr

	/* Runs from the reserved park page. The kernel starts a core by writing its mailbox and sending an event. */
	.align	2
park_start:
	mrc	p15, 0, r0, c0, c0, 5
	and	r0, r0, #3
	sub	r1, pc, #16			@ park_start
	add	r2, r1, #PARK_PRESENT
	mov	r3, #1
	str	r3, [r2, r0, lsl #2]
	add	r1, r1, #PARK_MAILBOX
	dsb
11:	wfe
	ldr	r3, [r1, r0, lsl #2]
	cmp	r3, #0
	beq	11b
	bx	r3
park_end:
	.ltorg
	.align	5
stub_end:

	.section .note.GNU-stack, "", %progbits
