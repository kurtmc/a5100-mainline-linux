/*
 * Division for a processor without a divide instruction (Cortex-A5): tools/android_divide.py puts these in the place of the ones that the compiler built into nearly every library of Android.
 * Those subtract bit by bit: 3 instructions per bit of the result with 32 bits, 18 with 64.
 *
 * Here a table gives the first 7 bits of 1/b, and two rounds of Newton's method make 24 of them: z becomes z + z * (2^32 - z * b) / 2^32. The result is never too big, and after a second step
 * with the rest at most 1 too small. tools/android_divide.py test proves that for all numbers.
 */
#include <stdint.h>

#define TABLE "	.byte	254, 252, 250, 248, 246, 244, 242, 240, 239, 237, 235, 234, 232, 230, 229, 227, 225, 224, 222, 221, 219, 218, 217, 215, 214, 212, 211, 210, 208, 207, 206, 204\n" \
	"	.byte	203, 202, 201, 199, 198, 197, 196, 195, 193, 192, 191, 190, 189, 188, 187, 186, 185, 184, 183, 182, 181, 180, 179, 178, 177, 176, 175, 174, 173, 172, 171, 170\n" \
	"	.byte	169, 168, 168, 167, 166, 165, 164, 163, 163, 162, 161, 160, 159, 159, 158, 157, 156, 156, 155, 154, 153, 153, 152, 151, 151, 150, 149, 148, 148, 147, 146, 146\n" \
	"	.byte	145, 144, 144, 143, 143, 142, 141, 141, 140, 140, 139, 138, 138, 137, 137, 136, 135, 135, 134, 134, 133, 133, 132, 132, 131, 131, 130, 130, 129, 129, 128, 128\n"	/* 2^15 / (129 + i) */

#ifdef __arm__
/* r2 = r0 / r1 and r0 = the rest, or on to 9 when r1 is 0. Uses r3 and r12. */
#define ROUND "	mul	r2, r12, r1\n	rsb	r2, r2, #0\n	umull	r3, r2, r12, r2\n	add	r12, r12, r2\n"
#define DIVIDE "	clz	r2, r1\n" \
	"	lsls	r3, r1, r2\n" \
	"	beq	9f\n" \
	"	adr	r12, 8f - 128\n" \
	"	ldrb	r12, [r12, r3, lsr #24]\n" \
	"	rsb	r2, r2, #31\n" \
	"	lsl	r12, r12, #24\n" \
	"	lsr	r12, r12, r2\n" \
	ROUND ROUND \
	"	umull	r3, r2, r0, r12\n" \
	"	mls	r0, r2, r1, r0\n" \
	"	umull	r3, r12, r0, r12\n" \
	"	mls	r0, r12, r1, r0\n" \
	"	add	r2, r2, r12\n" \
	"	cmp	r0, r1\n" \
	"	subhs	r0, r0, r1\n" \
	"	addhs	r2, r2, #1\n"

/* Also gives the rest, in r1. Without a divisor the result is 0, as before. */
__attribute__((naked, section(".udivsi3"))) uint32_t new_udivsi3(uint32_t a, uint32_t b)
{
	asm("	cmp	r0, r1\n"
	    "	movlo	r1, r0\n"
	    "	movlo	r0, #0\n"
	    "	bxlo	lr\n"
	    DIVIDE
	    "	mov	r1, r0\n"
	    "	mov	r0, r2\n"
	    "	bx	lr\n"
	    "9:	mov	r1, r0\n"
	    "	mov	r0, #0\n"
	    "	bx	lr\n"
	    "8:\n" TABLE);
}

__attribute__((naked, section(".udivmodsi4"))) uint32_t new_udivmodsi4(uint32_t a, uint32_t b, uint32_t *rest)
{
	asm("	push	{r2, lr}\n"
	    "	bl	new_uidivmod\n"
	    "	pop	{r2, lr}\n"
	    "	str	r1, [r2]\n"
	    "	bx	lr\n"
	    /* __aeabi_uidivmod jumps to here */
	    "	.globl	new_uidivmod\n"
	    "	.type	new_uidivmod, %function\n"
	    "new_uidivmod:\n"
	    "	cmp	r0, r1\n"
	    "	movlo	r1, r0\n"
	    "	movlo	r0, #0\n"
	    "	bxlo	lr\n"
	    DIVIDE
	    "	mov	r1, r0\n"
	    "	mov	r0, r2\n"
	    "	bx	lr\n"
	    "9:	mov	r1, r0\n"
	    "	mov	r0, #0\n"
	    "	bx	lr\n"
	    "8:\n" TABLE);
}

#endif
#define LONG __attribute__((section(".udivmoddi4")))

/* 2^63 / d for d with the top bit set, never too big. */
static inline uint32_t inverse(uint32_t d)
{
	uint32_t z;
#ifdef __arm__
	const uint8_t *table;
	asm("	adr	%0, 8f - 128\n" : "=r"(table));
#else	/* the test */
	extern const uint8_t table[];
#endif
	z = (uint32_t)table[d >> 24] << 24;
	for (int i = 0; i < 3; i++) {
		uint32_t rest = ~(uint32_t)((uint64_t)z * d >> 31);
		z += (uint64_t)z * rest >> 32;
	}
	return z;
}

/* (high, low) / d, where high < d, and what is left of low. */
LONG __attribute__((noinline)) static uint32_t step(uint32_t high, uint32_t *low, uint32_t d, uint32_t z)
{
	uint32_t q = (uint64_t)high * z >> 31;
	uint64_t rest = ((uint64_t)high << 32 | *low) - (uint64_t)q * d;
	while (rest >= d) {
		rest -= d;
		q++;
	}
	*low = rest;
	return q;
}

LONG uint64_t new_udivmoddi4(uint64_t a, uint64_t b, uint64_t *rest)
{
	uint32_t top = b >> 32, d, z, low, shift, high, q = 0;
	uint64_t left;

	if (a < b) {
		if (rest)
			*rest = a;
		return 0;
	}
	if (top) {	/* by the highest 32 bits of b, which gives at most 1 too much */
		shift = __builtin_clz(top);
		d = b << shift >> 32;
		low = a >> 1;
		q = step(a >> 33, &low, d, inverse(d)) >> (31 - shift);
		if (q)
			q--;
		left = a - q * b;
		if (left >= b) {
			left -= b;
			q++;
		}
		if (rest)
			*rest = left;
		return q;
	}
	d = b;
	if (!d)
		return 0;
	shift = __builtin_clz(d);
	d <<= shift;
	z = inverse(d);
	high = a >> 32;
	if (high >= (uint32_t)b) {
		low = a << shift >> 32;
		q = step(shift ? high >> (32 - shift) : 0, &low, d, z);
		high = low;
	} else
		high = a << shift >> 32;
	low = a << shift;
	left = (uint64_t)q << 32 | step(high, &low, d, z);
	if (rest)
		*rest = low >> shift;
	return left;
}

#ifdef __arm__
LONG __attribute__((naked, used)) static void table(void)
{
	asm("8:\n" TABLE);
}
#endif
