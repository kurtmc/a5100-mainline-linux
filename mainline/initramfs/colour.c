/*
 * colour RAW a|b [LINK] [k] [t] [w] [/FILE]: make the colour picture of live view, 640x360, from the raw picture at RAW (94a28800 or 94cd9000), with the picture units and without Sony's software.
 *
 * Three units work one after another (register writes from Sony's code, colour.h):
 *   1. The raw engine corrects the picture to 1024x684 (correct.h).
 *   2. Scaler a or b makes 640x360 of that and sends it through a link inside the chip.
 *   3. The unit at 0xf3040000 writes it to memory, with four smaller copies.
 * LINK: the number of the link, 0 to 3. k: keep the scaler as Sony's software left it, without a reset. t: stop after step 1. w: list what the units' registers did. /FILE: first load the raw picture at RAW from this file.
 * Not while pictures are being taken.
 */
#include "registers.h"
#include "correct.h"
#include "convert.h"

#define FIXED		FIXED_A
#define MARK		0x5a5ac3c3u
static volatile unsigned int *area(unsigned int addr, unsigned int size)
{
	unsigned int skip = addr & 4095;
	char *p = mmap(0, (skip + size + 4095) & ~4095u, PROT_READ | PROT_WRITE, MAP_SHARED, open(MEM, O_RDWR | O_SYNC, 0), addr - skip);

	if (p == MAP_FAILED)
		stop("cannot map", addr, size);
	return (volatile unsigned int *)(p + skip);
}

static void mark(volatile unsigned int *p, unsigned int size)
{
	for (unsigned int i = 0; i < size / 4; i++)
		p[i] = MARK;
}

static void load(const char *path, unsigned int raw)
{
	static unsigned int part[1024];
	volatile unsigned int *to = area(raw, RAW_SIZE);
	int in = open(path, O_RDONLY, 0), n;
	unsigned int done = 0;

	while (done < RAW_SIZE && (n = read(in, part, RAW_SIZE - done < sizeof(part) ? RAW_SIZE - done : sizeof(part))) > 0 && !(n & 3))
		for (int i = 0; i < n; i += 4, done += 4)
			to[done / 4] = part[i / 4];
	if (done != RAW_SIZE)
		stop("the file is too short", done, RAW_SIZE);
}

static unsigned int percent_written(volatile unsigned int *p, unsigned int size)
{
	unsigned int n = 0;

	for (unsigned int i = 0; i < size / 4; i++)
		n += p[i] != MARK;
	return n / (size / 400);
}

/* Wait until one of the bits is set. Returns the time it took in us. */
static unsigned int wait_for(unsigned int addr, unsigned int bits)
{
	unsigned int begin = now_us(), t;

	while ((t = now_us() - begin) < 200000)
		if (rd(addr) & bits)
			break;
	return t;
}

/* Record every change of the registers that show progress, for 20 ms or until the output unit is done. Printed afterwards, printing is slow. */
static void watch(unsigned int base)
{
	const unsigned int regs[] = { base, base + 0x1000, base + 0x1200, base + 0x1204, base + 0x1208, base + 0x1210, base + 0x1280, base + 0x1284, base + 0x1288, base + 0x1290,
		0xf3040000, 0xf3040004, 0xf3040110, 0xf3041200, 0xf3041204, 0xf3041208, 0xf3041210, 0xf3041284, 0xf3041288, 0xf3041290 };
	enum { N = sizeof(regs) / sizeof(regs[0]), LOG = 400 };
	static struct { unsigned int t, reg, v; } log[LOG];
	unsigned int last[N], begin = now_us(), t, n = 0;

	for (int i = 0; i < N; i++)
		last[i] = ~0u;
	while ((t = now_us() - begin) < 20000 && n < LOG - N && !(rd(0xf3040004) & 2))
		for (int i = 0; i < N; i++) {
			unsigned int v = rd(regs[i]);

			if (v == last[i])
				continue;
			last[i] = v;
			log[n].t = t;
			log[n].reg = regs[i];
			log[n++].v = v;
		}
	for (unsigned int i = 0; i < n; i++)
		printf("%s%u:%x=%x", i ? " " : "watched: ", log[i].t, log[i].reg, log[i].v);
	printf("\nend after %u us, %u changes\n", t, n);
}

int main(int argc, char **argv)
{
	unsigned int raw = argc > 2 ? strtoul(argv[1], 0, 16) : 0, base, t;
	volatile unsigned int *fixed, *colour;
	const char *file = 0;
	int b, only_first = 0, watched = 0, keep = 0;

	if ((raw != RAW_A && raw != RAW_B) || (argv[2][0] != 'a' && argv[2][0] != 'b'))
		return 2;
	b = argv[2][0] == 'b';
	base = SCALER(b);
	for (int i = 3; i < argc; i++) {
		if (argv[i][0] >= '0' && argv[i][0] <= '3')
			convert_link = argv[i][0] - '0';
		only_first |= argv[i][0] == 't';
		watched |= argv[i][0] == 'w';
		keep |= argv[i][0] == 'k';
		if (argv[i][0] == '/')
			file = argv[i];
	}
	if (rd(0xf3881200) & 1)
		stop("a raw picture is being written", rd(0xf3881200), 0);
	correct_find();
	correct_prepare(correct_list[0], raw, FIXED);
	if (file)
		load(file, raw);
	fixed = area(FIXED, FIXED_SIZE);
	colour = area(COLOUR, COLOUR_SIZE);
	mark(fixed, FIXED_SIZE);
	mark(colour, COLOUR_SIZE);
	printf("DMA channel 0 before: %x %x %x %x %x, raw engine status %x\n", rd(0xf0103100), rd(0xf0103104), rd(0xf0103108), rd(0xf010310c), rd(0xf0103110), rd(0xf3881000));

	correct_start(correct_list[0]);
	t = wait_for(0xf3881000, PASS_DONE);
	printf("step 1: %u us, status %x, DMA at entry %d, config %x, corrected picture written %u%%\n", t, rd(0xf3881000), ((int)rd(0xf0103108) - (int)correct_list[0]) / 16, rd(0xf0103110), percent_written(fixed, FIXED_SIZE));
	if (!correct_done())
		return 3;
	if (only_first)
		return 0;

	convert_start(FIXED, b, keep);
	if (watched)
		watch(base);
	t = wait_for(0xf3040004, 2);
	printf("steps 2 and 3: %u us, output unit %x %x, scaler status %x, in port %x at %x, out port %x at %x, unit's port %x at %x, colour picture written %u%%\n", t, rd(0xf3040004), rd(0xf3040110), rd(base + 0x1000), rd(base + 0x1200), rd(base + 0x1210),
	       rd(base + 0x1280), rd(base + 0x1290), rd(0xf3041200), rd(0xf3041210), percent_written(colour, COLOUR_SIZE));
	t = CONVERTED();
	convert_end(b, t);
	return t ? 0 : 4;
}
