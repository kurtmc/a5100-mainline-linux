/*
 * colour RAW a|b [o] [t] [/FILE]: make the colour picture of live view, 640x360, from the raw picture at RAW (94a28800 or 94cd9000), with the picture units and without Sony's software.
 *
 * Three units work one after another (register writes from Sony's code, colour.h):
 *   1. The raw engine corrects the picture to 1024x684, in 16 strips. A DMA channel feeds it from a list that Sony's software left in memory.
 *   2. Scaler a or b makes 640x360 of that and sends it through a link inside the chip.
 *   3. The unit at 0xf3040000 writes it to memory, with four smaller copies.
 * o: set up the scaler first, as Sony does when live view begins. t: stop after step 1. /FILE: first load the raw picture at RAW from this file.
 * Not while pictures are being taken. The list leads to places in the memory that Linux uses, so those are replaced, and nothing starts unless every address is above that memory.
 */
#include "registers.h"
#include "colour.h"

#define LINUX_END	0x90000000u
#define LIST		0x96190180u	/* one of two, each for one raw buffer */
#define LIST_DATA	0x96190000u
#define LIST_DATA_END	0x961a4000u
#define ENTRIES		66		/* two for the whole picture, then four for each strip */
#define STRIPS		16
#define ON_BUS(a)	((a) - 0x80000000u)
#define RAW_A		0x94a28800u
#define RAW_B		0x94cd9000u
#define LINE		1152
#define RAW_SIZE	(570 * LINE)
#define FIXED		0x94bd1000u	/* the corrected picture, in the part of raw buffer a that live view does not use */
#define FIXED_SIZE	(684 * LINE)
#define FILL		0x94ad1800u	/* one word that both steps begin with */
#define FILL_VALUE	0xa0a0a0a0u
#define COLOUR		0x93022000u
#define COLOUR_SIZE	(640 * 360 * 2)
#define MARK		0x5a5ac3c3u
#define PASS_DONE	0xf000		/* in 0xf3881000. The bits 0xf0 belong to the unit that writes raw pictures */
#define SCALER_DONE	0xf0
#define SET(list)	set(list, sizeof(list) / sizeof(list[0]))

static void set(const unsigned int (*list)[2], unsigned int n)
{
	for (unsigned int i = 0; i < n; i++) {
		unsigned int v = list[i][1];

		if (list[i][0] == 0xf0103100)
			v = FILL;
		else if ((list[i][0] & ~0x10000u) == (0xf30a1220 & ~0x10000u))
			v = ON_BUS(FIXED);
		wr(list[i][0], v);
	}
}

static void stop(const char *why, unsigned int a, unsigned int b)
{
	printf("STOP, nothing started: %s %x %x\n", why, a, b);
	exit(1);
}

/* Lead Sony's list from the raw picture to FIXED, and end it after this picture. */
static void prepare_list(unsigned int raw)
{
	unsigned int entry = LIST, strip = 0;

	for (int i = 0; i < ENTRIES; i++, entry += 16) {
		unsigned int from = rd(entry), to = rd(entry + 4), words = rd(entry + 12) & 0xfff;

		if (!i) {
			if (to != 0xf3886018 || words != 1)
				stop("first entry", to, words);
			wr(entry, FILL);
		} else if (from < LIST_DATA || from + 4 * words > LIST_DATA_END || from & 3 || to >> 16 != 0xf388) {
			stop("entry", entry, from);
		}
		if (i < ENTRIES - 1 && rd(entry + 8) != entry + 16)
			stop("order", entry, rd(entry + 8));
		if (to != 0xf388b000)
			continue;
		if (words != 28 || strip == STRIPS || rd(from) != 0x2003 || rd(from + 8) != 64 || rd(from + 12) != LINE - 64 || rd(from + 16) != 569 ||
		    (rd(from + 20) & ~0x2000u) != 3 || rd(from + 28) != 64 || rd(from + 32) != LINE - 64 || rd(from + 36) != 683)
			stop("strip", strip, from);
		wr(from + 4, ON_BUS(raw) + 64 * strip);
		wr(from + 24, ON_BUS(FIXED) + 64 * strip);
		strip++;
	}
	if (strip != STRIPS)
		stop("strips", strip, STRIPS);
	wr(LIST + 16 * (ENTRIES - 1) + 8, 0);
}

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

int main(int argc, char **argv)
{
	unsigned int raw = argc > 2 ? strtoul(argv[1], 0, 16) : 0, base, t;
	volatile unsigned int *fixed, *colour;
	const char *file = 0;
	int b, open_first = 0, only_first = 0;

	if ((raw != RAW_A && raw != RAW_B) || (argv[2][0] != 'a' && argv[2][0] != 'b'))
		return 2;
	b = argv[2][0] == 'b';
	base = b ? 0xf30b0000 : 0xf30a0000;
	for (int i = 3; i < argc; i++) {
		open_first |= argv[i][0] == 'o';
		only_first |= argv[i][0] == 't';
		if (argv[i][0] == '/')
			file = argv[i];
	}
	if (rd(0xf2a300b0) != 0xf7ffffee || rd(0xf2a30020) != 0x0107030e)
		stop("the clocks of live view are not on", rd(0xf2a300b0), rd(0xf2a30020));
	if (!(rd(0xf0103030) & 1))
		stop("the DMA controller is off", rd(0xf0103030), 0);
	if (rd(0xf3881200) & 1)
		stop("a raw picture is being written", rd(0xf3881200), 0);
	if (file)
		load(file, raw);
	fixed = area(FIXED, FIXED_SIZE);
	colour = area(COLOUR, COLOUR_SIZE);
	mark(fixed, FIXED_SIZE);
	mark(colour, COLOUR_SIZE);
	wr(FILL, FILL_VALUE);
	prepare_list(raw);
	printf("DMA channel 0 before: %x %x %x %x %x, raw engine status %x\n", rd(0xf0103100), rd(0xf0103104), rd(0xf0103108), rd(0xf010310c), rd(0xf0103110), rd(0xf3881000));

	wr(0xf3881000, PASS_DONE);
	SET(colour_fix);
	t = wait_for(0xf3881000, PASS_DONE);
	printf("step 1: %u us, status %x, DMA at entry %d, config %x, corrected picture written %u%%\n", t, rd(0xf3881000), ((int)rd(0xf0103108) - (int)LIST) / 16, rd(0xf0103110), percent_written(fixed, FIXED_SIZE));
	if (!(rd(0xf3881000) & PASS_DONE))
		return 3;
	wr(0xf3881000, PASS_DONE);
	wr(0xf3880034, 0x100);
	if (only_first)
		return 0;

	SET(colour_clock_on);
	printf("clocks: scalers %x %x, output %x %x\n", rd(0xf3400060), rd(0xf3400070), rd(0xf3400110), rd(0xf3400310));
	if (open_first) {
		if (b)
			SET(colour_open_b);
		else
			SET(colour_open_a);
	}
	SET(colour_output);
	wr(base + 0x1000, SCALER_DONE);
	if (b)
		SET(colour_scale_b);
	else
		SET(colour_scale_a);
	t = wait_for(0xf3040004, 2);
	printf("steps 2 and 3: %u us, output unit %x %x, scaler status %x, in port %x, out port %x, colour picture written %u%%\n", t, rd(0xf3040004), rd(0xf3040110), rd(base + 0x1000), rd(base + 0x1200), rd(base + 0x1280),
	       percent_written(colour, COLOUR_SIZE));
	t = rd(0xf3040004) & 2;
	wr(base + 0x1000, SCALER_DONE);
	wr(base + 0x34, 1);
	wr(0xf3040004, 2);
	if (t)
		SET(colour_clock_off);
	return t ? 0 : 4;
}
