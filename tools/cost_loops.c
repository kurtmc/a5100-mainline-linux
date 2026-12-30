/*
 * What single instructions cost on this processor, and what it costs when one waits for the other. The prices in cost.c come from here. Prints ns for each piece of code, the least of three tries. About 3 s, touches nothing but its own memory.
 * Build: tools/cost_loops.sh. The camera's 504 MHz are 1.98 ns a cycle.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }

static uint32_t place[64] __attribute__((aligned(64)));

/* 40 times the piece of code, so that the loop around it hardly counts, as a function of its own. r3 points to a word that holds its own address, 16 bytes further is a 1.0 (small whole numbers would be the odd case for
 * floats), r2 is 2, r4 is 1.0, 5 is a function that only returns, ip points to it */
#define T(name, code) do { \
	void (*f)(uint32_t *, uint32_t); \
	double best = 1e18; \
	__asm__ volatile(".pushsection .text.loops, \"ax\"\n .syntax unified\n .balign 8\n .type piece%=, %%function\n .thumb_func\n piece%=:\n push {r4, r5, r6, lr}\n mov r3, r0\n mov r6, r1\n mov r2, #2\n mov r1, #1\n mov r4, #0x3f800000\n" \
		" vmov s0, r4\n vmov s1, r4\n vmov s4, r4\n vmov.f64 d5, #1.0\n vmov.f64 d6, #1.0\n b 6f\n .balign 8\n 5: bx lr\n .balign 8\n 6: adr.w ip, 5b\n orr ip, ip, #1\n" \
		"1: .rept 40\n" code "\n .endr\n subs r6, r6, #1\n bne.w 1b\n 9: pop {r4, r5, r6, pc}\n .popsection\n movw %0, #:lower16:piece%=\n movt %0, #:upper16:piece%=" : "=r"(f)); \
	for (int k = 0; k < 3; k++) { \
		double t; \
		place[0] = (uint32_t)(uintptr_t)place; place[4] = 0x3f800000; place[8] = 0; \
		t = now(); f(place, 20000); t = (now() - t) / 20000 / 40; if (t < best) best = t; \
	} \
	printf("%-52s %7.2f\n", name, best); \
} while (0)

/* Reads in pages out of order: what the tables of pages cost. All of them are the same page of zeros, so the data itself is always in the first cache. The entries for 8 pages next to each other share a line of the table; with 32 KB between them each has its own */
static void pages(int n, int apart, const char *what)
{
	char *m = mmap(NULL, (size_t)n * apart, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	uint32_t *at = malloc(n * sizeof *at), x = 0;
	int rounds = n < 30000 ? 30000 / n : 1;
	double t, best = 1e18;

	if (m == MAP_FAILED || !at) { printf("%s: no memory\n", what); return; }
	for (int k = 0; k < n; k++) at[k] = (uint32_t)(uintptr_t)m + k * (uint32_t)apart + k * 7 % 128 * 32;
	for (int k = n - 1; k > 0; k--) { int j = rand() % (k + 1); uint32_t y = at[k]; at[k] = at[j]; at[j] = y; }
	for (int k = 0; k < 4; k++) {	/* the first round only makes the entries */
		t = now();
		for (int i = 0; i < rounds; i++) for (int j = 0; j < n; j++) x = *(volatile uint32_t *)(uintptr_t)(at[j] + x);
		t = (now() - t) / rounds / n;
		if (k && t < best) best = t;
	}
	printf("%-52s %7.2f\n", what, best);
	munmap(m, (size_t)n * apart); free(at);
}

/* A walk through lines out of order: as data, where each address comes from the line before, and as code, where each line has a jump to the next one */
static void walk(uint32_t *m, int kb, int code)
{
	int lines = kb * 32, *order = malloc(lines * sizeof *order), steps = lines < 50000 ? 200000 / lines * lines : lines;
	double t, best = 1e18;

	for (int k = 0; k < lines; k++) order[k] = k;
	for (int k = lines - 1; k > 0; k--) { int j = rand() % (k + 1), x = order[k]; order[k] = order[j]; order[j] = x; }
	for (int k = 0; k < lines; k++) {
		uint32_t *from = m + order[k] * 8, *to = m + order[(k + 1) % lines] * 8;
		if (!code) *from = (uint32_t)(uintptr_t)to;
		else if (k < lines - 1) *from = 0xea000000 | ((to - from - 2) & 0xffffff);	/* ARM: b to */
		else *from = 0xe12fff1e;	/* bx lr */
	}
	if (code) { __builtin___clear_cache((char *)m, (char *)m + kb * 1024); }
	for (int k = 0; k < 3; k++) {
		if (code) {
			t = now(); for (int i = 0; i < steps; i += lines) ((void (*)(void))(m + order[0] * 8))(); t = now() - t;
		} else {
			uint32_t p = (uint32_t)(uintptr_t)m; int n = steps / 8;
			t = now(); __asm__ volatile("1: .rept 8\n ldr %0, [%0]\n .endr\n subs %1, %1, #1\n bne 1b" : "+r"(p), "+r"(n) : : "cc"); t = now() - t;
		}
		if (t / steps < best) best = t / steps;
	}
	printf("%s, %5d KB out of order %*s %7.2f\n", code ? "a jump to another line" : "a read that needs the last", kb, code ? 9 : 5, "", best);
	free(order);
}

int main(void)
{
	T("two additions", "add r1, r2, #1\n add r5, r2, #1");
	T("two additions, one needs the other", "add r1, r1, #1\n add r1, r1, #1");
	T("addition, shifted in the next", "add r1, r1, #1\n add r1, r2, r1, lsl #2");
	T("multiplication, addition", "mul r1, r2, r2\n add r5, r2, #1");
	T("multiplication, addition that needs it", "mul r1, r1, r2\n add r1, r1, #1");
	T("load, addition", "ldr r1, [r3]\n add r5, r2, #1");
	T("load, addition that needs it", "ldr r1, [r3]\n add r5, r1, #1");
	T("load, store of the same", "ldr r1, [r3]\n str r1, [r3, #8]");
	T("load that needs the last", "ldr r3, [r3]");
	T("addition, load from there", "add r3, r3, #0\n ldr r1, [r3]");
	T("load of 2 (ldrd)", "ldrd r1, r5, [r3]");
	T("load of 4 (ldm)", "ldm r3, {r1, r4, r5, lr}");
	T("push and pop of 4", "push {r1, r4, r5, lr}\n pop {r1, r4, r5, lr}");
	T("store", "str r1, [r3, #8]");
	T("compare, branch not taken", "cmp r2, #0\n beq 9f");
	T("compare, addition, branch not taken", "cmp r2, #0\n add r5, r2, #1\n beq 9f");
	T("compare, branch taken", "cmp r2, #0\n bne 2f\n nop\n 2:");
	T("compare, addition, branch taken", "cmp r2, #0\n add r5, r2, #1\n bne 2f\n nop\n 2:");
	T("branch", "b 2f\n nop\n 2:");
	T("call and return", "bl 5b");
	T("call through a register and return", "blx ip");
	T("branch that goes one way or the other", "lsrs r1, r1, #1\n it cs\n eorcs r1, r1, #0xb4000000\n tst r1, #1\n beq 2f\n add r5, r2, #1\n 2:");
	T("the same without the branch", "lsrs r1, r1, #1\n it cs\n eorcs r1, r1, #0xb4000000\n tst r1, #1\n add r5, r2, #1");
	T("barrier (dmb ish)", "dmb ish");
	T("store, barrier", "str r1, [r3, #8]\n dmb ish");
	T("load, barrier", "ldr r1, [r3]\n dmb ish");
	T("add to a counter (ldrex, add, strex, cmp, branch)", "2: ldrex r1, [r3, #32]\n add r1, r1, #1\n strex r5, r1, [r3, #32]\n cmp r5, #0\n bne 2b");
	T("the same between two barriers", "dmb ish\n 2: ldrex r1, [r3, #32]\n add r1, r1, #1\n strex r5, r1, [r3, #32]\n cmp r5, #0\n bne 2b\n dmb ish");
	T("reading the thread's register", "mrc p15, 0, r1, c13, c0, 3");
	T("float: addition", "vadd.f32 s4, s0, s1");
	T("float: addition that needs the last", "vadd.f32 s4, s4, s1");
	T("float: multiplication that needs the last", "vmul.f32 s4, s4, s1");
	T("float: multiply and add to the last", "vmla.f32 s4, s0, s1");
	T("float: division that needs the last", "vdiv.f32 s4, s4, s1");
	T("float: compare, flags, branch not taken", "vcmp.f32 s0, s1\n vmrs APSR_nzcv, fpscr\n bne 9f");
	T("float: from r1, addition that needs it", "vmov s4, r4\n vadd.f32 s5, s4, s1");
	T("float: load, addition that needs it", "vldr s4, [r3, #16]\n vadd.f32 s5, s4, s1");
	T("float: addition, back to r1, addition", "vadd.f32 s4, s0, s1\n vmov r1, s4\n add r5, r1, #1");
	T("double: multiplication that needs the last", "vmul.f64 d6, d6, d5");
	{ double t = now(); for (int k = 0; k < 20000; k++) __asm__ volatile("mov r7, #20\n svc 0" : : : "r0", "r7"); printf("%-52s %7.2f\n", "system call that does nothing (getpid)", (now() - t) / 20000); }

	uint32_t *m = mmap(0, 4 << 20, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (m == MAP_FAILED) { puts("no memory that can be written and run"); return 1; }
	for (int code = 0; code < 2; code++) for (int kb = 16; kb <= 4096; kb *= 16) walk(m, kb, code);
	pages(8, 4096, "a read in another page, 8 pages");
	pages(100, 4096, "a read in another page, 100 pages");
	pages(2048, 4096, "a read in another page, 2048 pages");
	pages(32768, 32768, "a read in another page, 32768 pages far apart");
	return 0;
}
