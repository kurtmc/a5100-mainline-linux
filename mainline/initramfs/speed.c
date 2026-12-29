/* speed: how fast are the processor and the memory? Prints microseconds. */
typedef unsigned int u32;
static u32 now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (u32)t.tv_sec * 1000000u + (u32)t.tv_nsec / 1000; }

int main(void)
{
	static const u32 sizes[] = { 16, 256, 4096 };	/* KB: first cache, second cache, memory */
	u32 *b = mmap(0, 8 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), t, x = 1, sum = 0;

	if (b == MAP_FAILED) return 1;
	memset(b, 1, 8 << 20);
	t = now(); for (u32 i = 0; i < 20000000; i++) x = x * 1103515245 + 12345; asm volatile("" : : "r"(x));
	printf("20 million multiplications %u\n", now() - t);
	for (int s = 0; s < 3; s++) {
		u32 lines = sizes[s] * 1024 / 32, at = 0;

		for (u32 i = 0; i < lines; i++) b[i * 8] = ((i * 5 + 3) & (lines - 1)) * 8;	/* a walk through all lines out of order, each address depends on the last one */
		for (u32 i = 0; i < lines; i++) at = b[at];
		t = now(); for (u32 i = 0; i < 1000000; i++) at = b[at]; asm volatile("" : : "r"(at));
		printf("a million reads in %u KB %u\n", sizes[s], now() - t);
	}
	t = now(); for (u32 i = 0; i < 2 << 20; i += 8) sum += b[i]; asm volatile("" : : "r"(sum)); printf("read 8 MB in order %u\n", now() - t);
	t = now(); memcpy(b, b + (1 << 20), 4 << 20); printf("copy 4 MB %u\n", now() - t);
	t = now(); memset(b, 0, 8 << 20); printf("clear 8 MB %u\n", now() - t);
	return 0;
}
