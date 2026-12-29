/* How fast are the processor's caches and memory? Time of one access that depends on the one before, for areas of growing size.
 * Build: as in tools/hwui_matrix_test.sh. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }

int main(void)
{
	enum { LINE = 32, MOST = 16 << 20 };
	char *m = mmap(0, MOST, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	double t = now();
	uint32_t n = 20000000;
	__asm__ volatile("1: subs %0, %0, #1\n bne 1b" : "+r"(n) : : "cc");
	printf("a loop of two instructions: %.2f ns a round\n", (now() - t) / 20000000);
	for (int size = 8 << 10; size <= MOST; size *= 2) {
		int lines = size / LINE, *order = malloc(lines * sizeof(int));
		for (int k = 0; k < lines; k++) order[k] = k;
		for (int k = lines - 1; k > 0; k--) { int j = rand() % (k + 1), x = order[k]; order[k] = order[j]; order[j] = x; }
		for (int k = 0; k < lines; k++) *(void **)(m + order[k] * LINE) = m + order[(k + 1) % lines] * LINE;
		void **p = (void **)(m + order[0] * LINE);
		int steps = 2000000;
		for (int k = 0; k < lines && k < 300000; k++) p = *p;
		t = now();
		for (int k = 0; k < steps; k += 8) p = ******(void *******)*(void **)*p;
		printf("%6d kB: %6.1f ns%s\n", size >> 10, (now() - t) / steps, p ? "" : " ");
		free(order);
	}
	return 0;
}
