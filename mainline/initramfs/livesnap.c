/*
 * livesnap DIR SECONDS PAGES [KB TO LEAVE FREE [SCRIPT]]: record what Sony's camera software does in memory while live view runs. For Sony's 3.0 system, no C library.
 * Goes to the background, so it carries on after the USB cable is out. Watches the memory of the camera program, and once more than PAGES
 * pages change between two frames and the sensor delivers pictures, twice in a row, saves which pages change and a copy of that memory into DIR (a RAM disk).
 * With SCRIPT it runs that shell script afterwards. It reads camera memory and /proc. The only hardware it touches is the line of the shutter button.
 * Live view does not run while the cable is in, and without it the camera shows the last picture until somebody presses the button half way.
 * If live view does not come up by itself this does both: it loads DIR/../unplug.ko, which reports the cable as out, and presses the button up to PRESSES times.
 */
#define PAGE		4096u
#define PASSES		24
#define UNPLUG_ROUND	6	/* about 30 seconds after the start. Service mode, which needs the cable, is over by then */
#define PRESSES		12
#define GPIO		0xf2910000u	/* bank 0, see gpio-cxd90014.c */
#define HALF		(1u << 1)	/* low while the button is half pressed */
#define RESERVE		(argc > 4 ? strtoul(argv[4], 0, 10) : 40000)	/* KB */

struct when { long sec, usec; };
static const struct { const char *name; unsigned int start, end; } areas[] = {
	{ "program", 0x82d90000, 0x84141000 },
	{ "work", 0x8e680000, 0x90000000 },
	{ "picture", 0x90000000, 0x9c000000 },
};
#define AREAS		3
#define MAX_PAGES	65536

static unsigned int sums[2][MAX_PAGES];
static unsigned char changed[MAX_PAGES];
static volatile unsigned int *map[AREAS];
static char text[65536];
static int out;

/* Calls that Sony's 3.0 kernel has. The newer ones nolibc would use for time are missing there. */
static long call3(long nr, void *a, void *b, void *c)
{
	register long r7 asm("r7") = nr;
	register long r0 asm("r0") = (long)a;
	register long r1 asm("r1") = (long)b;
	register long r2 asm("r2") = (long)c;

	asm volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2) : "memory");
	return r0;
}

static long call2(long nr, void *a, void *b)
{
	return call3(nr, a, b, 0);
}

static void ms(unsigned int n)
{
	struct { long sec, nsec; } t = { n / 1000, (n % 1000) * 1000000 };

	call2(162, &t, 0);
}

static unsigned int now(void)
{
	static struct when first;
	struct when t;

	call2(78, &t, 0);
	if (!first.sec)
		first = t;
	return (t.sec - first.sec) * 1000 + (t.usec - first.usec) / 1000;
}

static void say(const char *what, unsigned int a, unsigned int b)
{
	char line[128];
	int n = snprintf(line, sizeof(line), "%u ms: %s %u %u\n", now(), what, a, b);

	write(out, line, n);
}

static int file(const char *dir, const char *name, int n)
{
	char path[128];

	if (n < 0)
		snprintf(path, sizeof(path), "%s/%s", dir, name);
	else
		snprintf(path, sizeof(path), "%s/%s.%d", dir, name, n);
	return open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
}

static void keep(const char *dir, const char *from, const char *name, int n)
{
	int in = open(from, O_RDONLY, 0), to = file(dir, name, n);
	long got;

	while (in >= 0 && to >= 0 && (got = read(in, text, sizeof(text))) > 0)
		write(to, text, got);
	close(in);
	close(to);
}

static unsigned int free_kb(void)
{
	int in = open("/proc/meminfo", O_RDONLY, 0);
	long got = read(in, text, sizeof(text) - 1);
	char *p;

	close(in);
	text[got > 0 ? got : 0] = 0;
	p = strstr(text, "MemFree:");
	if (!p)
		return 0;
	for (p += 8; *p == ' '; p++)
		;
	return strtoul(p, 0, 10);
}

/* Interrupt 40 comes once for each picture that arrived in memory, 25 a second in live view and never without it. Changing pages alone are not enough: right after a start the camera also changes many. */
static unsigned int pictures(void)
{
	int in = open("/proc/interrupts", O_RDONLY, 0);
	unsigned int size = 0, sum = 0;
	long got;
	char *p;

	while (size < sizeof(text) - 1 && (got = read(in, text + size, sizeof(text) - 1 - size)) > 0)
		size += got;
	close(in);
	text[size] = 0;
	p = strstr(text, " 40:");
	if (!p)
		return 0;
	for (p += 4; *p == ' ' || (*p >= '0' && *p <= '9'); ) {	/* one count for each processor, then the name */
		if (*p == ' ')
			p++;
		else
			sum += strtoul(p, &p, 10);
	}
	return sum;
}

/* unplug.ko never stays loaded: 125 says that it reported the cable, 114 that the cable was out already. */
static void unplug(const char *dir)
{
	int in;
	long got;

	snprintf(text, sizeof(text), "%s/../unplug.ko", dir);
	in = open(text, O_RDONLY, 0);
	got = in < 0 ? 0 : read(in, text, sizeof(text));
	close(in);
	if (got > 0)
		got = -call3(128, text, (void *)got, "");
	say("unplug.ko returned", got, 0);
}

/* Pull the line low for a moment, as the button does. Pressing the real button meanwhile does no harm, it connects the same line to ground. */
static void half_press(void)
{
	int mem = open("/dev/mem", O_RDWR | O_SYNC, 0);
	volatile unsigned int *gpio = mmap(0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, mem, GPIO);
	unsigned int output, line;

	close(mem);
	if (gpio == MAP_FAILED) {
		say("cannot map the button", 0, 0);
		return;
	}
	output = gpio[0] & HALF;
	line = gpio[0x10 / 4] & HALF;
	if (output || !line) {		/* not an input, or pressed already */
		say("no press, output and line", output, line);
	} else {
		gpio[0x48 / 4] = HALF;	/* level low */
		gpio[0x04 / 4] = HALF;	/* output */
		ms(400);
		line = gpio[0x10 / 4] & HALF;
		gpio[0x08 / 4] = HALF;	/* input again */
		ms(1);
		say("half press, line during and after", line, gpio[0x10 / 4] & HALF);
	}
	munmap((void *)gpio, PAGE);
}

/* A cheap sum of every page: 16 words spread over it, at a different place on each odd pass. */
static unsigned int look(unsigned int *sum)
{
	unsigned int n = 0;

	for (int a = 0; a < AREAS; a++)
		for (unsigned int at = 0; at < areas[a].end - areas[a].start; at += PAGE) {
			volatile unsigned int *p = map[a] + at / 4;
			unsigned int s = 0;

			for (unsigned int i = 0; i < 1024; i += 64)
				s = (s << 3 | s >> 29) + p[i + (i >> 6) * 3];
			sum[n++] = s;
		}
	return n;
}

static unsigned int compare(unsigned int pages)
{
	unsigned int count = 0;

	for (unsigned int i = 0; i < pages; i++)
		if (sums[0][i] != sums[1][i]) {
			count++;
			if (changed[i] < 255)
				changed[i]++;
		}
	return count;
}

int main(int argc, char **argv)
{
	unsigned int pages = 0, round, hits = 0, end, need, limit, count, all, seen, last, presses = 0;
	const char *dir = argv[1];
	int mem;

	if (argc < 4)
		return 1;
	if (fork())
		return 0;
	setsid();
	out = file(dir, "log", -1);
	mem = open("/dev/mem", O_RDONLY, 0);
	if (out < 0 || mem < 0)
		return 1;
	close(0); close(1); close(2);
	for (int a = 0; a < AREAS; a++) {
		map[a] = mmap(0, areas[a].end - areas[a].start, PROT_READ, MAP_SHARED, mem, areas[a].start);
		if (map[a] == MAP_FAILED) {
			say("cannot map area", a, 0);
			return 1;
		}
		pages += (areas[a].end - areas[a].start) / PAGE;
	}
	now();
	say("started, pages and free KB", pages, free_kb());
	end = strtoul(argv[2], 0, 10) * 1000;
	limit = strtoul(argv[3], 0, 10);
	last = pictures();
	for (round = 0; now() < end && hits < 2; round++) {
		look(sums[0]);
		ms(50);
		look(sums[1]);
		count = compare(pages);
		seen = pictures();
		/* A round takes about 4.5 seconds. The emulator has no sensor, it uses a limit of 1. With the lens cap on live view is slow and black, so after a few presses any pictures from the sensor will do. */
		hits = (count >= limit && (limit == 1 || seen - last >= 50)) || (limit > 1 && presses >= 4 && seen - last >= 4) ? hits + 1 : 0;
		say("round, pages changed", round, count);
		say("pictures", seen, seen - last);
		last = seen;
		keep(dir, "/proc/interrupts", "irq", hits ? 100 + round : round % 4);
		if (limit > 1 && !hits && round >= UNPLUG_ROUND && presses < PRESSES) {
			if (presses % 4 == 0) {
				unplug(dir);
				ms(3000);
			}
			half_press();
			presses++;
		}
		if (hits < 2)
			ms(4000);
	}
	if (hits < 2) {
		say("NO LIVE VIEW", 0, 0);
		return 1;
	}
	ms(3000);
	memset(changed, 0, sizeof(changed));
	keep(dir, "/proc/interrupts", "irq-before", -1);
	say("counting changes", 0, 0);
	for (int i = 0; i < PASSES; i++) {
		look(sums[i & 1]);
		if (i)
			compare(pages);
		ms(7);
	}
	keep(dir, "/proc/interrupts", "irq-after", -1);
	mem = file(dir, "changed", -1);
	write(mem, changed, pages);
	close(mem);
	for (unsigned int i = count = 0; i < pages; i++)
		count += !!changed[i];
	need = pages * 4;
	say("changing pages, free KB", count, free_kb());
	/* Leave Sony's software RESERVE. If not everything fits, keep the program's own data and then the pages that change, as far as they go. */
	limit = free_kb() > RESERVE ? free_kb() - RESERVE : 0;
	all = need <= limit;
	say(all ? "saving everything, KB" : "saving a part, KB", need, limit);
	for (unsigned int a = 0, first = 0; a < AREAS; a++) {
		unsigned int size = areas[a].end - areas[a].start, saved = 0;
		int to = file(dir, areas[a].name, -1), index = file(dir, areas[a].name, 0);

		for (unsigned int at = 0; at < size && limit >= 4; at += PAGE) {
			if (!all && a && !changed[first + at / PAGE])
				continue;
			if (write(to, (const char *)map[a] + at, PAGE) != PAGE) {
				say("write failed at", a, at);
				limit = 0;
				break;
			}
			write(index, &at, 4);	/* page n of the file came from this offset */
			limit -= 4;
			saved++;
		}
		close(to);
		close(index);
		first += size / PAGE;
		say("saved area, pages", a, saved);
	}
	say("DONE, free KB", free_kb(), 0);
	if (argc > 5) {
		char *next[] = { "sh", argv[5], (char *)dir, 0 }, *env[] = { "PATH=/sbin:/bin:/usr/sbin:/usr/bin", 0 };

		dup2(out, 0);		/* the script writes to the same log */
		dup2(out, 1);
		dup2(out, 2);
		execve("/bin/sh", next, env);
		say("cannot start the script", 0, 0);
		return 1;
	}
	return 0;
}
