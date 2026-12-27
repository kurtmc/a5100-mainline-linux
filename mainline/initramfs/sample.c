/*
 * sample FILE MS ADDR..: read registers as fast as possible through FILE (/dev/mem) and print every change with the time in microseconds. Reads only.
 * Built without a C library like play.c, so it also runs on Sony's 3.0 system.
 */
#define MAX 16
#define LOG 60000

/* The old 32-bit call: Sony's 3.0 kernel has no clock_gettime64, which nolibc's gettimeofday would use. */
struct when { long tv_sec, tv_usec; };
static void now(struct when *t)
{
	register long r7 asm("r7") = 78;
	register long r0 asm("r0") = (long)t;
	register long r1 asm("r1") = 0;

	asm volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1) : "memory");
}

static struct { unsigned int us, value; unsigned char which; } log_[LOG];

int main(int argc, char **argv)
{
	volatile unsigned int *reg[MAX];
	unsigned int last[MAX], ms, n = argc - 3, used = 0, loops = 0;
	struct when a, t;
	int fd;

	if (argc < 4 || n > MAX || (fd = open(argv[1], O_RDONLY | O_SYNC, 0)) < 0) {
		printf("usage: sample FILE MS ADDR.. (up to 16)\n");
		return 1;
	}
	ms = strtoul(argv[2], 0, 10);
	for (unsigned int i = 0; i < n; i++) {
		unsigned int addr = strtoul(argv[i + 3], 0, 16);
		char *p = mmap(0, 4096, PROT_READ, MAP_SHARED, fd, addr & ~4095u);

		if (p == MAP_FAILED) {
			printf("cannot map %08x\n", addr);
			return 1;
		}
		reg[i] = (volatile unsigned int *)(p + (addr & 4092));
		last[i] = *reg[i];
		printf("start %08x = %08x\n", addr, last[i]);
	}
	now(&a);
	do {
		for (unsigned int k = 0; k < 16; k++)
			for (unsigned int i = 0; i < n; i++) {
				unsigned int v = *reg[i];

				if (v != last[i] && used < LOG) {
					now(&t);
					log_[used].us = (t.tv_sec - a.tv_sec) * 1000000 + t.tv_usec - a.tv_usec;
					log_[used].which = i;
					log_[used++].value = last[i] = v;
				}
			}
		loops += 16;
		now(&t);
	} while ((t.tv_sec - a.tv_sec) * 1000000 + t.tv_usec - a.tv_usec < (long)ms * 1000 && used < LOG);
	for (unsigned int i = 0; i < used; i++)
		printf("%u %s %08x\n", log_[i].us, argv[log_[i].which + 3], log_[i].value);
	printf("%u passes, %u changes\n", loops, used);
	return 0;
}
