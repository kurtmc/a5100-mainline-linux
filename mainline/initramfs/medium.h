#pragma once
/*
 * The photo in Sony's image size M: 4240x2832 points from 6000x4000, or 4240x2384 from the 3376 lines in the middle. still.h includes this, tools/queue_test.c compares it with exact maths.
 * Each new point is the mean of the 1.41 x 1.41 old ones that it covers, so nothing between two points gets lost. That takes about 40 instructions for a new point, 0.3 s for a photo on three cores.
 */
#define MEDIUM_WIDTH	4240
#define MEDIUM_HEIGHT	2832
#define MEDIUM_16_9	2384

/* What a new point or line covers: old ones from "at" on, so many 64ths of each */
struct cover { unsigned short at; unsigned char part[3]; };

/* Number "number" of "new" ones, which cover "old" ones */
static struct cover cover_of(unsigned int number, unsigned int old, unsigned int new)
{
	const unsigned int step = divide(old << 16, new), from = number * step + divide(number * ((old << 16) - step * new), new), first = 65536 - (from & 65535), part = divide(64 << 24, step), half = 1 << 23;
	struct cover c = { from >> 16, { (first * part + half) >> 24, step - first < 65536 ? 0 : (65536 * part + half) >> 24 } };

	if (!c.part[1])
		c.part[1] = 64 - c.part[0];
	c.part[2] = 64 - c.part[0] - c.part[1];
	return c;
}

/* The mean of up to three bytes that are "by" bytes apart */
static inline unsigned int covered(const unsigned char *old, unsigned int by, struct cover c)
{
	old += c.at * by;
	return (old[0] * c.part[0] + old[by] * c.part[1] + (c.part[2] ? old[2 * by] * c.part[2] : 0) + 32) >> 6;
}

/* 8 lines of the new picture from line "line" on */
static void medium_lines(unsigned int *to, const volatile unsigned int *picture, unsigned int line, unsigned int high)
{
	static struct cover across[MEDIUM_WIDTH];
	static unsigned int band[14 * WIDTH / 2], sum[WIDTH / 2];
	const unsigned int from = high == MEDIUM_16_9 ? LINES_16_9 : HEIGHT, first = cover_of(line, from, high).at, lines = from - first;

	if (!across[0].part[0])
		for (unsigned int x = 0; x < MEDIUM_WIDTH; x++)
			across[x] = cover_of(x, WIDTH, MEDIUM_WIDTH);
	copy_lines(band, picture + first * (WIDTH / 2), (lines < 14 ? lines : 14) * WIDTH * 2);
	for (unsigned int y = line; y < line + 8; y++) {
		const struct cover down = cover_of(y, from, high);
		const unsigned int *a = band + (down.at - first) * (WIDTH / 2), *b = a + WIDTH / 2, *c = down.part[2] ? b + WIDTH / 2 : b;
		const unsigned char *old = (const unsigned char *)sum;

		for (unsigned int x = 0; x < WIDTH / 2; x++) {
			unsigned int colour = bytes02(a[x]) * down.part[0] + bytes02(b[x]) * down.part[1] + bytes02(c[x]) * down.part[2] + 0x200020;
			unsigned int light = bytes13(a[x]) * down.part[0] + bytes13(b[x]) * down.part[1] + bytes13(c[x]) * down.part[2] + 0x200020;

			sum[x] = (colour >> 6 & 0xff00ff) | (light << 2 & 0xff00ff00);
		}
		for (unsigned int x = 0; x < MEDIUM_WIDTH; x += 2)	/* U Y V Y: one colour for two points */
			*to++ = covered(old, 4, across[x / 2]) | covered(old + 1, 2, across[x]) << 8 | covered(old + 2, 4, across[x / 2]) << 16 | covered(old + 1, 2, across[x + 1]) << 24;
	}
}
