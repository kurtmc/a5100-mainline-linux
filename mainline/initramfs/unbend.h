#pragma once
/*
 * The kit lens bends lines near the edge of the picture, at 16 mm by a tenth of the way from the middle to the corner. Sony's software always takes that out, in two halves: across while the raw picture is developed, which its recorded
 * settings do here, too, and down in the hardware that makes its JPEG file, which nothing here uses. So this does the second half: each point comes from a place a little above or below in the developed picture.
 * How far was measured by comparing Sony's own photo with the developed picture it was made from: 0.0458 - 0.1615 r2 + 0.0368 r4 of the way from the middle line, with r2 the square of the distance from the middle, 1 in the corner.
 * What remains is 0.3 lines (tools/unbend_test.c).
 * The includer has still.h's WIDTH, HEIGHT and copy_lines(), and jpeg.h.
 */
#include "bend.h"

enum { PART_WORDS = 16 };	/* the shift is exact at the ends of a part and on a line between them */

static int unbend;	/* how much of the bend at 16 mm there is, BEND_ALL: all. 0: another lens, nothing is changed */

/* The line that has the point x, y of the photo, times 65536. */
static int unbend_from(int x, int y)
{
	int across = 2 * x - (WIDTH - 1), down = 2 * y - (HEIGHT - 1);
	int r2 = ((unsigned int)(across * across + down * down) >> 8) * 1321 >> 13, part;	/* 32768: the corner */

	part = 3002 - (10585 * r2 >> 15) + (2409 * (r2 * r2 >> 15) >> 15);	/* of 65536 */
	return (y << 16) + down * (part * unbend / BEND_ALL) / 2;
}

#ifdef __arm__
static inline unsigned int minus16(unsigned int a, unsigned int b) { unsigned int r; asm("uqsub16 %0, %1, %2" : "=r"(r) : "r"(a), "r"(b)); return r; }
static inline unsigned int limit16(unsigned int a) { unsigned int r; asm("usat16 %0, #8, %1" : "=r"(r) : "r"(a)); return r; }
#else
static inline unsigned int minus16(unsigned int a, unsigned int b)
{
	unsigned int high = a >> 16 > b >> 16 ? (a >> 16) - (b >> 16) : 0, low = (a & 0xffff) > (b & 0xffff) ? (a & 0xffff) - (b & 0xffff) : 0;

	return high << 16 | low;
}
static inline unsigned int limit16(unsigned int a) { return ((a >> 16) > 255 ? 255 : a >> 16) << 16 | ((a & 0xffff) > 255 ? 255 : a & 0xffff); }
#endif

/*
 * "count" lines of the photo, 16 at most, from line y on. p: where its lines begin. lines: how many it has, from the middle of the picture.
 * Each byte is made of four that lie below each other, with the weights of a cubic curve, so that it stays sharp. About 32 instructions for a point: with four cores 0.4 to 0.7 s for a photo (counted, not measured).
 * It goes down before it goes on to the right, because then four lines of the cache are enough for most of the work.
 */
static void unbend_lines(unsigned int *to, const volatile unsigned int *p, int y, int count, int lines)
{
	static const struct { unsigned char above, a, b, below; } weights[16] = { { 0, 64, 0, 0 }, { 2, 64, 2, 0 }, { 3, 62, 5, 0 }, { 4, 60, 9, 1 }, { 4, 56, 14, 2 }, { 5, 52, 19, 2 }, { 5, 47, 25, 3 }, { 4, 41, 31, 4 },
		{ 4, 36, 36, 4 }, { 4, 31, 41, 4 }, { 3, 25, 47, 5 }, { 2, 19, 52, 5 }, { 2, 14, 56, 4 }, { 1, 9, 60, 4 }, { 0, 5, 62, 3 }, { 0, 2, 64, 2 } };
	enum { ROW = WIDTH / 2 };
	const unsigned int *all = (const unsigned int *)p - (HEIGHT - lines) / 2 * ROW;
	int left[16], first = y + (HEIGHT - lines) / 2;

	if (!unbend) {
		copy_lines(to, p + y * ROW, count * ROW * 4);
		return;
	}
	for (int i = 0; i < count; i++)
		left[i] = unbend_from(0, first + i);
	for (int x = 0; x < ROW; x += PART_WORDS) {
		int n = ROW - x < PART_WORDS ? ROW - x : PART_WORDS;

		for (int i = 0; i < count; i++) {
			int from = left[i] + 0x800, right = unbend_from(2 * (x + PART_WORDS), first + i), step = (right - left[i]) / PART_WORDS;
			unsigned int *out = to + i * ROW + x;
			const unsigned int *in = all + x;

			left[i] = right;
			for (int k = 0; k < n; k++, from += step, in++) {
				int line = from < 1 << 16 ? 1 : from >= (HEIGHT - 2) << 16 ? HEIGHT - 3 : from >> 16;
				const unsigned int *a = in + line * ROW;
				unsigned int above = a[-ROW], here = a[0], next = a[ROW], below = a[2 * ROW], w = from >> 12 & 15, even, odd;

				even = minus16(bytes02(here) * weights[w].a + bytes02(next) * weights[w].b + 0x200020, bytes02(above) * weights[w].above + bytes02(below) * weights[w].below);
				odd = minus16(bytes13(here) * weights[w].a + bytes13(next) * weights[w].b + 0x200020, bytes13(above) * weights[w].above + bytes13(below) * weights[w].below);
				*out++ = limit16(even >> 6 & 0x3ff03ff) | limit16(odd >> 6 & 0x3ff03ff) << 8;
			}
		}
	}
}

/* Which lines of the picture unbend_lines() reads for the photo's lines "from" to before "to". All of them are counted from the photo's first one, so in 16:9 the answer can lie outside. */
static void unbend_reach(int *from, int *to, int lines)
{
	const int above = (HEIGHT - lines) / 2;
	int least = *from + above, most = *to - 1 + above;

	for (int x = 0; unbend && x < 3; x++) {	/* the shift is largest in the middle or at the edges */
		int at = x == 2 ? WIDTH + 2 * PART_WORDS : x * WIDTH / 2, a = unbend_from(at, *from + above) >> 16, b = unbend_from(at, *to - 1 + above) >> 16;

		least = a < least ? a : least;
		most = b > most ? b : most;
	}
	if (unbend) {
		least = least < 1 ? 0 : least > HEIGHT - 4 ? HEIGHT - 4 : least - 1;
		most = most < 3 ? 3 : most > HEIGHT - 4 ? HEIGHT - 1 : most + 3;
	}
	*from = least - above;
	*to = most + 1 - above;
}

/* One line for those that only want averages: each part comes from the line nearest to its middle. Costs hardly more than a copy. */
static void unbend_rough(unsigned int *to, const volatile unsigned int *p, int y, int lines)
{
	enum { ROW = WIDTH / 2 };
	int first = (HEIGHT - lines) / 2;

	for (int x = 0; unbend && x < ROW; x += PART_WORDS) {
		int line = (unbend_from(2 * x + PART_WORDS, first + y) + 0x8000) >> 16;

		line = line < 0 ? 0 : line < HEIGHT ? line : HEIGHT - 1;
		copy_lines(to + x, p + (line - first) * ROW + x, (ROW - x < PART_WORDS ? ROW - x : PART_WORDS) * 4);
	}
	if (!unbend)
		copy_lines(to, p + y * ROW, ROW * 4);
}
