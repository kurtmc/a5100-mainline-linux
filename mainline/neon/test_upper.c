// SPDX-License-Identifier: GPL-2.0
/* Checks VFP instructions on d16 to d31: test_upper SEED COUNT. Each runs once with low registers, which every VFP unit has, and once with the same values in upper ones, in ARM or Thumb code. */
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
typedef uint32_t u32; typedef uint64_t u64;
struct state { u64 d[32]; u32 r[6], fpscr, cpsr; };
static sigjmp_buf undefined;
static void on_signal(int sig) { siglongjmp(undefined, sig); }
static u64 seed;
static u32 rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed >> 16; }
static u32 *code;
static int at[2], entry[2];

/* A routine that loads the state at r0, runs one instruction and saves the state again, in ARM (0) or Thumb (1). */
static void build(void)
{
	static const u32 before[] = { 0xe92d5ff0, 0xed2d8b10, 0xecb00b20, 0xecf00b20, 0xe5901018, 0xeee11a10, 0xe89000fc }, after[] = { 0xe88000fc, 0xeef11a10, 0xe5801018, 0xed600b20, 0xed200b20, 0xecbd8b10, 0xe8bd9ff0 };
	int n = 0;

	for (int thumb = 0; thumb < 2; thumb++) {
		uint16_t *t;

		entry[thumb] = n;
		if (thumb) { code[n++] = 0xe28fc005; code[n++] = 0xe12fff1c; code[n++] = 0xe1a00000; }	/* add ip, pc, #5; bx ip: the push must keep ip, but nobody needs it */
		if (!thumb) {
			for (int k = 0; k < 7; k++) code[n++] = before[k];
			at[0] = n++;
			for (int k = 0; k < 7; k++) code[n++] = after[k];
			continue;
		}
		t = (uint16_t *)&code[n];
		for (int k = 0; k < 15; k++) {
			u32 i = k < 7 ? before[k] : k == 7 ? 0 : after[k - 8];

			if (i == 0xe5901018) i = 0xf8d01018;
			if (i == 0xe5801018) i = 0xf8c01018;
			if (k == 7) at[1] = n + k;
			t[2 * k] = i >> 16; t[2 * k + 1] = i;
		}
		n += 15;
	}
}
static int run(int thumb, u32 insn, struct state *s)
{
	if (thumb) { ((uint16_t *)&code[at[1]])[0] = insn >> 16; ((uint16_t *)&code[at[1]])[1] = insn; } else code[at[0]] = insn;
	__builtin___clear_cache((char *)code, (char *)code + 4096);
	int sig = sigsetjmp(undefined, 1);
	if (!sig) ((void (*)(struct state *))(code + entry[thumb]))(s);
	return sig;
}

int main(int argc, char **argv)
{
	static const u32 operations[] = {	/* d0, d1, d2 or s registers inside them */
		0xee010b02, 0xee010b42, 0xee110b02, 0xee110b42, 0xee210b02, 0xee210b42, 0xee310b02, 0xee310b42, 0xee810b02, 0xee910b02, 0xee910b42, 0xeea10b02, 0xeea10b42,
		0xeeb00b42, 0xeeb00bc2, 0xeeb10b42, 0xeeb10bc2, 0xeeb40b42, 0xeeb40bc2, 0xeeb50b40, 0xeeb50bc0, 0xeeb70bc2, 0xeeb70ac2, 0xeeb80b42, 0xeeb80bc2, 0xeebc0b42, 0xeebc0bc2, 0xeebd0b42, 0xeebd0bc2, 0xeeb60b08 };
	long count = argc > 2 ? atol(argv[2]) : 100000, bad = 0;
	static u64 memory[40], keep[40];
	struct sigaction act = { .sa_handler = on_signal, .sa_flags = SA_NODEFER };

	code = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	sigaction(SIGILL, &act, 0); sigaction(SIGSEGV, &act, 0); sigaction(SIGBUS, &act, 0);
	seed = argc > 1 ? strtoull(argv[1], 0, 0) * 0x9e3779b97f4a7c15ull + 1 : 1;
	build();
	for (long t = 0; t < count; t++) {
		int thumb = rnd() & 1, kind = rnd() % 4, sig, ok = 1;
		struct state a, b;
		u32 low, high;

		for (int k = 0; k < 32; k++) a.d[k] = rnd() % 3 ? (u64)((rnd() & 0x800fffff) | (1000 + rnd() % 60) << 20) << 32 | rnd() : (u64)rnd() << 32 | rnd();
		for (int k = 0; k < 40; k++) keep[k] = (u64)rnd() << 32 | rnd();
		a.fpscr = (rnd() & 3) << 22 | (rnd() & 3) << 24; a.r[0] = (u32)(uintptr_t)&memory[20]; for (int k = 1; k < 6; k++) a.r[k] = rnd();
		b = a;
		if (kind < 2) {
			u32 op = operations[rnd() % (sizeof operations / 4)];
			int d = 0, m = 0, dd = 16 + rnd() % 5, nn = 21 + rnd() % 5, mm = 26 + rnd() % 6, what = op >> 16 & 15, unary = (op & 0x00b00040) == 0x00b00040, constant = (op & 0x00b00040) == 0x00b00000;

			/* to single: the result is in s0; from single or an integer: the operand is in s4 */
			d = !(unary && (what == 12 || what == 13 || (what == 7 && (op & 0x100)))); m = !(unary && (what == 8 || (what == 7 && !(op & 0x100))));
			low = high = op;
			b.d[dd] = a.d[0]; b.d[nn] = a.d[1]; b.d[mm] = a.d[2];
			if (d) high = (high & ~0xf000) | (dd & 15) << 12 | 1 << 22;
			if (!unary && !constant) high = (high & ~0xf0000) | (nn & 15) << 16 | 1 << 7;
			if (m && !constant && what != 5) high = (high & ~0xf) | (mm & 15) | 1 << 5;
			if (m && !constant && what == 5 && !unary) high = (high & ~0xf) | (mm & 15) | 1 << 5;
			if (run(0, low, &a)) { printf("the low form %08x is undefined\n", low); return 2; }
			sig = run(thumb, high, &b);
			ok = !sig && a.fpscr == b.fpscr && a.d[0] == (d ? b.d[dd] : b.d[0]);
		} else if (kind == 2) {	/* one or several at [r2], with and without write back */
			static const u32 forms[] = { 0xed920b00, 0xed820b00, 0xed120b00, 0xed020b00, 0xec920b00, 0xec820b00, 0xecb20b00, 0xeca20b00, 0xed320b00, 0xed220b00 };
			int form = rnd() % 10, n = form < 4 ? rnd() % 16 : 1 + rnd() % 8, vd = 16 + rnd() % 8;

			low = forms[form] | n * 2; high = low | 1 << 22 | (vd & 15) << 12;
			for (int k = 0; k < 8; k++) b.d[vd + k] = a.d[k];
			memcpy(memory, keep, sizeof keep); if (run(0, low, &a)) return 3;
			{ u64 first[40]; memcpy(first, memory, sizeof first); memcpy(memory, keep, sizeof keep); sig = run(thumb, high, &b); ok = !sig && !memcmp(first, memory, sizeof first); }
			for (int k = 0; k < 8; k++) ok &= a.d[k] == b.d[vd + k];
			ok &= !memcmp(a.r, b.r, sizeof a.r);
		} else {	/* two core registers, or one and half of a doubleword */
			static const u32 forms[] = { 0xec454b12, 0xec554b12, 0xee024b10, 0xee124b10, 0xee224b10, 0xee324b10 };
			int form = rnd() % 6, r = 16 + rnd() % 16;

			low = forms[form]; b.d[r] = a.d[2];
			high = form < 2 ? (low & ~15u) | (r & 15) | 1 << 5 : (low & ~0xf0000u) | (r & 15) << 16 | 1 << 7;
			if (run(0, low, &a)) return 4;
			sig = run(thumb, high, &b);
			ok = !sig && a.d[2] == b.d[r] && !memcmp(a.r, b.r, sizeof a.r);
		}
		if (!ok && bad++ < 20) printf("BAD %s %08x (low form %08x): signal %d, status %08x %08x, d0 %016llx %016llx, d2 %016llx\n", thumb ? "Thumb" : "ARM", high, low, sig, a.fpscr, b.fpscr, a.d[0], b.d[0], a.d[2]);
	}
	printf("%ld upper register instructions, %ld BAD\n", count, bad);
	return bad != 0;
}
