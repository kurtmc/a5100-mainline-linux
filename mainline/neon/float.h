/* SPDX-License-Identifier: GPL-2.0 */
/* The single precision operations for neon.h in a user program, where the compiler may use the VFP unit. */
#ifndef NEON_FLOAT_H
#define NEON_FLOAT_H
static inline __attribute__((always_inline)) float nf_f(u32 a) { float f; __builtin_memcpy(&f, &a, 4); return f; }
static inline __attribute__((always_inline)) u32 nf_u(float f) { u32 a; __builtin_memcpy(&a, &f, 4); return a; }
#define nf_add(a, b) nf_u(nf_f(a) + nf_f(b))
#define nf_sub(a, b) nf_u(nf_f(a) - nf_f(b))
#define nf_mul(a, b) nf_u(nf_f(a) * nf_f(b))
#define nf_fma(d, a, b) nf_u(__builtin_fmaf(nf_f(a), nf_f(b), nf_f(d)))
#define nf_lt(a, b) (nf_f(a) < nf_f(b))
#define nf_le(a, b) (nf_f(a) <= nf_f(b))
#define nf_eq(a, b) (nf_f(a) == nf_f(b))
#define nf_scale(n) nf_f((u32)(127 + (n)) << 23)
#define nf_from_int(a, sign, fraction) nf_u(((sign) ? (float)(s32)(a) : (float)(u32)(a)) * nf_scale(-(fraction)))
/* These two instructions saturate and turn NaN into 0, which a conversion in C need not do. */
static inline __attribute__((always_inline)) u32 nf_to_int(u32 a, int sign, int fraction)
{
	float f = nf_f(a);

	if (fraction) f *= nf_scale(fraction);
	if (sign) __asm__("vcvt.s32.f32 %0, %0" : "+t"(f)); else __asm__("vcvt.u32.f32 %0, %0" : "+t"(f));
	return nf_u(f);
}
#endif
