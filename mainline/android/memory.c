/*
 * memcpy, memmove, memset, memcmp and memchr for Android's C library and linker on a Cortex-A5 without NEON, and the linker's hash of a name. The library brings versions for many processors, but all of them use NEON.
 * tools/neon_patch_image.py puts these into the library, see tools/android_memory.py. Test: tools/android_memory.py test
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

/* The three functions follow each other: the ones for compilers put their arguments in order and run on into memset. */
ASM void a5_memclr(void *to, size_t n)
{
	asm("	mov	r2, r1\n"
	    "	mov	r1, #0\n"
	    "	b	a5_memset\n");
}

ASM void a5_aeabi_memset(void *to, size_t n, int c)
{
	asm("	mov	r3, r1\n"
	    "	mov	r1, r2\n"
	    "	mov	r2, r3\n"
	    "	.globl	a5_memset\n"
	    "	.type	a5_memset, %function\n"
	    "a5_memset:\n"
	    "	and	r1, r1, #255\n"
	    "	mov	r12, r0\n"
	    "	orr	r1, r1, r1, lsl #8\n"
	    "	cmp	r2, #16\n"
	    "	orr	r1, r1, r1, lsl #16\n"
	    "	blo	4f\n"
	    "	add	r3, r0, r2\n"	/* two words at each end, and between them whole pairs of words */
	    "	str	r1, [r12], #4\n"
	    "	str	r1, [r3, #-4]\n"
	    "	str	r1, [r12], #4\n"
	    "	str	r1, [r3, #-8]\n"
	    "	bic	r12, r12, #7\n"
	    "	push	{r4-r8, lr}\n"
	    "	bic	lr, r3, #7\n"
	    "	mov	r3, r1\n"
	    "	mov	r4, r1\n"
	    "	mov	r5, r1\n"
	    "	cmp	r2, #96\n"
	    "	blo	5f\n"
	    "	tst	r12, #8\n"	/* whole lines of the cache */
	    "	stmiane	r12!, {r1, r3}\n"
	    "	tst	r12, #16\n"
	    "	stmiane	r12!, {r1, r3-r5}\n"
	    "5:	sub	r2, lr, r12\n"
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
	    "	bx	lr\n"
	    "	.size	a5_memset, . - a5_memset\n");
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

/* The library's memcmp uses NEON, and its memchr looks at one byte at a time. */
#define TWO_WORDS "	ldr	r3, [r0], #4\n	ldr	r12, [r1], #4\n	ldr	r4, [r0], #4\n	ldr	lr, [r1], #4\n	cmp	r3, r12\n	cmpeq	r4, lr\n	bne	6f\n"

ASM int a5_memcmp(const void *a, const void *b, size_t n)
{
	asm("	cmp	r2, #4\n"
	    "	blo	8f\n"
	    "	push	{r4, lr}\n"
	    "	subs	r2, r2, #32\n"
	    "	blo	2f\n"
	    "1:	pld	[r0, #96]\n"
	    "	pld	[r1, #96]\n"
	    TWO_WORDS TWO_WORDS TWO_WORDS TWO_WORDS
	    "	subs	r2, r2, #32\n"
	    "	bhs	1b\n"
	    "2:	add	r2, r2, #32\n"
	    "3:	subs	r2, r2, #4\n"
	    "	ble	4f\n"
	    "	ldr	r3, [r0], #4\n"
	    "	ldr	r12, [r1], #4\n"
	    "	cmp	r3, r12\n"
	    "	beq	3b\n"
	    "	b	7f\n"
	    "4:	ldr	r3, [r0, r2]\n"	/* the last word, partly for the second time */
	    "	ldr	r12, [r1, r2]\n"
	    "	cmp	r3, r12\n"
	    "	bne	7f\n"
	    "	mov	r0, #0\n"
	    "	pop	{r4, pc}\n"
	    "6:	cmp	r3, r12\n"
	    "	moveq	r3, r4\n"
	    "	moveq	r12, lr\n"
	    "7:	rev	r3, r3\n"	/* the first byte counts most */
	    "	rev	r12, r12\n"
	    "	cmp	r3, r12\n"
	    "	mov	r0, #1\n"
	    "	mvnlo	r0, #0\n"
	    "	pop	{r4, pc}\n"
	    "8:	subs	r2, r2, #1\n"
	    "	movlo	r0, #0\n"
	    "	bxlo	lr\n"
	    "	ldrb	r3, [r0], #1\n"
	    "	ldrb	r12, [r1], #1\n"
	    "	cmp	r3, r12\n"
	    "	beq	8b\n"
	    "	sub	r0, r3, r12\n"
	    "	bx	lr\n");
}

static inline uint32_t zeros(uint32_t w)	/* 1 in each byte that is 0, and 0 in the others */
{
	asm("uqsub8 %0, %1, %0" : "+r"(w) : "r"(0x01010101));
	return w;
}

/* Reads whole pairs of words, also around the ends. */
void *a5_memchr(const void *s, int c, size_t n)
{
	uintptr_t at = (uintptr_t)s, end = at + n < at ? UINTPTR_MAX : at + n;
	const uint32_t *p = (const uint32_t *)(at & ~7);
	uint32_t all = (c & 255) * 0x01010101u, u, v, before = ~(~0u << 8 * (at & 3));

	if (!n)
		return NULL;
	u = p[0] ^ all;
	v = p[1] ^ all;
	if (at & 4)
		u = ~0u, v |= before;
	else
		u |= before;
	while (!((u = zeros(u)) | (v = zeros(v)))) {
		p += 2;
		if ((uintptr_t)p >= end)
			return NULL;
		u = p[0] ^ all;
		v = p[1] ^ all;
	}
	at = (uintptr_t)p + (__builtin_ctz(u ? u : v) >> 3) + (u ? 0 : 4);
	return at < end ? (void *)at : NULL;
}

struct hash { uint32_t hash, length; };

/* The linker looks for every name with this: h * 33 + c for each byte, from 5381. Reads whole words, which never reach into the next page. */
struct hash a5_gnu_hash(const char *name)
{
	const uint8_t *s = (const uint8_t *)name;
	uint32_t h = 5381, w;

	for (; (uintptr_t)s & 3; s++) {
		if (!*s)
			goto end;
		h = h * 33 + *s;
	}
	for (; !zeros(w = *(const uint32_t *)s); s += 4) {
		h = h * 33 + (w & 255);
		h = h * 33 + (w >> 8 & 255);
		h = h * 33 + (w >> 16 & 255);
		h = h * 33 + (w >> 24);
	}
	for (; *s; s++)
		h = h * 33 + *s;
end:
	return (struct hash){ h, s - (const uint8_t *)name };
}
