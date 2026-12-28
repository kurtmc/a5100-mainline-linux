/* Is memory that Linux does not use really free? ramtest fill|check START SIZE SEED. fill writes a number to every word that depends on its address, check counts the words that changed. Through /dev/mem, not cached. */
typedef unsigned int u32;
static u32 word(u32 at, u32 seed) { return (at ^ seed) * 2654435761u; }

static void copy4(u32 *to, u32 *from) { asm volatile("ldmia %1, {r3-r6}\n stmia %0, {r3-r6}" : : "r"(to), "r"(from) : "r3", "r4", "r5", "r6", "memory"); }

int main(int argc, char **argv)
{
	if (argc != 5) return printf("ramtest fill|check START SIZE SEED\n"), 2;
	int fill = argv[1][0] == 'f', fd = open("/dev/mem", O_RDWR | O_SYNC, 0);
	u32 start = strtoul(argv[2], 0, 0), size = strtoul(argv[3], 0, 0), seed = strtoul(argv[4], 0, 0), bad = 0, first = 0, last = 0, step = 1 << 20, megabytes = 0;

	for (u32 at = start; at - start < size; at += step) {
		u32 *p = mmap(0, step, PROT_READ | PROT_WRITE, MAP_SHARED, fd, at), *end = p + step / 4, was = bad;
		if (p == MAP_FAILED) return printf("cannot map %x\n", at), 1;
		for (u32 *q = p, a = at; q < end; q += 8, a += 32) {
			u32 b[8];
			if (fill) {
				for (int i = 0; i < 8; i++) b[i] = word(a + 4 * i, seed);
				copy4(q, b); copy4(q + 4, b + 4);
			} else {
				copy4(b, q); copy4(b + 4, q + 4);
				for (int i = 0; i < 8; i++) if (b[i] != word(a + 4 * i, seed)) { if (!bad++) first = a + 4 * i; last = a + 4 * i; }
			}
		}
		munmap(p, step);
		if (bad != was && megabytes++ < 40) printf("%x: %u words\n", at, bad - was);
	}
	if (!fill) printf("%x to %x: %u words changed%s", start, start + size - 1, bad, bad ? "" : "\n");
	if (bad) printf(", from %x to %x, in %u MB\n", first, last, megabytes);
	return !!bad;
}
