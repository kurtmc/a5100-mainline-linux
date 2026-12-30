// SPDX-License-Identifier: GPL-2.0
/* Checks what neon_quick() does with several moves of d16 to d31 in a row: values, literals behind the code, conditions, and an address that does not exist in the middle. In ARM and Thumb code. test_upper checks single ones. Ends with 1 if something is wrong. */
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
typedef uint64_t u64;

/* row: r0 = 4 values in, 6 out. literal: returns the value behind it. when(a, b, yes): b, or a if not yes. fault(good, bad): reads both, fault_NAME_at is the second read. */
#define CODE(mode, name) \
	".syntax unified\n.fpu neon-vfpv4\n." mode "\n.balign 8\n" \
	".type row_" name ",%function\nrow_" name ":\n push {r4-r7}\n ldrd r2, r3, [r0]\n ldrd r4, r5, [r0, #8]\n" \
	" vmov d16, r2, r3\n vmov d31, r4, r5\n vldr d20, [r0, #16]\n vldr d21, [r0, #24]\n vstr d31, [r1]\n vstr d16, [r1, #8]\n add r6, r1, #40\n vstr d21, [r6, #-16]\n vstr d20, [r6, #-8]\n" \
	" vmov r2, r3, d16\n vmov r4, r5, d31\n strd r2, r3, [r1, #40]\n strd r4, r5, [r1, #48]\n pop {r4-r7}\n bx lr\n" \
	".type literal_" name ",%function\nliteral_" name ":\n nop\n vldr d29, 1f\n vldr d30, 1f\n vmov r0, r1, d30\n bx lr\n.balign 8\n1: .word 0x89abcdef, 0x01234567\n" \
	".type when_" name ",%function\nwhen_" name ":\n vmov d18, r0, r1\n ldr r12, [sp]\n cmp r12, #0\n it ne\n vmovne d18, r2, r3\n vmov r0, r1, d18\n bx lr\n" \
	".type fault_" name ",%function\n.global fault_" name "_at\nfault_" name ":\n vldr d22, [r0]\nfault_" name "_at:\n vldr d23, [r1]\n vmov r0, r1, d22\n bx lr\n"
asm(CODE("arm", "arm") CODE("thumb", "thumb") ".arm\n");
#define USE(name) extern void row_##name(const u64 *, u64 *); extern u64 literal_##name(void), when_##name(u64, u64, int), fault_##name(const u64 *, const u64 *); extern char fault_##name##_at[];
USE(arm) USE(thumb)

static volatile uintptr_t where, what;
static void on_fault(int sig, siginfo_t *info, void *c)
{
	static u64 good = 0x1122334455667788;
	mcontext_t *m = &((ucontext_t *)c)->uc_mcontext;

	where = m->arm_pc; what = (uintptr_t)info->si_addr; m->arm_r1 = (uintptr_t)&good;	/* and again, with an address that exists */
}
static int bad;
static void same(const char *mode, const char *test, u64 got, u64 want) { if (got != want) { printf("BAD %s %s: %016llx, not %016llx\n", mode, test, (unsigned long long)got, (unsigned long long)want); bad++; } }

static void all(const char *mode, void (*row)(const u64 *, u64 *), u64 (*literal)(void), u64 (*when)(u64, u64, int), u64 (*fault)(const u64 *, const u64 *), char *at, const u64 *gone)
{
	u64 in[4] = { 0x0123456789abcdef, 0xfedcba9876543210, 0x8000000000000001, 0x7ff0000000000001 }, out[7] = { 0 };	/* the last one: a float that is no number must come through as it is */

	row(in, out);
	same(mode, "row 0", out[0], in[1]); same(mode, "row 1", out[1], in[0]); same(mode, "row 3", out[3], in[3]); same(mode, "row 4", out[4], in[2]); same(mode, "row 5", out[5], in[0]); same(mode, "row 6", out[6], in[1]);
	same(mode, "literal", literal(), 0x0123456789abcdef);
	same(mode, "when yes", when(5, 7ull << 40, 1), 7ull << 40); same(mode, "when no", when(5ull << 33, 7, 0), 5ull << 33);
	where = what = 0;
	same(mode, "fault value", fault(in, gone), in[0]);
	same(mode, "fault pc", where, (uintptr_t)at); same(mode, "fault address", what, (uintptr_t)gone);
}

int main(void)
{
	struct sigaction act = { .sa_sigaction = on_fault, .sa_flags = SA_SIGINFO };
	u64 *gone = mmap(0, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	sigaction(SIGSEGV, &act, 0);
	for (int i = 0; i < 200; i++) {
		all("arm", row_arm, literal_arm, when_arm, fault_arm, fault_arm_at, gone);
		all("thumb", row_thumb, literal_thumb, when_thumb, fault_thumb, fault_thumb_at, gone);
	}
	printf("moves in a row: %d BAD\n", bad);
	return !!bad;
}
