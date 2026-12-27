/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Does what Sony's boot loader leaves in place for the kernel: interrupt routing, and secondary cores waiting on ESRAM. */
	.arch	armv7-a
	.arm
	mrc	p15, 0, r0, c0, c0, 5
	ands	r0, r0, #3
	bne	secondary

	ldr	r1, =0xf8001000
	add	r2, r1, #0x400			@ priorities
	add	r3, r1, #0x800			@ targets
	ldr	r4, =0xa0a0a0a0
	ldr	r5, =0x01010101
	mov	r6, #32
1:	str	r4, [r2, r6]
	str	r5, [r3, r6]
	add	r6, r6, #4
	cmp	r6, #256
	blo	1b
	ldr	r5, =0x02010101			@ each core's own tick: interrupts 155, 156, 157
	str	r5, [r3, #0x98]
	ldr	r5, =0x01010804
	str	r5, [r3, #0x9c]
	ldr	pc, =0x80038000

secondary:
	ldr	r1, =0xc000500c
2:	wfe
	ldr	r2, [r1, r0, lsl #2]
	cmp	r2, #0
	beq	2b
	bx	r2
