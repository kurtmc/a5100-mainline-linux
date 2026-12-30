// SPDX-License-Identifier: GPL-2.0
/* The frame for neon_translate_test.py: calls each generated run with random registers and memory and prints a checksum of what it leaves. */
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>
typedef uint32_t u32; typedef uint64_t u64;
struct state { u64 d[32]; u32 r[7], flags; } s;	/* r: r2 to r6, r12, FPSCR */
extern void (*const runs[])(void); extern const int run_count;
void call_run(struct state *, void (*)(void));
__asm__(".syntax unified\n.arm\n.fpu neon\n.global call_run\n.type call_run, %function\ncall_run:\n"
	"push {r4-r11, lr}\nvpush {d8-d15}\nsub sp, sp, #4\nmov r7, r0\nmov r8, r1\nmov r9, r0\nvldmia r9!, {d0-d15}\nvldmia r9!, {d16-d31}\nldr r1, [r9, #24]\nvmsr fpscr, r1\nldr r1, [r9, #28]\nmsr apsr_nzcvq, r1\nldm r9, {r2-r6, r12}\n"
	"blx r8\nstm r9, {r2-r6, r12}\nmrs r1, apsr\nstr r1, [r9, #28]\nvmrs r1, fpscr\nand r1, r1, #0xf0000000\nstr r1, [r9, #24]\nvstmia r7!, {d0-d15}\nvstmia r7!, {d16-d31}\nadd sp, sp, #4\nvpop {d8-d15}\npop {r4-r11, pc}\n");
static u64 seed = 88172645463325252ull;
static u32 rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed >> 16; }
static uint8_t memory[8192] __attribute__((aligned(64)));
static u64 home[16];

static void on_signal(int sig, siginfo_t *info, void *c) { printf("signal %d at %08lx\n", sig, ((ucontext_t *)c)->uc_mcontext.arm_pc); _exit(9); }

int main(int argc, char **argv)
{
	int rounds = argc > 1 ? atoi(argv[1]) : 3;

	struct sigaction act = { .sa_sigaction = on_signal, .sa_flags = SA_SIGINFO };

	setvbuf(stdout, 0, _IOLBF, 0); sigaction(SIGILL, &act, 0); sigaction(SIGSEGV, &act, 0); sigaction(SIGBUS, &act, 0);

	__asm__ volatile("mcr p15, 0, %0, c13, c0, 2" : : "r"(home));
	for (int n = 0; n < run_count; n++)
		for (int round = 0; round < rounds; round++) {
			u64 sum = 14695981039346656037ull;

			for (int k = 0; k < 64; k++) ((u32 *)s.d)[k] = rnd() % 3 ? rnd() : (rnd() & 0x807fffff) | (100 + rnd() % 56) << 23;
			for (int k = 0; k < 7; k++) s.r[k] = rnd();
			s.r[0] = (u32)(uintptr_t)memory + 4096 + rnd() % 4 * 4; s.r[1] = rnd() % 64; if (getenv("ODD")) s.r[0] += rnd() % 4; else s.r[1] &= ~3; s.flags = rnd() & 0xf8000000;
			s.r[6] = (rnd() & 0xf0000000) | 0x03000000;	/* FZ and DN: NEON always works like this; the translation uses the VFP unit as the program has set it */
			for (int k = 0; k < 2048; k++) ((u32 *)memory)[k] = rnd();
			call_run(&s, runs[n]);
			s.r[0] -= (u32)(uintptr_t)memory;
			for (size_t k = 0; k < sizeof s; k++) sum = (sum ^ ((uint8_t *)&s)[k]) * 1099511628211ull;
			for (int k = 0; k < 8192; k++) sum = (sum ^ memory[k]) * 1099511628211ull;
			printf("%d %d %016llx\n", n, round, (unsigned long long)sum);
			if (argc > 2 && atoi(argv[2]) == n) for (int k = 0; k < 32; k++) printf("  d%d %016llx\n", k, (unsigned long long)s.d[k]);
			if (argc > 2 && atoi(argv[2]) == n) for (int k = 0; k < 7; k++) printf("  %s %08x\n", (char *[]){ "r2", "r3", "r4", "r5", "r6", "r12", "fpscr" }[k], s.r[k]);
			if (argc > 2 && atoi(argv[2]) == n) printf("  flags %08x\n", s.flags);
		}
	return 0;
}
