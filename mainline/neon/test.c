// SPDX-License-Identifier: GPL-2.0
/* Compares neon.h with a processor that has NEON: test SEED COUNT. Random instructions run once for real and once through neon_exec(), or neon_often() if it knows them, from the same registers and memory. */
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <stdbool.h>
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64; typedef int32_t s32; typedef int64_t s64;
#include "float.h"
static int peek(u32 at, int size, u64 *x) { *x = 0; memcpy(x, (void *)(uintptr_t)at, size); return 0; }
static int poke(u32 at, int size, u64 x) { memcpy((void *)(uintptr_t)at, &x, size); return 0; }
#define NEON_READ(at, size, x) peek(at, size, x)
#define NEON_WRITE(at, size, x) poke(at, size, x)
#define NEON_VFP(b, text, s) (void)(b)	/* test_upper.c checks these */
#include "neon.h"
#include "often.h"

struct state { u64 d[32]; u32 r[16], fpscr; };	/* the code below knows the offsets */
static sigjmp_buf undefined;
static void on_sigill(int sig) { siglongjmp(undefined, sig); }

static u64 seed;
static u32 rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed >> 16; }
static u64 value(void)
{
	static const u32 special[] = { 0, 0x80000000, 0x3f800000, 0xbf800000, 0x7f800000, 0xff800000, 0x7fc00000, 0x7f7fffff, 0x00800000, 0x4f000000, 0xcf000000, 0x40000000, 0x7fffffff, 0xffffffff, 0x80008000, 0x7fff7fff, 0x80808080, 0x7f7f7f7f, 0x01010101, 0x3f000000 };
	u32 half[2];

	for (int k = 0; k < 2; k++)
		switch (rnd() % 6) {
		case 0: half[k] = special[rnd() % (sizeof special / 4)]; break;
		case 1: half[k] = rnd() & 0x000f000f; break;
		case 2: half[k] = (rnd() & 0x807fffff) | (100 + rnd() % 56) << 23; break;
		case 3: half[k] = rnd() & 0x070f070f; break;
		default: half[k] = rnd(); break;
		}
	return (u64)half[1] << 32 | half[0];
}

int main(int argc, char **argv)
{
	long count = argc > 2 ? atol(argv[2]) : 100000, real = 0, known = 0, quick = 0, bad = 0;
	u32 *code = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	static struct state start, hard, soft;
	static u8 memory[256] __attribute__((aligned(16))), before[256], after[256];
	struct sigaction act = { .sa_handler = on_sigill, .sa_flags = SA_NODEFER };
	int n = 0, at;
	u32 flag = getenv("NO_QC") ? 0 : 1u << 27;	/* a processor without NEON has no saturation flag */

	sigaction(SIGILL, &act, 0); sigaction(SIGBUS, &act, 0); sigaction(SIGSEGV, &act, 0);
	seed = argc > 1 ? strtoull(argv[1], 0, 0) * 0x9e3779b97f4a7c15ull + 1 : 1;
	code[n++] = 0xe92d5ff0;	/* push {r4-r12, lr} */
	code[n++] = 0xed2d8b10;	/* vpush {d8-d15} */
	code[n++] = 0xecb00b20;	/* vldmia r0!, {d0-d15} */
	code[n++] = 0xecf00b20;	/* vldmia r0!, {d16-d31} */
	code[n++] = 0xe5901040; code[n++] = 0xeee11a10;	/* ldr r1, [r0, #64]; vmsr fpscr, r1 */
	code[n++] = 0xe89000fc;	/* ldm r0, {r2-r7}: see below */
	at = n; code[n++] = 0;
	code[n++] = 0xe88000fc;	/* stm r0, {r2-r7} */
	code[n++] = 0xeef11a10; code[n++] = 0xe5801040;	/* vmrs r1, fpscr; str r1, [r0, #64] */
	code[n++] = 0xed600b20;	/* vstmdb r0!, {d16-d31} */
	code[n++] = 0xed200b20;	/* vstmdb r0!, {d0-d15} */
	code[n++] = 0xecbd8b10;	/* vpop {d8-d15} */
	code[n++] = 0xe8bd9ff0;	/* pop {r4-r12, pc} */

	for (long t = 0; t < count; t++) {
		u32 insn = rnd();
		struct neon_regs s = { soft.d, soft.r, &soft.fpscr };
		int rc, ill = 0, kind = rnd() % 8;

		if (argc > 3) insn = strtoul(argv[3], 0, 16);
		else if (kind < 2) do insn = 0xf2000000 | (rnd() & 0x1ffffff); while (!neon_often(&s, insn));	/* only what often.h knows: one in 40 */
		else if (kind < 5) insn = 0xf2000000 | (insn & 0x1ffffff);
		else if (kind < 7) insn = 0xf4000000 | (insn & 0xe0ffc0) | 2 << 16 | (rnd() & 0x30) | (rnd() % 3 == 0 ? 3 : rnd() % 2 ? 13 : 15);
		else insn = 0xee000b10 | (insn & 0xff00e0) | 4 << 12;
		if ((insn & 0xff000000) == 0xf4000000 && (insn & 0x30)) insn &= ~0x30;	/* the alignment is a promise, not checked here */
		if ((insn & 0xff800000) == 0xf4800000 && (insn & 0xc00) == 0xc00 && (insn & 0xc0) == 0xc0) insn |= rnd() & 0x10;
		for (int k = 0; k < 32; k++) start.d[k] = value();
		for (int k = 0; k < 256; k++) before[k] = rnd();
		/* r0 of the state is in the machine's r2, and so on */
		start.r[0] = (u32)(uintptr_t)memory + 64;	/* 16-byte aligned */ start.r[1] = rnd() % 64; for (int k = 2; k < 16; k++) start.r[k] = rnd();
		start.fpscr = 0;
		hard = start; memcpy(memory, before, 256);
		code[at] = insn; __builtin___clear_cache((char *)code, (char *)(code + n));
		if (!sigsetjmp(undefined, 1)) ((void (*)(struct state *))code)(&hard); else ill = 1;
		memcpy(after, memory, 256); memcpy(memory, before, 256);
		soft = start; { u32 r[16]; for (int k = 0; k < 16; k++) r[k] = k >= 2 && k < 8 ? start.r[k - 2] : 0;
			s.r = r; if (t & 1 && neon_often(&s, insn)) { rc = 0; quick++; } else rc = neon_exec(&s, insn);
			for (int k = 2; k < 8; k++) soft.r[k - 2] = r[k]; }
		if (!ill) real++;
		if (!rc) known++;
		if (ill && rc) continue;
		/* Lists of registers that go past d31 are unpredictable. */
		if (rc == NEON_UNKNOWN && (insn & 0xff000000) == 0xf4000000 && ((insn >> 18 & 16) | (insn >> 12 & 15)) > 24) { real--; continue; }
		hard.fpscr &= flag; soft.fpscr &= flag;
		/* VTRN, VUZP and VZIP of a register with itself have no defined result. */
		if ((insn & 0xffb30c10) == 0xf3b20000 && (insn >> 7 & 7) >= 1 && (insn >> 7 & 7) <= 3 && ((insn >> 18 & 16) | (insn >> 12 & 15)) == ((insn >> 1 & 16) | (insn & 15))) continue;
		/* Real NEON makes a result 0 if it was below the smallest normal number before rounding, neon.h if it is after. */
		for (int k = 0; k < 64; k++) if ((((u32 *)hard.d)[k] & 0x7fffffff) == 0 && (((u32 *)soft.d)[k] & 0x7fffffff) == 0x00800000) ((u32 *)soft.d)[k] = ((u32 *)hard.d)[k];
		if (!ill && !rc && !memcmp(&hard, &soft, sizeof hard) && !memcmp(after, memory, 256)) continue;
		if (bad++ < 12 || argc > 3) {
			printf("BAD %08x: %s, neon.h %s%s%s\n", insn, ill ? "undefined" : "runs", rc ? "does not know it" : "runs", !ill && !rc && memcmp(after, memory, 256) ? ", memory differs" : "", hard.fpscr != soft.fpscr ? ", saturation flag differs" : "");
			if (!ill && !rc) for (int k = 0; k < 32; k++) if (hard.d[k] != soft.d[k]) printf("  d%d was %016llx real %016llx neon.h %016llx (n %016llx m %016llx)\n", k, start.d[k], hard.d[k], soft.d[k], start.d[(insn >> 3 & 16) | (insn >> 16 & 15)], start.d[(insn >> 1 & 16) | (insn & 15)]);
			if (!ill && !rc) for (int k = 0; k < 6; k++) if (hard.r[k] != soft.r[k]) printf("  r%d was %08x real %08x neon.h %08x\n", k + 2, start.r[k], hard.r[k], soft.r[k]);
		}
		if (argc > 3) break;
	}
	printf("%ld instructions, %ld defined, %ld known, %ld BAD, %ld of them by often.h\n", count, real, known, bad, quick);
	return bad != 0;
}
