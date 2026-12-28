/* cputest: which instructions this processor has, tried in child processes that may die of them, and what some work costs, measured with the 2 MHz counter of the chip. */
#include "registers.h"

#define INST(x) ".inst " #x "\n\t"

/* The kernel switches the floating point unit on at a task's first instruction for it, so there is one before. A task switch can come between the two, so one of 20 children is enough. */
#define TRY(name, code) do { \
	int ran = 0, status; \
	for (int i = 0; i < 20 && !ran; i++) { \
		int child = fork(); \
		if (!child) { \
			asm volatile(INST(0xeeb70a00) "mov r1, sp\n\tmov r0, #100\n\t" INST(code) : : : "r0", "r1", "cc", "memory"); \
			_exit(0); \
		} \
		waitpid(child, &status, 0); \
		ran = !status; \
	} \
	printf("%-20s %s (last status %x)\n", name, ran ? "yes" : "MISSING", status); \
} while (0)

static unsigned int ticks(void) { return rd(0xf3c300e0); }

/* The shortest of 7 runs, and the longest to show how much they differ. */
#define TIME(name, count, per, code) do { \
	unsigned int least = ~0u, most = 0; \
	for (int i = 0; i < 7; i++) { \
		unsigned int t = ticks(), n = count; \
		asm volatile("1:\n\t" code "\n\tsubs %0, %0, #1\n\tbne 1b" : "+r"(n) : "r"(buffer) : "r0", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "cc", "memory"); \
		t = (ticks() - t) * 5; \
		least = t < least ? t : least; \
		most = t > most ? t : most; \
	} \
	printf("%-20s %u to %u ns for %u\n", name, least / ((count) / 100), most / ((count) / 100), per); \
} while (0)

int main(void)
{
	static unsigned int buffer[16] __attribute__((aligned(64)));

	TRY("vadd.f64 d0", 0xee300b00);
	TRY("vfma.f32 s0", 0xeea00a00);
	TRY("vadd.f64 d16", 0xee700ba0);
	TRY("vadd.i32 q0 (NEON)", 0xf2200840);
	TRY("vld1.8 q0 (NEON)", 0xf4210a0f);
	TRY("sdiv", 0xe710f110);
	TRY("certainly missing", 0xe7f000f0);
	TIME("loop", 2000000, 1, "");
	TIME("adds in a row", 1000000, 8, "add r0, r0, r2\n\tadd r2, r2, r0\n\tadd r0, r0, r2\n\tadd r2, r2, r0\n\tadd r0, r0, r2\n\tadd r2, r2, r0\n\tadd r0, r0, r2\n\tadd r2, r2, r0");
	TIME("loads in a row", 1000000, 4, "ldr r0, [%1]\n\tldr r2, [%1, #4]\n\tldr r3, [%1, #8]\n\tldr r4, [%1, #12]");
	TIME("call of the kernel", 100000, 1, "mov r7, #20\n\tswi 0");
	TIME("caught swp", 100000, 1, "mov r2, %1\n\t" INST(0xe1020090));	/* swp r0, r0, [r2] */
	return 0;
}
