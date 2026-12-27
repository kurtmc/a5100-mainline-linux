/* mem r ADDR [WORDS] | mem w ADDR VALUE | mem watch SECONDS ADDR... (prints every change). 32-bit registers through /dev/mem. */
static volatile unsigned int *map(unsigned long addr)
{
	static int fd = -1;
	static unsigned long page = 1;
	static char *base;

	if (fd < 0)
		fd = open("/dev/mem", O_RDWR | O_SYNC, 0);
	if (page != (addr & ~4095ul)) {
		if (base)
			munmap(base, 4096);
		page = addr & ~4095ul;
		base = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, page);
		if (base == MAP_FAILED) {
			printf("cannot map %lx\n", addr);
			exit(1);
		}
	}
	return (volatile unsigned int *)(base + (addr & 4092));
}

static long long now_ms(void)
{
	struct timeval t;

	gettimeofday(&t, 0);
	return t.tv_sec * 1000ll + t.tv_usec / 1000;
}

int main(int argc, char **argv)
{
	unsigned int last[64];

	if (argc >= 3 && argv[1][0] == 'r') {
		unsigned long addr = strtoul(argv[2], 0, 0), n = argc > 3 ? strtoul(argv[3], 0, 0) : 1;
		for (unsigned long i = 0; i < n; i++)
			printf("%08lx: %08x\n", addr + 4 * i, *map(addr + 4 * i));
		return 0;
	}
	if (argc == 4 && argv[1][0] == 'w' && argv[1][1] == 0) {
		*map(strtoul(argv[2], 0, 0)) = strtoul(argv[3], 0, 0);
		return 0;
	}
	if (argc >= 4 && argc - 3 <= 64) {
		long long begin = now_ms(), end = begin + 1000ll * atoi(argv[2]);
		for (int first = 1; first || now_ms() < end; first = 0) {
			for (int i = 3; i < argc; i++) {
				unsigned long addr = strtoul(argv[i], 0, 0);
				unsigned int v = *map(addr);
				if (first || v != last[i - 3])
					printf("%d ms %08lx: %08x changed %08x\n", (int)(now_ms() - begin), addr, v, first ? 0 : v ^ last[i - 3]);
				last[i - 3] = v;
			}
			fflush(stdout);
			usleep(2000);
		}
		return 0;
	}
	printf("mem r ADDR [WORDS] | mem w ADDR VALUE | mem watch SECONDS ADDR...\n");
	return 2;
}
