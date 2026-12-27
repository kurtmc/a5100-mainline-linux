/* grab ADDR SIZE OUT: copy physical memory (hex address, hex size) to a file through a /dev/mem mapping. Reads only. Plain reads of /dev/mem stop at the end of Linux's own memory. */
int main(int argc, char **argv)
{
	unsigned int addr, size, skip, done = 0;
	int fd, out;
	char *p;

	if (argc != 4)
		return 1;
	addr = strtoul(argv[1], 0, 16);
	size = strtoul(argv[2], 0, 16);
	skip = addr & 4095;
	fd = open("/dev/mem", O_RDONLY | O_SYNC, 0);
	out = open(argv[3], O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0 || out < 0)
		return 2;
	p = mmap(0, (skip + size + 4095) & ~4095u, PROT_READ, MAP_SHARED, fd, addr - skip);
	if (p == MAP_FAILED)
		return 3;
	while (done < size) {
		static unsigned int block[1024];
		unsigned int n = size - done < 4096 ? size - done : 4096;

		for (unsigned int i = 0; i < (n + 3) / 4; i++)	/* whole words only: this memory may be mapped as device memory */
			block[i] = *(volatile unsigned int *)(p + skip + done + i * 4);
		if (write(out, block, n) != n)
			return 4;
		done += n;
	}
	return 0;
}
