/*
 * regsnap FILE LIST OUT ROUNDS MS: read a list of registers through FILE (/dev/mem) again and again and save the values. Reads only.
 * LIST holds hex addresses separated by spaces or new lines. OUT gets: count, rounds, the addresses, then per round the time in us and the values.
 * No C library, and only calls that Sony's 3.0 kernel has.
 */
#define MAX_REGS	1200
#define MAX_PAGES	64

struct when { long sec, usec; };
static unsigned int addr[MAX_REGS], line[MAX_REGS + 1], page[MAX_PAGES];
static volatile unsigned int *reg[MAX_REGS], *map[MAX_PAGES];
static char text[16384];

static long call2(long nr, void *a, void *b)
{
	register long r7 asm("r7") = nr;
	register long r0 asm("r0") = (long)a;
	register long r1 asm("r1") = (long)b;

	asm volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1) : "memory");
	return r0;
}

static unsigned int us(void)
{
	static struct when first;
	struct when t = { 0, 0 };

	call2(78, &t, 0);
	if (!first.sec)
		first = t;
	return (t.sec - first.sec) * 1000000 + t.usec - first.usec;
}

int main(int argc, char **argv)
{
	unsigned int n = 0, pages = 0, rounds, i, k;
	struct { long sec, nsec; } pause;
	int fd, out;
	char *p;
	long got;

	if (argc != 6)
		return 1;
	fd = open(argv[2], O_RDONLY, 0);
	got = read(fd, text, sizeof(text) - 1);
	if (got <= 0)
		return 2;
	close(fd);
	text[got] = 0;
	fd = open(argv[1], O_RDONLY | O_SYNC, 0);
	out = open(argv[3], O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0 || out < 0)
		return 3;
	for (p = text; n < MAX_REGS;) {
		while (*p == ' ' || *p == '\n')
			p++;
		if (!*p)
			break;
		addr[n] = strtoul(p, &p, 16) & ~3u;
		for (k = 0; k < pages && page[k] != (addr[n] & ~4095u); k++)
			;
		if (k == pages) {
			if (pages == MAX_PAGES)
				return 4;
			page[k] = addr[n] & ~4095u;
			map[k] = mmap(0, 4096, PROT_READ, MAP_SHARED, fd, page[k]);
			if (map[k] == MAP_FAILED)
				return 5;
			pages++;
		}
		reg[n] = map[k] + (addr[n] & 4095) / 4;
		n++;
	}
	rounds = strtoul(argv[4], 0, 10);
	k = strtoul(argv[5], 0, 10);
	pause.sec = 0;
	pause.nsec = k * 1000000;
	write(out, &n, 4);
	write(out, &rounds, 4);
	write(out, addr, n * 4);
	for (k = 0; k < rounds; k++) {
		line[0] = us();
		for (i = 0; i < n; i++)
			line[i + 1] = *reg[i];
		write(out, line, (n + 1) * 4);
		call2(162, &pause, 0);
	}
	return 0;
}
