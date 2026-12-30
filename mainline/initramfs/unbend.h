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
	return up_to((y << 16) + down * (part * unbend / BEND_ALL) / 2, 1 << 16, (HEIGHT - 3) << 16);	/* there is one more line above it, and two below */
}

/* Four bytes at once: the average, rounded down, and more or less with an end at 255 and at 0 */
#ifdef __arm__
static inline unsigned int half4(unsigned int a, unsigned int b) { unsigned int r; asm("uhadd8 %0, %1, %2" : "=r"(r) : "r"(a), "r"(b)); return r; }
static inline unsigned int more4(unsigned int a, unsigned int b) { unsigned int r; asm("uqadd8 %0, %1, %2" : "=r"(r) : "r"(a), "r"(b)); return r; }
static inline unsigned int less4(unsigned int a, unsigned int b) { unsigned int r; asm("uqsub8 %0, %1, %2" : "=r"(r) : "r"(a), "r"(b)); return r; }
#else
static inline unsigned int half4(unsigned int a, unsigned int b) { return (a & b) + ((a ^ b) >> 1 & 0x7f7f7f7f); }
static inline unsigned int less4(unsigned int a, unsigned int b)
{
	unsigned int r = 0;

	for (unsigned int one = 0xff; one; one <<= 8)
		r |= (a & one) > (b & one) ? (a & one) - (b & one) : 0;
	return r;
}
static inline unsigned int more4(unsigned int a, unsigned int b) { return ~less4(~a, b); }
#endif

/* The value between two lines, "here" and "next", is an average of averages. Then it goes away from the lines around them by a part of the difference, so that it stays sharp. Together these are the weights of a cubic curve, almost.
 * row: how many bytes a line has. The compiler does not know that number, or it would calculate four addresses for each word. Now each of the four numbers takes one instruction. */
#define LINE_AT(a, bytes) (*(const unsigned int *)((const char *)(a) + (bytes)))
#define BETWEEN(value) { \
		unsigned int here = *a, next = LINE_AT(a, row), around = half4(LINE_AT(a, -row), LINE_AT(a, 2 * row)), middle = half4(here, next), is = value; \
		*to++ = less4(more4(is, less4(is, around) >> 3 & 0x1f1f1f1f), less4(around, is) >> 3 & 0x1f1f1f1f); \
		a++; \
	}
#define BETWEEN_2(value) BETWEEN(value) BETWEEN(value) break;

/* n words of one line, an even number. The first ones come from the line "from" / 65536 below a, the next ones from "step" further down. Two words at a time come from the same place, to an eighth of a line. */
static inline __attribute__((always_inline)) void unbend_part(unsigned int *to, const unsigned int *a, int n, int from, int step)
{
	int row = WIDTH * 2;

	asm("" : "+r"(row));
	for (; n > 0; n -= 2, from += step) {
		const unsigned int *next_two = a + 2;

		a = &LINE_AT(a, (from >> 16) * row);
		asm("" : "+r"(a));
		switch (from >> 13 & 7) {
		case 0: *to++ = *a++; *to++ = *a++; break;
		case 1: BETWEEN_2(half4(here, half4(here, middle)))
		case 2: BETWEEN_2(half4(here, middle))
		case 3: BETWEEN_2(half4(middle, half4(here, middle)))
		case 4: BETWEEN_2(middle)
		case 5: BETWEEN_2(half4(middle, half4(next, middle)))
		case 6: BETWEEN_2(half4(next, middle))
		default: BETWEEN_2(half4(next, half4(next, middle)))
		}
		a = next_two;
	}
}

/* Lines that finish.h needs before their turn. They cost as much as any other, so they are kept until then. */
static struct { int line; unsigned int is[WIDTH / 2]; } unbend_kept[2];	/* line: + 1, 0: nothing */

/*
 * "count" lines of the photo, 16 at most, from line y on. p: where its lines begin. lines: how many it has, from the middle of the picture.
 * This goes down before it goes on to the right, because then a few lines of the cache are enough. About 11 instructions for a point (counted with qemu) and little more memory than the picture has:
 * 0.4 s for a photo on three cores by the numbers in docs/hardware.md, not measured.
 */
static void unbend_lines(unsigned int *to, const volatile unsigned int *p, int y, int count, int lines)
{
	enum { ROW = WIDTH / 2 };
	const unsigned int *all = (const unsigned int *)p - (HEIGHT - lines) / 2 * ROW;
	int left[16], first;

	for (; count && unbend_kept[y & 1].line == y + 1; y++, count--, to += ROW) {
		copy_lines(to, unbend_kept[y & 1].is, ROW * 4);
		unbend_kept[y & 1].line = 0;
	}
	if (!unbend) {
		copy_lines(to, p + y * ROW, count * ROW * 4);
		return;
	}
	first = y + (HEIGHT - lines) / 2;
	for (int i = 0; i < count; i++)
		left[i] = unbend_from(0, first + i);
	for (int x = 0; x < ROW; x += PART_WORDS) {
		int n = ROW - x < PART_WORDS ? ROW - x : PART_WORDS;

		for (int i = 0; i < count; i++) {
			int from = left[i], right = unbend_from(2 * (x + PART_WORDS), first + i), step = (right - from) * 2 / PART_WORDS;

			__builtin_prefetch(all + ((right >> 16) + 2) * ROW + x + PART_WORDS);	/* the next part's last line. The others are there already */
			__builtin_prefetch(all + ((right >> 16) + 2) * ROW + x + PART_WORDS + 8);
			left[i] = right;
			unbend_part(to + i * ROW + x, all + x, n, from + step / 2 + (1 << 12), step);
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

/* Line y, before its turn. It stays valid until the one after the next is asked for. */
static const unsigned int *unbend_ahead(const volatile unsigned int *p, int y, int lines)
{
	if (unbend_kept[y & 1].line != y + 1) {
		unbend_kept[y & 1].line = 0;
		unbend_lines(unbend_kept[y & 1].is, p, y, 1, lines);
		unbend_kept[y & 1].line = y + 1;
	}
	return unbend_kept[y & 1].is;
}

static void unbend_forget(void)
{
	unbend_kept[0].line = unbend_kept[1].line = 0;
}

/* One line for those that only want averages: each part comes from the line nearest to its middle. Costs hardly more than a copy. */
static void unbend_rough(unsigned int *to, const volatile unsigned int *p, int y, int lines)
{
	enum { ROW = WIDTH / 2 };
	int first = (HEIGHT - lines) / 2;

	for (int x = 0; unbend && x < ROW; x += PART_WORDS) {
		int line = (unbend_from(2 * x + PART_WORDS, first + y) + 0x8000) >> 16;

		copy_lines(to + x, p + (line - first) * ROW + x, (ROW - x < PART_WORDS ? ROW - x : PART_WORDS) * 4);
	}
	if (!unbend)
		copy_lines(to, p + y * ROW, ROW * 4);
}
