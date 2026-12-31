/*
 * Starts the mainline kernel on the emulated camera without Sony's kernel before it (tools/keys_test.sh). The emulator loads this file to 0x81528000, because of the magic number in it.
 * Its cores 1 to 3 wait for an address at 0xc000500c + 4 * core. They get one where they wait again, as mainline/loader leaves them: at 0x80000100 + 4 * core.
 */
	.arch	armv7-a
	.arm
	.text
	.globl	_start
_start:
	b	start
	.org	0x24
	.word	0x016f2818
	.org	0x30
start:
	adr	r0, wait
	ldr	r1, =0xc0005100
	mov	r2, #64
1:	ldr	r3, [r0], #4
	str	r3, [r1], #4
	subs	r2, r2, #4
	bgt	1b
	mov	r3, #0
	ldr	r1, =0x80000100
	stmia	r1, {r3}
	str	r3, [r1, #4]
	str	r3, [r1, #8]
	str	r3, [r1, #12]
	ldr	r1, =0xc0005100
	ldr	r2, =0xc000500c
	str	r1, [r2, #4]
	str	r1, [r2, #8]
	str	r1, [r2, #12]
	dsb
	sev
	mov	r0, #0
	mvn	r1, #0
	ldr	r2, =DTB
	ldr	pc, =KERNEL
	.ltorg
	.align	2
wait:
	mrc	p15, 0, r0, c0, c0, 5
	and	r0, r0, #3
	mov	r1, #0x80000000
	add	r1, r1, #0x100
2:	wfe
	ldr	r2, [r1, r0, lsl #2]
	cmp	r2, #0
	beq	2b
	bx	r2
	.org	wait + 64
