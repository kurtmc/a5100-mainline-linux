#pragma once
/*
 * The photo in Sony's image size M: 4240x2832 points from 6000x4000, or 4240x2384 from the 3376 lines in the middle. still.h includes this, tools/queue_test.c compares it with exact maths.
 * Each new point is the mean of the 1.41 x 1.41 old ones that it covers, so nothing between two points gets lost. That takes 57 instructions for a new point (counted, not measured): half a second for a photo on three cores.
 */
#define MEDIUM_WIDTH	4240
#define MEDIUM_HEIGHT	2832
#define MEDIUM_16_9	2384

/* What a new point or line covers: three old ones from "at" on, so many 64ths of each. The last part can be 0. */
struct cover { unsigned short part[3], at; };

/* Number "number" of "new" ones, which cover "old" ones */
static struct cover cover_of(unsigned int number, unsigned int old, unsigned int new)
{
	const unsigned int step = divide(old << 16, new), from = number * step + divide(number * ((old << 16) - step * new), new), first = 65536 - (from & 65535), part = divide(64 << 24, step), half = 1 << 23;
	const unsigned int a = (first * part + half) >> 24, b = step - first < 65536 ? 64 - a : (65536 * part + half) >> 24;

	return (struct cover){ { a, b, 64 - a - b }, from >> 16 };
}

/* A line of old points, but as high as a new one */
static void medium_down(unsigned int *to, const unsigned int *a, struct cover c)
{
	const unsigned int *b = a + WIDTH / 2, *third = b + WIDTH / 2, p = c.part[0], q = c.part[1], r = c.part[2];

	for (const unsigned int *end = b; !r && a < end; a++, b++) {	/* more than half of the lines */
		unsigned int colour = bytes02(*a) * p + bytes02(*b) * q + 0x200020, light = bytes13(*a) * p + bytes13(*b) * q + 0x200020;

		*to++ = (colour >> 6 & 0xff00ff) | (light << 2 & 0xff00ff00);
	}
	for (const unsigned int *end = a + WIDTH / 2; r && a < end; a++, b++, third++) {
		unsigned int colour = bytes02(*a) * p + bytes02(*b) * q + bytes02(*third) * r + 0x200020, light = bytes13(*a) * p + bytes13(*b) * q + bytes13(*third) * r + 0x200020;

		*to++ = (colour >> 6 & 0xff00ff) | (light << 2 & 0xff00ff00);
	}
}

/* The mean of three bytes that are "by" bytes apart */
static inline unsigned int covered(const unsigned char *old, unsigned int by, const struct cover *c)
{
	old += c->at * by;
	return (old[0] * c->part[0] + old[by] * c->part[1] + old[2 * by] * c->part[2] + 32) >> 6;
}

/* 8 lines of the new picture from line "line" on, like lines_read() in still.h */
static void lines_read_medium(unsigned int *to, const volatile unsigned int *picture, unsigned int line, unsigned int from)
{
	static struct cover across[MEDIUM_WIDTH];
	static unsigned int band[14 * WIDTH / 2], low[WIDTH / 2 + 1];
	const unsigned int high = from == LINES_16_9 ? MEDIUM_16_9 : MEDIUM_HEIGHT, first = cover_of(line, from, high).at, lines = from - first < 14 ? from - first : 14;
	const unsigned char *old = (const unsigned char *)low;

	if (!across[0].part[0])
		for (unsigned int x = 0; x < MEDIUM_WIDTH; x++)
			across[x] = cover_of(x, WIDTH, MEDIUM_WIDTH);
	copy_lines(band, picture + first * (WIDTH / 2), lines * WIDTH * 2);
	finish_band(band, picture, first, lines, from);
	for (unsigned int y = line; y < line + 8; y++) {
		const struct cover down = cover_of(y, from, high), *colour = across;

		medium_down(low, band + (down.at - first) * (WIDTH / 2), down);
		for (const struct cover *light = across; light < across + MEDIUM_WIDTH; light += 2, colour++)	/* U Y V Y: one colour for two points */
			*to++ = covered(old, 4, colour) | covered(old + 1, 2, light) << 8 | covered(old + 2, 4, colour) << 16 | covered(old + 1, 2, light + 1) << 24;
	}
}
