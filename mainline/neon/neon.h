/* SPDX-License-Identifier: GPL-2.0 */
/*
 * What the ARMv7 Advanced SIMD (NEON) instructions do, in plain C, for processors without them, such as the Cortex-A5 in the CXD90014.
 *
 * neon_exec() takes an instruction in its ARM encoding (neon_from_thumb() converts) and the registers. The same text is used in three places: the
 * kernel, which catches the missing instructions; the test, which compares it with a processor that has them; and the translator, where the compiler sees a
 * constant instruction and reduces neon_exec() to the few operations that are left.
 *
 * The including file provides NEON_READ(address, size, &u64) and NEON_WRITE(address, size, u64), which return nonzero if the memory cannot be reached, and the
 * operations on single precision numbers, which take and return their bits: nf_add, nf_sub, nf_mul, nf_fma, nf_lt, nf_le, nf_eq, nf_from_int, nf_to_int.
 * NEON_VFP(b, instruction, regs) runs a VFP instruction, given as text, on d0 to d2, which it loads from the array b, and stores d0 there again.
 */
#ifndef NEON_H
#define NEON_H

#define NEON_UNKNOWN (-1)
#define NEON_FAULT 1
#define NEON_INLINE static inline __attribute__((always_inline))
#define NEON_BITS(insn, high, low) ((insn) >> (low) & (0xffffffffu >> (31 - (high) + (low))))

#ifndef NEON_REGS
#define NEON_REGS
struct neon_regs {
	u64 *d;		/* 32 of them */
	u32 *r;		/* r0 to r14, and in r15 what an instruction reads there */
	u32 *qc;	/* FPSCR; its bit 27 is set when a result was saturated */
};
#endif

/* The ARM encoding of a 32-bit Thumb instruction (first halfword on top), or 0 if it does not belong to NEON or VFP. */
NEON_INLINE u32 neon_from_thumb(u32 insn)
{
	if ((insn & 0xef000000) == 0xef000000)
		return 0xf2000000 | (insn >> 28 & 1) << 24 | (insn & 0xffffff);
	if ((insn & 0xff100000) == 0xf9000000)
		return 0xf4000000 | (insn & 0xffffff);
	if ((insn & 0xfe000e00) == 0xec000a00 || (insn & 0xff000e00) == 0xee000a00)
		return insn;
	return 0;
}

/* Lanes. A vector is one or two doublewords in a buffer of its own, so that a result can overwrite its operands. */
struct neon_vec { u64 d[2]; };

NEON_INLINE u64 neon_mask(int bits) { return bits == 64 ? ~0ull : (1ull << bits) - 1; }
NEON_INLINE s64 neon_sext(u64 v, int bits) { return (s64)(v << (64 - bits)) >> (64 - bits); }
NEON_INLINE u64 neon_get(const struct neon_vec *v, int bits, int i) { int per = 64 / bits; return v->d[i / per] >> (i % per * bits) & neon_mask(bits); }
NEON_INLINE s64 neon_gets(const struct neon_vec *v, int bits, int i, int u) { u64 x = neon_get(v, bits, i); return u ? (s64)x : neon_sext(x, bits); }
NEON_INLINE void neon_set(struct neon_vec *v, int bits, int i, u64 x)
{
	int per = 64 / bits, at = i % per * bits;
	u64 m = neon_mask(bits) << at;

	v->d[i / per] = (v->d[i / per] & ~m) | (x << at & m);
}
NEON_INLINE u64 neon_splat(u64 x, int bits)
{
	x &= neon_mask(bits);
	if (bits <= 8) x |= x << 8;
	if (bits <= 16) x |= x << 16;
	if (bits <= 32) x |= x << 32;
	return x;
}

/* Saturation. The value is exact in 64 bits, except for 64-bit lanes, which have functions of their own below. */
NEON_INLINE u64 neon_sat(struct neon_regs *s, s64 v, int bits, int u)
{
	s64 max = u ? (s64)neon_mask(bits) : (s64)(neon_mask(bits) >> 1), min = u ? 0 : -max - 1;

	if (v > max || v < min) { *s->qc |= 1u << 27; v = v > max ? max : min; }
	return (u64)v & neon_mask(bits);
}
NEON_INLINE u64 neon_qadd64(struct neon_regs *s, u64 a, u64 b, int u, int sub)
{
	u64 r = sub ? a - b : a + b;

	if (u) {
		if (sub ? a < b : r < a) { *s->qc |= 1u << 27; r = sub ? 0 : ~0ull; }
	} else if ((sub ? (a ^ b) & (a ^ r) : ~(a ^ b) & (a ^ r)) >> 63) {
		*s->qc |= 1u << 27; r = (u64)((s64)a >> 63) ^ (~0ull >> 1);
	}
	return r;
}
NEON_INLINE u64 neon_qadd(struct neon_regs *s, u64 a, u64 b, int bits, int u, int sub)
{
	s64 x, y;

	if (bits == 64) return neon_qadd64(s, a, b, u, sub);
	x = u ? (s64)a : neon_sext(a, bits); y = u ? (s64)b : neon_sext(b, bits);
	return neon_sat(s, sub ? x - y : x + y, bits, u);
}

/* A shift by a signed amount, left if positive, with rounding and saturation. x holds the lane, sign or zero extended; out_u: the result saturates as unsigned. */
NEON_INLINE u64 neon_shift(struct neon_regs *s, s64 x, int n, int bits, int u, int round, int sat, int out_u)
{
	if (n < 0) {
		int by = -n;
		u64 half = 0;

		if (by > 64) return neon_mask(bits) & (u || round ? 0 : (u64)(x >> 63));
		if (round) half = (u64)x >> (by - 1) & 1;
		if (by == 64) x = u ? 0 : x >> 63; else x = u ? (s64)((u64)x >> by) : x >> by;
		x += half;
		if (!sat) return (u64)x & neon_mask(bits);
		if (out_u && !u && x < 0) { *s->qc |= 1u << 27; return 0; }
		return bits == 64 ? (u64)x : neon_sat(s, x, bits, out_u);
	}
	if (!sat) return n >= 64 ? 0 : (u64)x << n & neon_mask(bits);
	if (!x) return 0;
	if (out_u) {
		if (!u && x < 0) { *s->qc |= 1u << 27; return 0; }
		if (n >= bits || (u64)x > neon_mask(bits) >> n) { *s->qc |= 1u << 27; return neon_mask(bits); }
		return (u64)x << n;
	} else {
		s64 max = (s64)(neon_mask(bits) >> 1);

		if (n >= bits || x > max >> n || x < (-max - 1) >> n) { *s->qc |= 1u << 27; return (u64)(x < 0 ? -max - 1 : max) & neon_mask(bits); }
		return (u64)x << n & neon_mask(bits);
	}
}

/* Single precision numbers as NEON treats them: results that would be denormal are zero, and there is one NaN. NEON_FAST leaves this to the processor. */
#ifdef NEON_FAST
NEON_INLINE u32 nf_in(u32 a) { return a; }
#else
NEON_INLINE u32 nf_in(u32 a) { return a & 0x7f800000 ? a : a & 0x80000000; }
#endif
NEON_INLINE int nf_nan(u32 a) { return (a & 0x7fffffff) > 0x7f800000; }
NEON_INLINE u32 nf_out(u32 a) { return nf_nan(a) ? 0x7fc00000 : nf_in(a); }
NEON_INLINE u32 neon_fadd(u32 a, u32 b) { return nf_out(nf_add(nf_in(a), nf_in(b))); }
NEON_INLINE u32 neon_fsub(u32 a, u32 b) { return nf_out(nf_sub(nf_in(a), nf_in(b))); }
NEON_INLINE u32 neon_fmul(u32 a, u32 b) { return nf_out(nf_mul(nf_in(a), nf_in(b))); }
NEON_INLINE u32 neon_ffma(u32 d, u32 a, u32 b) { return nf_out(nf_fma(nf_in(d), nf_in(a), nf_in(b))); }
NEON_INLINE u32 neon_fmax(u32 a, u32 b, int min)
{
	a = nf_in(a); b = nf_in(b);
	if (nf_nan(a) || nf_nan(b)) return 0x7fc00000;
	if (!((a | b) << 1)) return min ? a | b : a & b;
	return nf_lt(a, b) == !min ? b : a;
}
NEON_INLINE u32 neon_fcmp(u32 a, u32 b, int how)	/* 0: ==, 1: >=, 2: > */
{
	a = nf_in(a); b = nf_in(b);
	return (how == 0 ? nf_eq(a, b) : how == 1 ? nf_le(b, a) : nf_lt(b, a)) ? 0xffffffff : 0;
}
NEON_INLINE int nf_inf_zero(u32 a, u32 b) { return (!(nf_in(a) << 1) && (b & 0x7fffffff) == 0x7f800000) || (!(nf_in(b) << 1) && (a & 0x7fffffff) == 0x7f800000); }

/* The architecture gives these two estimates exactly. */
NEON_INLINE u32 neon_recip_estimate(u32 a)	/* a: 9 bits, 256 to 511 for 0.5 to 1; result the same way for 1 to 2 */
{
	u32 b;

	a = a * 2 + 1; b = (1u << 19) / a;
	return (b + 1) / 2;
}
NEON_INLINE u32 neon_rsqrt_estimate(u32 a)	/* a: 128 to 511 for 0.25 to 1 */
{
	u32 b = 512;

	if (a < 256) a = a * 2 + 1; else a = (a >> 1 << 1 | 1) * 2;
	while (a * (b + 1) * (b + 1) < 1u << 28) b++;
	return (b + 1) / 2;
}
NEON_INLINE u32 neon_vrecpe_f(u32 a)
{
	u32 sign = a & 0x80000000, e = a >> 23 & 0xff;

	if (nf_nan(a)) return 0x7fc00000;
	if (!e) return sign | 0x7f800000;
	if (e >= 253) return sign;
	return sign | (253 - e) << 23 | (neon_recip_estimate(256 | (a >> 15 & 0xff)) & 0xff) << 15;
}
NEON_INLINE u32 neon_vrsqrte_f(u32 a)
{
	u32 e = a >> 23 & 0xff, m;

	if (nf_nan(a)) return 0x7fc00000;
	if (!e) return (a & 0x80000000) | 0x7f800000;
	if (a >> 31) return 0x7fc00000;
	if (e == 255) return 0;
	m = e & 1 ? 128 | (a >> 16 & 0x7f) : 256 | (a >> 15 & 0xff);
	return ((380 - e) / 2) << 23 | (neon_rsqrt_estimate(m) & 0xff) << 15;
}
NEON_INLINE u32 neon_half_to_single(u32 h)
{
	u32 sign = (h & 0x8000) << 16, e = h >> 10 & 31, m = h & 0x3ff;

	if (e == 31) return m ? 0x7fc00000 : sign | 0x7f800000;
	if (!e) {
		if (!m) return sign;
		for (e = 1; !(m & 0x400); e--) m <<= 1;
		m &= 0x3ff;
	}
	return sign | (e + 112) << 23 | m << 13;
}
NEON_INLINE u32 neon_single_to_half(u32 a)
{
	u32 sign = a >> 16 & 0x8000, m = (a & 0x7fffff) | 0x800000, rest;
	int e = (int)(a >> 23 & 0xff) - 112, by = 13;

	if (nf_nan(a)) return 0x7e00;
	if (!(nf_in(a) << 1)) return sign;
	if (e >= 31) return sign | 0x7c00;
	if (e < 1) { by += 1 - e; e = 1; if (by > 25) return sign; }
	rest = m & ((1u << by) - 1); m >>= by;
	if (rest > 1u << (by - 1) || (rest == 1u << (by - 1) && (m & 1))) m++;
	return sign | (m + ((u32)(e - 1) << 10));
}

/* Three registers of the same length. */
NEON_INLINE int neon_same(struct neon_regs *s, u32 i, struct neon_vec *d, const struct neon_vec *n, const struct neon_vec *m, int q)
{
	int u = i >> 24 & 1, size = i >> 20 & 3, bits = 8 << size, op = (i >> 7 & 30) | (i >> 4 & 1), e, k, lanes = (q ? 128 : 64) / bits;
	struct neon_vec r = *d;

	if (op == 3) {
		for (k = 0; k <= q; k++) {
			u64 a = n->d[k], b = m->d[k], o = d->d[k];

			switch (u << 2 | size) {
			case 0: r.d[k] = a & b; break;
			case 1: r.d[k] = a & ~b; break;
			case 2: r.d[k] = a | b; break;
			case 3: r.d[k] = a | ~b; break;
			case 4: r.d[k] = a ^ b; break;
			case 5: r.d[k] = (a & o) | (b & ~o); break;
			case 6: r.d[k] = (a & b) | (o & ~b); break;
			case 7: r.d[k] = (a & ~b) | (o & b); break;
			}
		}
		*d = r;
		return 0;
	}
	if (op >= 24) {
		if (op == 24 || (size & 1)) return NEON_UNKNOWN;
		if (op == 26 && u && !(size & 2)) {	/* VPADD.F32 */
			if (q) return NEON_UNKNOWN;
			neon_set(&r, 32, 0, neon_fadd(n->d[0], n->d[0] >> 32)); neon_set(&r, 32, 1, neon_fadd(m->d[0], m->d[0] >> 32));
			*d = r; return 0;
		}
		if (op == 30 && u) {	/* VPMAX.F32, VPMIN.F32 */
			if (q) return NEON_UNKNOWN;
			neon_set(&r, 32, 0, neon_fmax(n->d[0], n->d[0] >> 32, size >> 1)); neon_set(&r, 32, 1, neon_fmax(m->d[0], m->d[0] >> 32, size >> 1));
			*d = r; return 0;
		}
		for (e = 0; e < (q ? 4 : 2); e++) {
			u32 a = neon_get(n, 32, e), b = neon_get(m, 32, e), o = neon_get(d, 32, e), x;

			switch (op << 2 | u << 1 | size >> 1) {
			case 25 << 2: x = neon_ffma(o, a, b); break;
			case 25 << 2 | 1: x = neon_ffma(o, a ^ 0x80000000, b); break;
			case 26 << 2: x = neon_fadd(a, b); break;
			case 26 << 2 | 1: x = neon_fsub(a, b); break;
			case 26 << 2 | 3: x = neon_fsub(a, b) & 0x7fffffff; break;
			case 27 << 2: x = neon_fadd(o, neon_fmul(a, b)); break;
			case 27 << 2 | 1: x = neon_fsub(o, neon_fmul(a, b)); break;
			case 27 << 2 | 2: x = neon_fmul(a, b); break;
			case 28 << 2: x = neon_fcmp(a, b, 0); break;
			case 28 << 2 | 2: x = neon_fcmp(a, b, 1); break;
			case 28 << 2 | 3: x = neon_fcmp(a, b, 2); break;
			case 29 << 2 | 2: x = neon_fcmp(a & 0x7fffffff, b & 0x7fffffff, 1); break;
			case 29 << 2 | 3: x = neon_fcmp(a & 0x7fffffff, b & 0x7fffffff, 2); break;
			case 30 << 2: case 30 << 2 | 1: x = neon_fmax(a, b, size >> 1); break;
			case 31 << 2: x = nf_inf_zero(a, b) ? 0x40000000 : neon_fsub(0x40000000, neon_fmul(a, b)); break;
			case 31 << 2 | 1: x = nf_inf_zero(a, b) ? 0x3fc00000 : neon_fmul(neon_fsub(0x40400000, neon_fmul(a, b)), 0x3f000000); break;
			default: return NEON_UNKNOWN;
			}
			neon_set(&r, 32, e, x);
		}
		*d = r;
		return 0;
	}
	if (op == 20 || op == 21 || (op == 23 && !u)) {	/* VPMAX, VPMIN, VPADD */
		if (q || size == 3) return NEON_UNKNOWN;
		for (e = 0; e < lanes; e++) {
			const struct neon_vec *v = e < lanes / 2 ? n : m;
			int at = e % (lanes / 2) * 2;
			s64 a = neon_gets(v, bits, at, u), b = neon_gets(v, bits, at + 1, u);

			neon_set(&r, bits, e, op == 23 ? a + b : op == 20 ? (a > b ? a : b) : (a < b ? a : b));
		}
		*d = r;
		return 0;
	}
	if (size == 3 && op != 1 && op != 5 && (op < 8 || op > 11) && op != 16) return NEON_UNKNOWN;
	if ((op == 22 && (size == 0 || size == 3)) || (op == 19 && u && size)) return NEON_UNKNOWN;
	for (e = 0; e < lanes; e++) {
		s64 a = neon_gets(n, bits, e, u), b = neon_gets(m, bits, e, u);
		u64 o = neon_get(d, bits, e), x;

		switch (op) {
		case 0: x = (a + b) >> 1; break;
		case 1: x = neon_qadd(s, a, b, bits, u, 0); break;
		case 2: x = (a + b + 1) >> 1; break;
		case 4: x = (a - b) >> 1; break;
		case 5: x = neon_qadd(s, a, b, bits, u, 1); break;
		case 6: x = a > b ? ~0ull : 0; break;
		case 7: x = a >= b ? ~0ull : 0; break;
		case 8: case 9: case 10: case 11: x = neon_shift(s, b, (int)neon_sext(a, 8), bits, u, op >> 1 & 1, op & 1, u); break;
		case 12: x = a > b ? a : b; break;
		case 13: x = a < b ? a : b; break;
		case 14: x = a > b ? a - b : b - a; break;
		case 15: x = o + (a > b ? a - b : b - a); break;
		case 16: x = u ? a - b : a + b; break;
		case 17: x = u ? (a == b ? ~0ull : 0) : (a & b ? ~0ull : 0); break;
		case 18: x = u ? o - a * b : o + a * b; break;
		case 19:
			if (u) { int k2; for (x = 0, k2 = 0; k2 < 8; k2++) if (a >> k2 & 1) x ^= (u64)b << k2; } else x = a * b;
			break;
		case 22: a = neon_sext(a, bits); b = neon_sext(b, bits); x = neon_sat(s, (a * b * 2 + (u ? 1ll << (bits - 1) : 0)) >> bits, bits, 0); break;
		default: return NEON_UNKNOWN;
		}
		neon_set(&r, bits, e, x);
	}
	*d = r;
	return 0;
}

/* The saturating doubling long multiply. */
NEON_INLINE s64 neon_qdmull(struct neon_regs *s, s64 a, s64 b, int bits)
{
	if (bits == 16) return neon_sext(neon_sat(s, a * b * 2, 32, 0), 32);
	return a == -0x80000000ll && b == a ? (*s->qc |= 1u << 27, 0x7fffffffffffffffll) : a * b * 2;
}

/* Two doublewords (or one and a lane) into a quadword: the long multiplies. op: 0 VMULL, 1 VMLAL, 2 VMLSL, with 4: doubling and saturating. */
NEON_INLINE u64 neon_long(struct neon_regs *s, u64 o, s64 a, s64 b, int bits, int op)
{
	s64 x = op & 4 ? neon_qdmull(s, a, b, bits) : (s64)((u64)a * (u64)b);

	if (!(op & 3)) return x;
	if (op & 4) return neon_qadd(s, o, (u64)x & neon_mask(2 * bits), 2 * bits, 0, (op & 3) == 2);
	return (op & 3) == 1 ? o + x : o - x;
}

/* Everything with bit 25 set: data processing. */
NEON_INLINE int neon_data(struct neon_regs *s, u32 i)
{
	int u = i >> 24 & 1, q = i >> 6 & 1, e, k;
	int vd = (i >> 18 & 16) | (i >> 12 & 15), vn = (i >> 3 & 16) | (i >> 16 & 15), vm = (i >> 1 & 16) | (i & 15);
	struct neon_vec d, n, m, r;

#define LOAD(v, reg, quad) ((v).d[0] = s->d[reg], (v).d[1] = (quad) ? s->d[((reg) + 1) & 31] : 0)
#define STORE(reg, v, quad) do { s->d[reg] = (v).d[0]; if (quad) s->d[((reg) + 1) & 31] = (v).d[1]; } while (0)
	if (!(i >> 23 & 1)) {
		if (q && ((vd | vn | vm) & 1)) return NEON_UNKNOWN;
		LOAD(d, vd, q); LOAD(n, vn, q); LOAD(m, vm, q);
		e = neon_same(s, i, &d, &n, &m, q);
		if (!e) STORE(vd, d, q);
		return e;
	}
	if ((i & 0x380090) == 0x10) {	/* one register and a constant */
		int cmode = i >> 8 & 15, op = i >> 5 & 1;
		u64 c = (u64)(u << 7 | (i >> 12 & 0x70) | (i & 15)), v;

		if (q && (vd & 1)) return NEON_UNKNOWN;
		if (cmode < 8) v = neon_splat(c << (cmode >> 1) * 8, 32);
		else if (cmode < 12) v = neon_splat(c << (cmode >> 1 & 1) * 8, 16);
		else if (cmode < 14) v = neon_splat(cmode & 1 ? c << 16 | 0xffff : c << 8 | 0xff, 32);
		else if (cmode == 14 && !op) v = neon_splat(c, 8);
		else if (cmode == 14) { for (v = 0, k = 0; k < 8; k++) if (c >> k & 1) v |= 0xffull << k * 8; op = 0; }
		else if (!op) v = neon_splat((c & 0x80) << 24 | (c & 0x40 ? 0x3e000000 : 0x40000000) | (c & 0x3f) << 19, 32);
		else return NEON_UNKNOWN;
		if (op) v = ~v;
		for (k = 0; k <= q; k++)
			s->d[vd + k] = cmode < 12 && (cmode & 1) ? (op ? s->d[vd + k] & v : s->d[vd + k] | v) : v;
		return 0;
	}
	if (i >> 4 & 1) {	/* two registers and a shift amount */
		int op = i >> 8 & 15, imm = (i >> 1 & 64) | (i >> 16 & 63), bits = imm >= 64 ? 64 : imm >= 32 ? 32 : imm >= 16 ? 16 : 8, right = 2 * bits - imm, left = imm - bits;

		if (bits == 64) right = 128 - imm;
		if (op < 8) {
			if (q && ((vd | vm) & 1)) return NEON_UNKNOWN;
			LOAD(d, vd, q); LOAD(m, vm, q); r = d;
			for (e = 0; e < (q ? 128 : 64) / bits; e++) {
				u64 o = neon_get(&d, bits, e), x;
				s64 a = neon_gets(&m, bits, e, u);

				switch (op) {
				case 0: x = neon_shift(s, a, -right, bits, u, 0, 0, u); break;
				case 1: x = o + neon_shift(s, a, -right, bits, u, 0, 0, u); break;
				case 2: x = neon_shift(s, a, -right, bits, u, 1, 0, u); break;
				case 3: x = o + neon_shift(s, a, -right, bits, u, 1, 0, u); break;
				case 4: if (!u) return NEON_UNKNOWN;
					x = right == bits ? o : (o & ~(neon_mask(bits) >> right)) | ((u64)a & neon_mask(bits)) >> right; break;
				case 5: x = u ? (o & ~(neon_mask(bits) << left)) | (u64)a << left : (u64)a << left; break;
				case 6: if (!u) return NEON_UNKNOWN;
					x = neon_shift(s, neon_sext(a, bits), left, bits, 0, 0, 1, 1); break;
				default: x = neon_shift(s, a, left, bits, u, 0, 1, u); break;
				}
				neon_set(&r, bits, e, x);
			}
			STORE(vd, r, q);
			return 0;
		}
		if (op >= 14 && imm < 64) {	/* between numbers with a fixed point and single precision */
			int fraction = 64 - imm;

			if (imm < 32 || (q && ((vd | vm) & 1))) return NEON_UNKNOWN;
			LOAD(m, vm, q); r = m;
			for (e = 0; e < (q ? 4 : 2); e++) {
				u32 a = neon_get(&m, 32, e);

				neon_set(&r, 32, e, op & 1 ? nf_to_int(nf_in(a), !u, fraction) : nf_from_int(a, !u, fraction));
			}
			STORE(vd, r, q);
			return 0;
		}
		if (imm >= 64) return NEON_UNKNOWN;
		if (op == 10) {	/* VSHLL, VMOVL */
			if (q || (vd & 1) || bits == 64) return NEON_UNKNOWN;
			LOAD(m, vm, 0); r = m;
			for (e = 0; e < 64 / bits; e++) neon_set(&r, 2 * bits, e, (u64)neon_gets(&m, bits, e, u) << left);
			STORE(vd, r, 1);
			return 0;
		}
		if (op == 8 || op == 9) {	/* the narrowing shifts */
			if ((vm & 1) || bits == 64) return NEON_UNKNOWN;
			LOAD(m, vm, 1); r = m;
			for (e = 0; e < 64 / bits; e++) {
				int from_u = op == 9 && u, sat = op == 9 || u;
				s64 a = neon_gets(&m, 2 * bits, e, from_u);

				neon_set(&r, bits, e, neon_shift(s, a, -right, bits, from_u, q, sat, op == 8 || u));
			}
			STORE(vd, r, 0);
			return 0;
		}
		return NEON_UNKNOWN;
	}
	if ((i >> 20 & 3) != 3) {
		int size = i >> 20 & 3, bits = 8 << size, op = i >> 8 & 15, lanes = 64 / bits;

		if (!q) {	/* three registers of different lengths */
			if (op == 1 || op == 3) {	/* VADDW, VSUBW */
				if ((vd | vn) & 1) return NEON_UNKNOWN;
				LOAD(n, vn, 1); LOAD(m, vm, 0); r = n;
				for (e = 0; e < lanes; e++) {
					u64 a = neon_get(&n, 2 * bits, e), b = neon_gets(&m, bits, e, u);

					neon_set(&r, 2 * bits, e, op == 1 ? a + b : a - b);
				}
				STORE(vd, r, 1);
				return 0;
			}
			if (op == 4 || op == 6) {	/* VADDHN, VSUBHN and with rounding */
				if ((vn | vm) & 1) return NEON_UNKNOWN;
				LOAD(n, vn, 1); LOAD(m, vm, 1); r = n;
				for (e = 0; e < lanes; e++) {
					u64 a = neon_get(&n, 2 * bits, e), b = neon_get(&m, 2 * bits, e);

					neon_set(&r, bits, e, ((op == 4 ? a + b : a - b) + (u ? 1ull << (bits - 1) : 0)) >> bits);
				}
				STORE(vd, r, 0);
				return 0;
			}
			if ((vd & 1) || op == 15) return NEON_UNKNOWN;
			LOAD(d, vd, 1); LOAD(n, vn, 0); LOAD(m, vm, 0); r = d;
			if (op == 14) {	/* VMULL.P8 */
				if (u || size) return NEON_UNKNOWN;
				for (e = 0; e < 8; e++) {
					u32 a = neon_get(&n, 8, e), b = neon_get(&m, 8, e), x = 0;

					for (k = 0; k < 8; k++) if (a >> k & 1) x ^= b << k;
					neon_set(&r, 16, e, x);
				}
				STORE(vd, r, 1);
				return 0;
			}
			if ((op == 9 || op == 11 || op == 13) && (u || !size)) return NEON_UNKNOWN;
			for (e = 0; e < lanes; e++) {
				s64 a = neon_gets(&n, bits, e, u), b = neon_gets(&m, bits, e, u);
				u64 o = neon_get(&d, 2 * bits, e), x, apart = a > b ? a - b : b - a;

				switch (op) {
				case 0: x = a + b; break;
				case 2: x = a - b; break;
				case 5: x = o + apart; break;
				case 7: x = apart; break;
				case 8: x = neon_long(s, o, a, b, bits, 1); break;
				case 9: x = neon_long(s, o, a, b, bits, 5); break;
				case 10: x = neon_long(s, o, a, b, bits, 2); break;
				case 11: x = neon_long(s, o, a, b, bits, 6); break;
				case 12: x = neon_long(s, o, a, b, bits, 0); break;
				case 13: x = neon_long(s, o, a, b, bits, 4); break;
				default: return NEON_UNKNOWN;
				}
				neon_set(&r, 2 * bits, e, x);
			}
			STORE(vd, r, 1);
			return 0;
		} else {	/* two registers and a lane */
			int index = size == 1 ? (i >> 4 & 2) | (i >> 3 & 1) : i >> 5 & 1, reg = size == 1 ? (int)(i & 7) : (int)(i & 15), wide = (op & 3) == 2 || (op & 3) == 3, quad = u;
			u64 raw;

			if (!size) return NEON_UNKNOWN;
			LOAD(m, reg, 0); raw = neon_get(&m, bits, index);
			if (op == 12 || op == 13) wide = 0;
			if (wide) {
				if ((vd & 1) || op == 14 || op == 15) return NEON_UNKNOWN;
				if ((op & 1) && u) return NEON_UNKNOWN;
				LOAD(d, vd, 1); LOAD(n, vn, 0); r = d;
				for (e = 0; e < lanes; e++) {
					s64 a = neon_gets(&n, bits, e, u), b = u ? (s64)raw : neon_sext(raw, bits);

					neon_set(&r, 2 * bits, e, neon_long(s, neon_get(&d, 2 * bits, e), a, b, bits, (op >> 2 == 0 ? 1 : op >> 2 == 1 ? 2 : 0) | (op & 1) << 2));
				}
				STORE(vd, r, 1);
				return 0;
			}
			if ((quad && ((vd | vn) & 1)) || op > 13 || ((op & 1) && op < 12 && size != 2)) return NEON_UNKNOWN;
			LOAD(d, vd, quad); LOAD(n, vn, quad); r = d;
			for (e = 0; e < (quad ? 2 : 1) * lanes; e++) {
				u64 a = neon_get(&n, bits, e), o = neon_get(&d, bits, e), x;

				switch (op) {
				case 0: x = o + a * raw; break;
				case 1: x = neon_fadd(o, neon_fmul(a, raw)); break;
				case 4: x = o - a * raw; break;
				case 5: x = neon_fsub(o, neon_fmul(a, raw)); break;
				case 8: x = a * raw; break;
				case 9: x = neon_fmul(a, raw); break;
				case 12: case 13: x = neon_sat(s, (neon_sext(a, bits) * neon_sext(raw, bits) * 2 + (op & 1 ? 1ll << (bits - 1) : 0)) >> bits, bits, 0); break;
				default: return NEON_UNKNOWN;
				}
				neon_set(&r, bits, e, x);
			}
			STORE(vd, r, quad);
			return 0;
		}
	}
	if (!u) {	/* VEXT */
		int at = i >> 8 & 15;
		u64 v[4];

		if ((q && ((vd | vn | vm) & 1)) || (!q && at > 7)) return NEON_UNKNOWN;
		v[0] = s->d[vn]; v[1] = q ? s->d[vn + 1] : s->d[vm]; v[2] = q ? s->d[vm] : 0; v[3] = q ? s->d[vm + 1] : 0;
		for (k = 0; k <= q; k++) r.d[k] = at & 7 ? v[k + at / 8] >> (at & 7) * 8 | v[k + at / 8 + 1] << (64 - (at & 7) * 8) : v[k + at / 8];
		STORE(vd, r, q);
		return 0;
	}
	if ((i >> 10 & 3) == 2) {	/* VTBL, VTBX */
		int len = (i >> 8 & 3) + 1;
		u64 x = 0, index = s->d[vm];

		if (vn + len > 32) return NEON_UNKNOWN;
		for (e = 0; e < 8; e++) {
			u32 at = index >> e * 8 & 0xff;

			x |= (at < (u32)len * 8 ? s->d[(vn + at / 8) & 31] >> at % 8 * 8 & 0xff : q ? s->d[vd] >> e * 8 & 0xff : 0) << e * 8;
		}
		s->d[vd] = x;
		return 0;
	}
	if ((i & 0xf80) == 0xc00) {	/* VDUP of a lane */
		int pick = i >> 16 & 15, bits = pick & 1 ? 8 : pick & 2 ? 16 : 32;

		if (!(pick & 7) || (q && (vd & 1))) return NEON_UNKNOWN;
		LOAD(m, vm, 0);
		r.d[0] = r.d[1] = neon_splat(neon_get(&m, bits, pick >> (bits == 8 ? 1 : bits == 16 ? 2 : 3)), bits);
		STORE(vd, r, q);
		return 0;
	}
	if (!(i >> 11 & 1)) {	/* two registers */
		int size = i >> 18 & 3, bits = 8 << size, group = i >> 16 & 3, op = i >> 7 & 15, lanes = (q ? 128 : 64) / bits;

		if (group == 2 && op >= 4 && op != 8) {	/* between lengths */
			if (op == 4 || op == 5) {	/* VMOVN, VQMOVUN, VQMOVN */
				int from_u = op == 5 && q, sat = op == 5 || q;

				if (size == 3 || (vm & 1)) return NEON_UNKNOWN;
				LOAD(m, vm, 1); r = m;
				for (e = 0; e < 64 / bits; e++) {
					u64 x = neon_get(&m, 2 * bits, e);

					if (from_u) x = x > neon_mask(bits) ? (*s->qc |= 1u << 27, neon_mask(bits)) : x;
					else if (sat) x = neon_sat(s, neon_sext(x, 2 * bits), bits, op == 4);
					neon_set(&r, bits, e, x);
				}
				STORE(vd, r, 0);
				return 0;
			}
			if (op == 6 && !q) {	/* VSHLL by the size of a lane */
				if (size == 3 || (vd & 1)) return NEON_UNKNOWN;
				LOAD(m, vm, 0); r = m;
				for (e = 0; e < 64 / bits; e++) neon_set(&r, 2 * bits, e, neon_get(&m, bits, e) << bits);
				STORE(vd, r, 1);
				return 0;
			}
			if (op == 12 && !q && size == 1 && !(vm & 1)) {
				LOAD(m, vm, 1); r = m;
				for (e = 0; e < 4; e++) neon_set(&r, 16, e, neon_single_to_half(neon_get(&m, 32, e)));
				STORE(vd, r, 0);
				return 0;
			}
			if (op == 14 && !q && size == 1 && !(vd & 1)) {
				LOAD(m, vm, 0); r = m;
				for (e = 0; e < 4; e++) neon_set(&r, 32, e, neon_half_to_single(neon_get(&m, 16, e)));
				STORE(vd, r, 1);
				return 0;
			}
			return NEON_UNKNOWN;
		}
		if (q && ((vd | vm) & 1)) return NEON_UNKNOWN;
		LOAD(d, vd, q); LOAD(m, vm, q); r = d;
		if (group == 0) {
			if (op < 3) {	/* VREV64, VREV32, VREV16 */
				int in = (64 >> op) / bits;

				if (in < 2) return NEON_UNKNOWN;
				for (e = 0; e < lanes; e++) neon_set(&r, bits, e ^ (in - 1), neon_get(&m, bits, e));
			} else if (op == 11) {
				if (size) return NEON_UNKNOWN;
				r.d[0] = ~m.d[0]; r.d[1] = ~m.d[1];
			} else if (op == 4 || op == 5 || op == 12 || op == 13) {	/* VPADDL, VPADAL */
				if (size == 3) return NEON_UNKNOWN;
				for (e = 0; e < lanes / 2; e++)
					neon_set(&r, 2 * bits, e, neon_gets(&m, bits, 2 * e, op & 1) + neon_gets(&m, bits, 2 * e + 1, op & 1) + (op & 8 ? neon_get(&d, 2 * bits, e) : 0));
			} else {
				if (size == 3 || (op == 10 && size) || op == 3 || op == 6 || op == 7) return NEON_UNKNOWN;
				for (e = 0; e < lanes; e++) {
					s64 a = neon_gets(&m, bits, e, 0);
					u64 x = a, count = 0;

					if (op == 8 || op == 9) {
						if (op == 8) x = a < 0 ? ~a : a;
						x &= neon_mask(bits); count = x ? __builtin_clz((u32)x) - (32 - bits) : bits; x = op == 8 ? count - 1 : count;
					} else if (op == 10) {
						for (x = 0, k = 0; k < 8; k++) x += a >> k & 1;
					} else {
						x = neon_sat(s, op == 14 ? (a < 0 ? -a : a) : -a, bits, 0);
					}
					neon_set(&r, bits, e, x);
				}
			}
			STORE(vd, r, q);
			return 0;
		}
		if (group == 1) {
			int f = op >> 3;

			op &= 7;
			if (size == 3 || op == 5 || (f && size != 2)) return NEON_UNKNOWN;
			for (e = 0; e < lanes; e++) {
				s64 a = neon_gets(&m, bits, e, 0);
				u64 x;

				switch (op) {
				case 0: x = f ? neon_fcmp(a, 0, 2) : a > 0 ? ~0ull : 0; break;
				case 1: x = f ? neon_fcmp(a, 0, 1) : a >= 0 ? ~0ull : 0; break;
				case 2: x = f ? neon_fcmp(a, 0, 0) : a == 0 ? ~0ull : 0; break;
				case 3: x = f ? neon_fcmp(0, a, 1) : a <= 0 ? ~0ull : 0; break;
				case 4: x = f ? neon_fcmp(0, a, 2) : a < 0 ? ~0ull : 0; break;
				case 6: x = f ? a & 0x7fffffff : a < 0 ? -a : a; break;
				default: x = f ? (u64)a ^ 0x80000000 : -a; break;
				}
				neon_set(&r, bits, e, x);
			}
			STORE(vd, r, q);
			return 0;
		}
		if (group == 2) {
			struct neon_vec r2 = m;

			if (op == 0) {
				if (size) return NEON_UNKNOWN;
				STORE(vd, m, q); STORE(vm, d, q);
				return 0;
			}
			if (op > 3 || size == 3 || (op > 1 && size == 2 && !q)) return NEON_UNKNOWN;
			for (e = 0; e < lanes; e++) {
				if (op == 1) {	/* VTRN */
					if (e & 1) neon_set(&r, bits, e, neon_get(&m, bits, e - 1)); else neon_set(&r2, bits, e, neon_get(&d, bits, e + 1));
				} else {
					int from = op == 2 ? e * 2 : e / 2, from2 = op == 2 ? e * 2 + 1 : (e + lanes) / 2;

					if (op == 2) {	/* VUZP: the even lanes of m:d, then the odd ones */
						neon_set(&r, bits, e, from < lanes ? neon_get(&d, bits, from) : neon_get(&m, bits, from - lanes));
						neon_set(&r2, bits, e, from2 < lanes ? neon_get(&d, bits, from2) : neon_get(&m, bits, from2 - lanes));
					} else {	/* VZIP */
						neon_set(&r, bits, e, neon_get(e & 1 ? &m : &d, bits, from));
						neon_set(&r2, bits, e, neon_get(e & 1 ? &m : &d, bits, from2));
					}
				}
			}
			STORE(vd, r, q); STORE(vm, r2, q);
			return 0;
		}
		if (size != 2 || (op < 8 || (op & 4 ? 0 : op > 11))) return NEON_UNKNOWN;
		for (e = 0; e < lanes; e++) {
			u32 a = neon_get(&m, 32, e), x;

			switch (op) {
			case 8: x = a >> 31 ? 0x80000000 | neon_recip_estimate(a >> 23) << 23 : 0xffffffff; break;
			case 9: x = a >> 30 ? 0x80000000 | neon_rsqrt_estimate(a >> 23) << 23 : 0xffffffff; break;
			case 10: x = neon_vrecpe_f(a); break;
			case 11: x = neon_vrsqrte_f(a); break;
			case 12: case 13: x = nf_from_int(a, !(op & 1), 0); break;
			default: x = nf_to_int(nf_in(a), !(op & 1), 0); break;
			}
			neon_set(&r, 32, e, x);
		}
		STORE(vd, r, q);
		return 0;
	}
	return NEON_UNKNOWN;
#undef LOAD
#undef STORE
}

/* 1111 0100: loads and stores of whole structures or lanes. */
NEON_INLINE int neon_memory(struct neon_regs *s, u32 i)
{
	int load = i >> 21 & 1, rn = i >> 16 & 15, rm = i & 15, vd = (i >> 18 & 16) | (i >> 12 & 15), type = i >> 8 & 15, k, e, r, total;
	u32 at = s->r[rn];
	u64 x;

	if (i >> 20 & 1) return NEON_UNKNOWN;
	if (!(i >> 23 & 1)) {
		int size = i >> 6 & 3, bytes = 1 << size, regs, parts, step, rows;	/* parts: elements of a structure; step: between their registers */

		switch (type) {
		case 0: parts = 4; step = 1; rows = 1; break;
		case 1: parts = 4; step = 2; rows = 1; break;
		case 2: parts = 1; step = 1; rows = 4; break;
		case 3: parts = 2; step = 2; rows = 2; break;
		case 4: parts = 3; step = 1; rows = 1; break;
		case 5: parts = 3; step = 2; rows = 1; break;
		case 6: parts = 1; step = 1; rows = 3; break;
		case 7: parts = 1; step = 1; rows = 1; break;
		case 8: parts = 2; step = 1; rows = 1; break;
		case 9: parts = 2; step = 2; rows = 1; break;
		case 10: parts = 1; step = 1; rows = 2; break;
		default: return NEON_UNKNOWN;
		}
		regs = parts * rows; total = 8 * regs;
		if (size == 3 && parts > 1) return NEON_UNKNOWN;
		if (vd + (parts - 1) * step + rows > 32) return NEON_UNKNOWN;
		if (parts == 1) {	/* no reordering */
			for (r = 0; r < rows; r++, at += 8) {
				if (load) { if (NEON_READ(at, 8, &x)) return NEON_FAULT; s->d[vd + r] = x; }
				else if (NEON_WRITE(at, 8, s->d[vd + r])) return NEON_FAULT;
			}
		} else {
			u64 v[4] = { 0, 0, 0, 0 };

			for (r = 0; r < rows; r++) {
				if (!load) for (k = 0; k < parts; k++) v[k] = s->d[vd + r + k * step];
				else for (k = 0; k < parts; k++) v[k] = 0;
				for (e = 0; e < 8 / bytes; e++)
					for (k = 0; k < parts; k++, at += bytes) {
						if (load) { if (NEON_READ(at, bytes, &x)) return NEON_FAULT; v[k] |= x << e * bytes * 8; }
						else if (NEON_WRITE(at, bytes, v[k] >> e * bytes * 8 & neon_mask(bytes * 8))) return NEON_FAULT;
					}
				if (load) for (k = 0; k < parts; k++) s->d[vd + r + k * step] = v[k];
			}
		}
	} else {
		int size = i >> 10 & 3, parts = (i >> 8 & 3) + 1, step, index, bytes;
		u64 v[4];

		if (size == 3) {	/* one structure to all lanes */
			int wide = i >> 5 & 1;

			size = i >> 6 & 3;
			if (!load || (size == 3 && (parts != 4 || !(i >> 4 & 1)))) return NEON_UNKNOWN;
			if (size == 3) size = 2;
			bytes = 1 << size; step = parts == 1 ? 1 : wide + 1; total = parts * bytes;
			if (vd + (parts == 1 ? wide : (parts - 1) * step) > 31) return NEON_UNKNOWN;
			for (k = 0; k < parts; k++, at += bytes) { if (NEON_READ(at, bytes, &x)) return NEON_FAULT; v[k] = neon_splat(x, bytes * 8); }
			for (k = 0; k < parts; k++) s->d[vd + k * step] = v[k];
			if (parts == 1 && wide) s->d[vd + 1] = v[0];
		} else {
			bytes = 1 << size; index = i >> (5 + size) & (7 >> size); total = parts * bytes;
			step = size && (i >> (4 + size) & 1) ? 2 : 1;
			if (parts == 1) { if (size == 2 && (i >> 6 & 1)) return NEON_UNKNOWN; step = 1; }
			if (vd + (parts - 1) * step > 31) return NEON_UNKNOWN;
			for (k = 0; k < parts; k++, at += bytes) {
				if (load) { if (NEON_READ(at, bytes, &v[k])) return NEON_FAULT; }
				else if (NEON_WRITE(at, bytes, s->d[vd + k * step] >> index * bytes * 8 & neon_mask(bytes * 8))) return NEON_FAULT;
			}
			if (load)
				for (k = 0; k < parts; k++) {
					u64 m = neon_mask(bytes * 8) << index * bytes * 8;

					s->d[vd + k * step] = (s->d[vd + k * step] & ~m) | v[k] << index * bytes * 8;
				}
		}
	}
	if (rm == 13) s->r[rn] += total;
	else if (rm != 15) s->r[rn] += s->r[rm];
	return 0;
}

/* Moves between a core register and a lane, or all lanes. The VFP unit has the 32-bit ones, but not for the upper registers. */
NEON_INLINE int neon_transfer(struct neon_regs *s, u32 i)
{
	int rt = i >> 12 & 15, reg = (i >> 3 & 16) | (i >> 16 & 15), op1 = i >> 21 & 3, op2 = i >> 5 & 3, bits, index;
	u64 m;

	if ((i & 0x0f900f50) == 0x0e800b10) {	/* VDUP from a core register */
		int q = i >> 21 & 1, b = i >> 22 & 1, e = i >> 5 & 1;

		if ((b && e) || (q && (reg & 1))) return NEON_UNKNOWN;
		m = neon_splat(s->r[rt], b ? 8 : e ? 16 : 32); s->d[reg] = m;
		if (q) s->d[reg + 1] = m;
		return 0;
	}
	if ((i & 0x0f000f1f) != 0x0e000b10) return NEON_UNKNOWN;
	if (op1 & 2) { bits = 8; index = (op1 & 1) << 2 | op2; }
	else if (op2 & 1) { bits = 16; index = (op1 & 1) << 1 | op2 >> 1; }
	else if (!op2) { bits = 32; index = op1 & 1; }
	else return NEON_UNKNOWN;
	if (i >> 20 & 1) {
		u64 x = s->d[reg] >> index * bits & neon_mask(bits);

		if (bits == 32 && i >> 23 & 1) return NEON_UNKNOWN;
		s->r[rt] = i >> 23 & 1 ? (u32)x : (u32)neon_sext(x, bits);
	} else {
		if (i >> 23 & 1) return NEON_UNKNOWN;
		m = neon_mask(bits) << index * bits;
		s->d[reg] = (s->d[reg] & ~m) | ((u64)s->r[rt] << index * bits & m);
	}
	return 0;
}

/* A single precision register. */
NEON_INLINE u32 neon_single(struct neon_regs *s, int n) { u64 d = s->d[n >> 1]; return n & 1 ? d >> 32 : d; }
/* Two cases, because clang 23.1.7 for ARM loses the upper half of d & ~(0xffffffffull << at) with at = (n & 1) * 32. */
NEON_INLINE void neon_single_set(struct neon_regs *s, int n, u32 x)
{
	u64 d = s->d[n >> 1];

	s->d[n >> 1] = n & 1 ? (d & 0xffffffff) | (u64)x << 32 : (d >> 32 << 32) | x;
}

/* The VFP instructions with double precision registers, for processors that have only the first 16. */
NEON_INLINE int neon_vfp(struct neon_regs *s, u32 i)
{
	int vd = (i >> 18 & 16) | (i >> 12 & 15), vn = (i >> 3 & 16) | (i >> 16 & 15), vm = (i >> 1 & 16) | (i & 15), rt = i >> 12 & 15, rn = i >> 16 & 15, k, op;
	u64 b[3], x;

	if ((i & 0x0fe00fd0) == 0x0c400b10) {	/* two core registers and a doubleword */
		if (i >> 20 & 1) { x = s->d[vm]; s->r[rt] = (u32)x; s->r[rn] = (u32)(x >> 32); }
		else s->d[vm] = (u64)s->r[rn] << 32 | (u32)s->r[rt];
		return 0;
	}
	if ((i & 0x0e000f00) == 0x0c000b00) {	/* load and store, one or several */
		int count = (i & 0xff) / 2, load = i >> 20 & 1, p = i >> 24 & 1, up = i >> 23 & 1, w = i >> 21 & 1;
		u32 base = s->r[rn], at;

		if (p && !w) { at = up ? base + (i & 0xff) * 4 : base - (i & 0xff) * 4; count = 1; }
		else if (p == up) return NEON_UNKNOWN;
		else at = up ? base : base - (i & 0xff) * 4;
		if (vd + count > 32 || !count) return NEON_UNKNOWN;
		for (k = 0; k < count; k++, at += 8) {
			if (load) { if (NEON_READ(at, 8, &x)) return NEON_FAULT; s->d[vd + k] = x; }
			else if (NEON_WRITE(at, 8, s->d[vd + k])) return NEON_FAULT;
		}
		if (w) s->r[rn] = up ? base + (i & 0xff) * 4 : base - (i & 0xff) * 4;
		return 0;
	}
	if ((i & 0x0f000e10) != 0x0e000a00) return NEON_UNKNOWN;
	op = i >> 20 & 0xb;
	b[0] = b[1] = b[2] = 0;
	if (!(i >> 8 & 1)) {	/* only the conversion from single precision has a doubleword */
		if ((i & 0x0fbf0ed0) != 0x0eb70ac0) return NEON_UNKNOWN;
		b[2] = neon_single(s, (i & 15) << 1 | (i >> 5 & 1));
		NEON_VFP(b, "vcvt.f64.f32 d0, s4", s); s->d[vd] = b[0];
		return 0;
	}
	if (op == 0xb && !(i >> 6 & 1)) {	/* a constant */
		u32 c = (i >> 12 & 0xf0) | (i & 15);

		if (i & 0xa0) return NEON_UNKNOWN;
		s->d[vd] = (u64)((c & 0x80) << 24 | (c & 0x40 ? 0x3fc00000 : 0x40000000) | (c & 0x3f) << 16) << 32;
		return 0;
	}
	if (op == 0xb) {
		int what = i >> 16 & 15, more = i >> 7 & 1, single = (i >> 12 & 15) << 1 | (i >> 22 & 1);

		if (what == 0 || (what == 1 && !more)) { x = s->d[vm]; s->d[vd] = what ? x ^ 1ull << 63 : more ? x & ~(1ull << 63) : x; return 0; }
		if (what == 4 || what == 5) b[0] = s->d[vd];
		if (what == 8) b[2] = neon_single(s, (i & 15) << 1 | (i >> 5 & 1)); else if (what != 5) b[2] = s->d[vm];
		switch (what << 1 | more) {
		case 3: NEON_VFP(b, "vsqrt.f64 d0, d2", s); break;
		case 8: NEON_VFP(b, "vcmp.f64 d0, d2", s); return 0;
		case 9: NEON_VFP(b, "vcmpe.f64 d0, d2", s); return 0;
		case 10: if (i & 0x2f) return NEON_UNKNOWN; NEON_VFP(b, "vcmp.f64 d0, #0.0", s); return 0;
		case 11: if (i & 0x2f) return NEON_UNKNOWN; NEON_VFP(b, "vcmpe.f64 d0, #0.0", s); return 0;
		case 15: NEON_VFP(b, "vcvt.f32.f64 s0, d2", s); break;
		case 16: NEON_VFP(b, "vcvt.f64.u32 d0, s4", s); break;
		case 17: NEON_VFP(b, "vcvt.f64.s32 d0, s4", s); break;
		case 24: NEON_VFP(b, "vcvtr.u32.f64 s0, d2", s); break;
		case 25: NEON_VFP(b, "vcvt.u32.f64 s0, d2", s); break;
		case 26: NEON_VFP(b, "vcvtr.s32.f64 s0, d2", s); break;
		case 27: NEON_VFP(b, "vcvt.s32.f64 s0, d2", s); break;
		default: return NEON_UNKNOWN;
		}
		if (what == 7 || what >= 12) neon_single_set(s, single, (u32)b[0]); else s->d[vd] = b[0];
		return 0;
	}
	b[1] = s->d[vn]; b[2] = s->d[vm];
	switch (op << 1 | (i >> 6 & 1)) {
	case 0x00: b[0] = s->d[vd]; NEON_VFP(b, "vmla.f64 d0, d1, d2", s); break;
	case 0x01: b[0] = s->d[vd]; NEON_VFP(b, "vmls.f64 d0, d1, d2", s); break;
	case 0x02: b[0] = s->d[vd]; NEON_VFP(b, "vnmls.f64 d0, d1, d2", s); break;
	case 0x03: b[0] = s->d[vd]; NEON_VFP(b, "vnmla.f64 d0, d1, d2", s); break;
	case 0x04: NEON_VFP(b, "vmul.f64 d0, d1, d2", s); break;
	case 0x05: NEON_VFP(b, "vnmul.f64 d0, d1, d2", s); break;
	case 0x06: NEON_VFP(b, "vadd.f64 d0, d1, d2", s); break;
	case 0x07: NEON_VFP(b, "vsub.f64 d0, d1, d2", s); break;
	case 0x10: NEON_VFP(b, "vdiv.f64 d0, d1, d2", s); break;
	case 0x12: b[0] = s->d[vd]; NEON_VFP(b, "vfnms.f64 d0, d1, d2", s); break;
	case 0x13: b[0] = s->d[vd]; NEON_VFP(b, "vfnma.f64 d0, d1, d2", s); break;
	case 0x14: b[0] = s->d[vd]; NEON_VFP(b, "vfma.f64 d0, d1, d2", s); break;
	case 0x15: b[0] = s->d[vd]; NEON_VFP(b, "vfms.f64 d0, d1, d2", s); break;
	default: return NEON_UNKNOWN;
	}
	s->d[vd] = b[0];
	return 0;
}

/* Is this instruction, in the ARM encoding, missing on a processor with VFPv4-D16 and without NEON? */
NEON_INLINE int neon_wants(u32 i)
{
	if ((i & 0xfe000000) == 0xf2000000 || (i & 0xff100000) == 0xf4000000) return 1;
	if (i >> 28 == 0xf) return 0;
	if ((i & 0x0f000f10) == 0x0e000b10) return (i & 0x00c00060) || (i & 0x80);	/* not a 32-bit lane, or an upper register */
	if ((i & 0x0fe00fd0) == 0x0c400b10) return (i & 0x20) != 0;
	if ((i & 0x0e000f00) == 0x0c000b00) return (i & 0x00400000) || ((i & 0x01200000) != 0x01000000 && (i >> 12 & 15) + (i & 0xff) / 2 > 16);
	if ((i & 0x0f000f10) == 0x0e000b00) return (i & 0x00400020) || ((i & 0x80) && (i & 0x00b00000) != 0x00b00000);
	return (i & 0x0fff0ed0) == 0x0ef70ac0;
}

/* Returns 0, NEON_UNKNOWN (no such instruction here) or NEON_FAULT (memory; nothing has changed but the memory already written). */
NEON_INLINE int neon_exec(struct neon_regs *s, u32 i)
{
	if ((i & 0xfe000000) == 0xf2000000) return neon_data(s, i);
	if ((i & 0xff000000) == 0xf4000000) return neon_memory(s, i);
	if ((i & 0x0f000f10) == 0x0e000b10) return neon_transfer(s, i);
	return neon_vfp(s, i);
}
#endif
