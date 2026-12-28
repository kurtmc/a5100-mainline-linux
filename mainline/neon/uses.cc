// SPDX-License-Identifier: GPL-2.0
/* Which registers do instructions use? Reads words in hexadecimal, in the ARM encoding. For each it prints: known or not, and masks of the doublewords read and written, the core
 * registers read and written, and whether it computes with floating point numbers (1) or in the VFP unit (2), whether it reaches memory, and whether it compares floating point numbers. It runs neon_exec() with registers that take notes. */
#include <cstdint>
#include <cstdio>
#include <cstring>
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64; typedef int32_t s32; typedef int64_t s64;
static u32 pattern_r; static u64 pattern_d;
static u32 reads_d, writes_d, reads_r, writes_r; static int uses_float, uses_memory, compares;
struct Doubleword {
	int n;
	operator u64() const { reads_d |= 1u << n; return pattern_d; }
	Doubleword &operator=(u64) { writes_d |= 1u << n; return *this; }
	Doubleword &operator=(const Doubleword &o) { return *this = (u64)o; }
};
struct Core {
	int n;
	operator u32() const { reads_r |= 1u << n; return pattern_r; }
	Core &operator=(u32) { writes_r |= 1u << n; return *this; }
	Core &operator+=(u32) { reads_r |= 1u << n; writes_r |= 1u << n; return *this; }
};
struct Doublewords { Doubleword operator[](int n) const { return Doubleword{ n & 31 }; } };
struct Cores { Core operator[](int n) const { return Core{ n & 15 }; } };
#define NEON_REGS
struct neon_regs { Doublewords d; Cores r; u32 *qc; };
static u32 number(u32 a) { uses_float = 1; return a; }
#define nf_add(a, b) number(a)
#define nf_sub(a, b) number(a)
#define nf_mul(a, b) number(a)
#define nf_fma(d, a, b) number(a)
#define nf_lt(a, b) (compares = 1, number(a) & 1)
#define nf_le(a, b) (compares = 1, number(a) & 1)
#define nf_eq(a, b) (compares = 1, number(a) & 1)
#define nf_from_int(a, sign, fraction) number(a)
#define nf_to_int(a, sign, fraction) number(a)
#define NEON_READ(at, size, x) ((void)(at), uses_memory = 1, *(x) = 0, 0)
#define NEON_WRITE(at, size, x) ((void)(at), (void)(u64)(x), uses_memory = 1, 0)
#define NEON_VFP(b, text, s) ((void)number(0), uses_float = 2, b[0] = 0)
#include "neon.h"

int main()
{
	static const u64 patterns[] = { 0, 0x1810080018100800ull, 0x3f8000003f800000ull, ~0ull };
	u32 insn;

	while (scanf("%x", &insn) == 1) {
		int rc = 0;
		u32 qc = 0;

		reads_d = writes_d = reads_r = writes_r = uses_float = uses_memory = compares = 0;
		for (int k = 0; k < 4; k++) { neon_regs s = { {}, {}, &qc }; pattern_d = patterns[k]; pattern_r = 0; rc |= neon_exec(&s, insn); }
		printf("%d %08x %08x %04x %04x %d %d %d\n", rc == 0, reads_d, writes_d, reads_r, writes_r, uses_float, uses_memory, compares);
	}
}
