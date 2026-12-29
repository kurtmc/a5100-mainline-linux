/*
 * memcpy, memmove and memset for Android's C library on a Cortex-A5 without NEON. The library brings versions for many processors, but all of them use NEON. tools/neon_patch_image.py puts
 * these into the library, see tools/android_memory.py. Test: tools/android_memory.py test
 *
 * Reading ahead by 128 bytes makes copying 8 MB nearly twice as fast here (13.8 ms instead of 24.8). The same for the target makes it slower.
 */
#include <stddef.h>
#include <stdint.h>

#define ASM __attribute__((naked, noinline, used))

ASM void *a5_memcpy(void *to, const void *from, size_t n)
{
	asm("	push	{r0, lr}\n"
	    "	cmp	r2, #16\n"
	    "	blo	9f\n"
	    /* one word wherever the target is, then go on at the next multiple of 4 of the target */
	    "	ldr	r3, [r1]\n"
	    "	and	r12, r0, #3\n"
	    "	rsb	r12, r12, #4\n"
	    "	str	r3, [r0]\n"
	    "	add	r1, r1, r12\n"
	    "	add	r0, r0, r12\n"
	    "	sub	r2, r2, r12\n"
	    "	push	{r4-r10}\n"
	    "	tst	r1, #3\n"
	    "	bne	5f\n"
	    "	subs	r2, r2, #32\n"
	    "	blo	3f\n"
	    "2:	pld	[r1, #128]\n"
	    "	ldmia	r1!, {r3-r10}\n"
	    "	subs	r2, r2, #32\n"
	    "	stmia	r0!, {r3-r10}\n"
	    "	bhs	2b\n"
	    "3:	tst	r2, #16\n"
	    "	ldmiane	r1!, {r3-r6}\n"
	    "	stmiane	r0!, {r3-r6}\n"
	    "	tst	r2, #8\n"
	    "	ldmiane	r1!, {r3-r4}\n"
	    "	stmiane	r0!, {r3-r4}\n"
	    "4:	tst	r2, #4\n"
	    "	ldrne	r3, [r1], #4\n"
	    "	strne	r3, [r0], #4\n"
	    /* the last word may write some bytes for the second time */
	    "	ands	r2, r2, #3\n"
	    "	addne	r1, r1, r2\n"
	    "	addne	r0, r0, r2\n"
	    "	ldrne	r3, [r1, #-4]\n"
	    "	strne	r3, [r0, #-4]\n"
	    "	pop	{r4-r10}\n"
	    "	pop	{r0, pc}\n"
	    /* ldm needs a multiple of 4, ldr does not */
	    "5:	subs	r2, r2, #32\n"
	    "	blo	7f\n"
	    "6:	pld	[r1, #128]\n"
	    "	ldr	r3, [r1], #4\n"
	    "	ldr	r4, [r1], #4\n"
	    "	ldr	r5, [r1], #4\n"
	    "	ldr	r6, [r1], #4\n"
	    "	ldr	r7, [r1], #4\n"
	    "	ldr	r8, [r1], #4\n"
	    "	ldr	r9, [r1], #4\n"
	    "	ldr	r10, [r1], #4\n"
	    "	subs	r2, r2, #32\n"
	    "	stmia	r0!, {r3-r10}\n"
	    "	bhs	6b\n"
	    "7:	ands	r12, r2, #24\n"
	    "	beq	4b\n"
	    "8:	ldr	r3, [r1], #4\n"
	    "	ldr	r4, [r1], #4\n"
	    "	subs	r12, r12, #8\n"
	    "	stmia	r0!, {r3-r4}\n"
	    "	bne	8b\n"
	    "	b	4b\n"
	    /* less than 16 bytes */
	    "9:	tst	r2, #8\n"
	    "	ldrne	r3, [r1], #4\n"
	    "	ldrne	r12, [r1], #4\n"
	    "	strne	r3, [r0], #4\n"
	    "	strne	r12, [r0], #4\n"
	    "	tst	r2, #4\n"
	    "	ldrne	r3, [r1], #4\n"
	    "	strne	r3, [r0], #4\n"
	    "	tst	r2, #2\n"
	    "	ldrhne	r3, [r1], #2\n"
	    "	strhne	r3, [r0], #2\n"
	    "	tst	r2, #1\n"
	    "	ldrbne	r3, [r1]\n"
	    "	strbne	r3, [r0]\n"
	    "	pop	{r0, pc}\n");
}

ASM void *a5_memset(void *to, int c, size_t n)
{
	asm("	and	r1, r1, #255\n"
	    "	mov	r12, r0\n"
	    "	orr	r1, r1, r1, lsl #8\n"
	    "	cmp	r2, #16\n"
	    "	orr	r1, r1, r1, lsl #16\n"
	    "	blo	4f\n"
	    "	add	r3, r0, r2\n"	/* one word at each end, and between them whole words */
	    "	str	r1, [r12], #4\n"
	    "	str	r1, [r3, #-4]\n"
	    "	bic	r12, r12, #3\n"
	    "	bic	r3, r3, #3\n"
	    "	sub	r2, r3, r12\n"
	    "	push	{r4-r8, lr}\n"
	    "	mov	r3, r1\n"
	    "	mov	r4, r1\n"
	    "	mov	r5, r1\n"
	    "	subs	r2, r2, #32\n"
	    "	blo	2f\n"
	    "	mov	r6, r1\n"
	    "	mov	r7, r1\n"
	    "	mov	r8, r1\n"
	    "	mov	lr, r1\n"
	    "1:	subs	r2, r2, #32\n"
	    "	stmia	r12!, {r1, r3-r8, lr}\n"
	    "	bhs	1b\n"
	    "2:	tst	r2, #16\n"
	    "	stmiane	r12!, {r1, r3-r5}\n"
	    "	tst	r2, #8\n"
	    "	stmiane	r12!, {r1, r3}\n"
	    "	tst	r2, #4\n"
	    "	strne	r1, [r12]\n"
	    "	pop	{r4-r8, pc}\n"
	    "4:	tst	r2, #8\n"
	    "	strne	r1, [r12], #4\n"
	    "	strne	r1, [r12], #4\n"
	    "	tst	r2, #4\n"
	    "	strne	r1, [r12], #4\n"
	    "	tst	r2, #2\n"
	    "	strhne	r1, [r12], #2\n"
	    "	tst	r2, #1\n"
	    "	strbne	r1, [r12]\n"
	    "	bx	lr\n");
}

typedef uint32_t __attribute__((aligned(1), may_alias)) word;	/* anywhere */

void *a5_memmove(void *to, const void *from, size_t n)
{
	uint8_t *d = to;
	const uint8_t *s = from;

	if ((size_t)(d - s) >= n && (size_t)(s - d) >= 32)
		return a5_memcpy(to, from, n);
	if (d == s)
		return to;
	if (d < s) {
		if (s - d >= 4)
			for (; n >= 4; n -= 4, d += 4, s += 4) *(word *)d = *(const word *)s;
		while (n--) *d++ = *s++;
		return to;
	}
	/* from the end */
	d += n; s += n;
	if (d - s >= 32 && !((uintptr_t)d - (uintptr_t)s & 3)) {
		for (; (uintptr_t)d & 3; n--) *--d = *--s;
		for (; n >= 32; n -= 32)
			asm("pld [%1, #-128]\n ldmdb %1!, {r3-r8, r10, r12}\n stmdb %0!, {r3-r8, r10, r12}" : "+r"(d), "+r"(s) : : "r3", "r4", "r5", "r6", "r7", "r8", "r10", "r12", "memory");
	}
	if (d - s >= 4)
		for (; n >= 4; n -= 4) { d -= 4; s -= 4; *(word *)d = *(const word *)s; }
	while (n--) *--d = *--s;
	return to;
}
