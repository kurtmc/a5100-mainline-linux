#pragma once
/* Registers and memory by their physical address, through /dev/mem. For the helpers that run under mainline. */
#ifndef MEM
#define MEM "/dev/mem"
#endif
static char *pages[256];
static unsigned int page_at[256];

static volatile unsigned int *at(unsigned int addr)
{
	static int fd = -1;
	int i;

	for (i = 0; i < 256 && pages[i]; i++)
		if (page_at[i] == (addr & ~4095u))
			return (volatile unsigned int *)(pages[i] + (addr & 4092));
	if (fd < 0)
		fd = open(MEM, O_RDWR | O_SYNC, 0);
	if (i == 256 || (pages[i] = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, addr & ~4095u)) == MAP_FAILED) {
		printf("cannot map %08x\n", addr);
		exit(1);
	}
	page_at[i] = addr & ~4095u;
	return (volatile unsigned int *)(pages[i] + (addr & 4092));
}

static unsigned int rd(unsigned int addr) { return *at(addr); }
static void wr(unsigned int addr, unsigned int v) { *at(addr) = v; }

static unsigned int now_us(void)
{
	struct timespec t;
	struct timeval old;

	if (!clock_gettime(CLOCK_MONOTONIC, &t))	/* nobody sets this clock */
		return (unsigned int)t.tv_sec * 1000000u + (unsigned int)t.tv_nsec / 1000u;
	gettimeofday(&old, 0);	/* Sony's Linux does not have the call above */
	return old.tv_sec * 1000000u + old.tv_usec;
}
