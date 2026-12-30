/*
 * Which registers does the result of a NEON instruction depend on? neon_translate.py asks this. mainline/neon/uses.cc says what neon_exec() looks at, which is more: it reads the target of every instruction.
 * Reads words in hexadecimal (ARM encoding, 0xf2 to 0xf4). For each it prints the doublewords whose value matters, and those that it changes only in part. It runs neon_exec() with random values, changes one
 * register, and looks at what comes out.
 * Build: gcc -O2 -w -Imainline/neon tools/neon_needs.c -lm -o build/neon/needs
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int32_t s32; typedef int64_t s64;
static u64 seed = 88172645463325252ull;
static u64 rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; return seed ^= seed << 17; }
static float number(u32 a) { float x; memcpy(&x, &a, 4); return x; }
static u32 pattern(float x) { u32 a; memcpy(&a, &x, 4); return a; }
static u32 whole(float x, int sign) { return x != x ? 0 : sign ? x >= 2147483648.f ? 0x7fffffff : x < -2147483648.f ? 0x80000000 : (u32)(s32)x : x >= 4294967296.f ? ~0u : x <= 0 ? 0 : (u32)x; }
#define nf_add(a, b) pattern(number(a) + number(b))
#define nf_sub(a, b) pattern(number(a) - number(b))
#define nf_mul(a, b) pattern(number(a) * number(b))
#define nf_fma(d, a, b) pattern(fmaf(number(a), number(b), number(d)))
#define nf_lt(a, b) (number(a) < number(b))
#define nf_le(a, b) (number(a) <= number(b))
#define nf_eq(a, b) (number(a) == number(b))
#define nf_from_int(a, sign, n) pattern(ldexpf((sign) ? (float)(s32)(a) : (float)(u32)(a), -(n)))
#define nf_to_int(a, sign, n) whole(ldexpf(number(a), n), sign)
static u8 memory[256], written[256];
#define NEON_READ(at, size, x) (*(x) = 0, memcpy(x, memory + ((at) & 127), size), 0)
#define NEON_WRITE(at, size, x) ({ u64 y = x; memcpy(written + ((at) & 127), &y, size); 0; })
#define NEON_VFP(b, text, s) (b[0] ^= b[1] + b[2])
#include "neon.h"

struct out { u64 d[32]; u32 r[16], qc; u8 m[256]; };
static struct out run(const struct out *in, u32 insn)
{
	struct out o = *in;
	struct neon_regs s = { o.d, o.r, &o.qc };

	memset(written, 0, sizeof written);
	neon_exec(&s, insn);
	memcpy(o.m, written, sizeof written);
	return o;
}
/* Numbers of all kinds: random bits, single precision numbers of a middle size, small and equal lanes. */
static u64 value(int kind)
{
	switch (kind & 3) {
	case 0: return rnd();
	case 1: return (u64)pattern((float)(s32)rnd() / 65536) << 32 | pattern((float)(s32)rnd() / 65536);
	case 2: return rnd() & 0x0f0f0f0f0f0f0f0full;
	default: return (rnd() & 0xff) * 0x0101010101010101ull;
	}
}

int main(void)
{
	u32 insn;

	while (scanf("%x", &insn) == 1) {
		u32 needs = 0, kept = 0;
		u64 through[32] = { 0 }, over[32] = { 0 };

		for (int t = 0; t < 48; t++) {
			struct out in = { 0 }, a, b;

			for (int k = 0; k < 32; k++) in.d[k] = value(t);
			for (int k = 0; k < 256; k++) memory[k] = rnd();
			for (int k = 0; k < 15; k++) in.r[k] = rnd() & 63;
			a = run(&in, insn);
			for (int k = 0; k < 32; k++) {
				struct out other = in;
				u64 change = value(t >> 2) ^ in.d[k];

				if (!change) change = 1;
				other.d[k] ^= change;
				b = run(&other, insn);
				if (a.d[k] == in.d[k] && b.d[k] == other.d[k]) b.d[k] = a.d[k];	/* not written, or not changed */
				else if ((a.d[k] ^ b.d[k]) && !((a.d[k] ^ b.d[k]) & ~change)) {	/* part of it went through? */
					u64 same = a.d[k] ^ b.d[k];

					if (!((a.d[k] ^ in.d[k]) & same)) { kept |= 1u << k; through[k] |= same; over[k] |= change & ~same; b.d[k] = a.d[k]; }
				}
				a.qc = b.qc = 0;
				if (memcmp(&a, &b, sizeof a)) needs |= 1u << k;
			}
		}
		for (int k = 0; k < 32; k++) if (through[k] & over[k]) needs |= 1u << k;	/* which part depends on the values, as with VBIT */
		printf("%08x %08x\n", needs, kept & ~needs);
	}
}
