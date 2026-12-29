#pragma once
/*
 * What the developed picture still needs before it becomes a file: light that the sensor's gain could not give (tone.h), and less noise. finish_set() says what the next photo needs. If that is nothing, a
 * photo takes no longer than without this file. picture_jpeg() in still.h calls finish_prepare() for the whole picture and then finish_lines() for each band of lines that it encodes.
 *
 * Noise: a point goes towards the average of its neighbours, but not further than a limit, so everything that stands out by more than the limit stays, edges above all, up to the limit itself.
 * For the brightness the neighbours are 5x5 points with the weights 1 4 6 4 1. The noise of the colours is coarser and the eye sees less detail there: their average is that of a cell of 16x8 points and
 * its neighbours, and the limit is higher. All of it is in 16ths of a value, so more light afterwards finds values between the 256.
 * The includer has WIDTH, HEIGHT, copy_lines() and shared.h.
 */
#include "tone.h"

SATURATE2(limit_1, "ssat16", 5)	/* one value of 256 */
SATURATE2(limit_2, "ssat16", 6)
SATURATE2(limit_4, "ssat16", 7)
SATURATE2(limit_8, "ssat16", 8)

enum { FINISH_CORES = 4, ACROSS = WIDTH / 16, DOWN = HEIGHT / 8 };	/* cells */

static struct finish {
	int light;		/* steps */
	int grain;		/* how much against noise, 0 to 3 */
} finish;
static struct tone finish_tone;
static unsigned int (*finish_colours)[ACROSS], (*finish_bright)[ACROSS];	/* average U and V of the cells, times 4. The same for the brightness, both halves alike */

/* For the photo's small copy (small.h). It has no noise. */
static void finish_small(unsigned char *uyvy, unsigned int width, unsigned int lines)
{
	tone_words((unsigned int *)uyvy, width * lines / 2, &finish_tone);
}

static void finish_set(struct finish wanted)
{
	finish = wanted;
	small_finish = finish.light ? finish_small : 0;
	if (finish.light || finish.grain)
		tone_make(&finish_tone, finish.light);
}

/* NOISE_NORMAL and a sensitivity of 1000 is where it begins: below that the developed picture has no more noise than Sony's. */
static int finish_grain(unsigned int noise, unsigned int iso)
{
	int grain = (iso > 900) + (iso > 1800) + (iso > 5700) - (noise == NOISE_LOW);

	return noise == NOISE_OFF || grain < 0 ? 0 : grain;
}

/* Rows of cells: every second line is enough */
static void finish_cells(const volatile unsigned int *p, unsigned int from, unsigned int to)
{
	static unsigned int line[WIDTH / 2];

	for (; from < to; from++) {
		unsigned int *colours = finish_colours[from], *bright = finish_bright[from];

		for (unsigned int y = 0; y < 8; y += 2) {
			const unsigned int *at = line;

			copy_lines(line, p + (from * 8 + y) * (WIDTH / 2), WIDTH * 2);
			for (unsigned int x = 0; x < ACROSS; x++)
				for (int i = 0; i < 8; i++, at++) {
					colours[x] += bytes02(*at);
					bright[x] += bytes13(*at);
				}
		}
		for (unsigned int x = 0; x < ACROSS; x++) {
			colours[x] = (colours[x] + 0x40004) >> 3 & 0x03ff03ff;
			bright[x] = (((bright[x] & 0xffff) + (bright[x] >> 16) + 8) >> 4) * 0x10001;
		}
	}
}

/* Each cell gets 1/4 of the ones beside it, and then of the ones above and below. */
static void finish_smooth(unsigned int (*cells)[ACROSS], unsigned int down)
{
	static unsigned int above[ACROSS];

	for (unsigned int y = 0; y < down; y++) {
		unsigned int before = cells[y][0], here;

		for (unsigned int x = 0; x < ACROSS; x++, before = here) {
			here = cells[y][x];
			cells[y][x] = (before + 2 * here + (x + 1 < ACROSS ? cells[y][x + 1] : here) + 0x20002) >> 2 & 0x3fff3fff;
		}
	}
	memcpy(above, cells[0], sizeof(above));
	for (unsigned int y = 0; y < down; y++)
		for (unsigned int x = 0; x < ACROSS; x++) {
			unsigned int here = cells[y][x];

			cells[y][x] = (above[x] + 2 * here + cells[y + 1 < down ? y + 1 : y][x] + 0x20002) >> 2 & 0x3fff3fff;
			above[x] = here;
		}
}

static void finish_prepare(const volatile unsigned int *p, unsigned int lines)
{
	unsigned int down = lines / 8, each = (down + FINISH_CORES - 1) / FINISH_CORES;
	int child[FINISH_CORES], status;

	if (!finish.grain)
		return;
	finish_colours = mmap(0, 2 * DOWN * sizeof(*finish_colours), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (finish_colours == MAP_FAILED) {
		finish.grain = 0;
		return;
	}
	finish_bright = finish_colours + DOWN;
	for (unsigned int n = 0; n < FINISH_CORES; n++) {
		child[n] = fork();
		if (!child[n]) {
			finish_cells(p, n * each, (n + 1) * each < down ? (n + 1) * each : down);
			_exit(0);
		}
	}
	for (int n = 0; n < FINISH_CORES; n++)
		if (child[n] > 0)
			waitpid(child[n], &status, 0);
	for (int i = 0; i < finish.grain; i++)
		finish_smooth(finish_colours, down);
	finish_smooth(finish_bright, down);
}

/* The brightness of a line, each point 16 times the average of the five around it */
static void finish_across(unsigned int *to, const unsigned int *line)
{
	unsigned int here = bytes13(line[0]), before = (here & 0xffff) * 0x10001;

	for (unsigned int i = 0; i < WIDTH / 2; i++) {
		unsigned int next = i + 1 < WIDTH / 2 ? bytes13(line[i + 1]) : (here >> 16) * 0x10001, left = before >> 16 | here << 16, right = here >> 16 | next << 16;

		to[i] = before + next + 4 * (left + right) + 6 * here;
		before = here;
		here = next;
	}
}

/* One line. across: the results of finish_across() for the two lines above it, itself and the two below. colours: finish_colours at this line's height, times 8, with one more at each end */
static inline __attribute__((always_inline)) void finish_line(unsigned int *line, const unsigned int *const across[5], const unsigned int *colours, const unsigned int *brights, int grain)
{
	const unsigned int *a = across[0], *b = across[1], *c = across[2], *d = across[3], *e = across[4];

	for (unsigned int cell = 0, i = 0; cell <= ACROSS; cell++) {	/* from the middle of one cell to the middle of the next */
		unsigned int end = cell * 8 + 4 < WIDTH / 2 ? cell * 8 + 4 : WIDTH / 2, change = colours[cell + 1] - colours[cell], average = colours[cell] * 8 + change * (cell ? 0 : 4);
		unsigned int change_bright = brights[cell + 1] - brights[cell], wide = brights[cell] * 8 + change_bright * (cell ? 0 : 4);

		for (; i < end; i++, average += change, wide += change_bright) {
			unsigned int bright = bytes13(line[i]) << 4, uv = bytes02(line[i]) << 4;
			unsigned int more = sub2(bright, (a[i] + e[i] + 4 * (b[i] + d[i]) + 6 * c[i]) >> 4 & 0x0fff0fff), tint = sub2(uv, average >> 4 & 0x0fff0fff);

			bright = sub2(bright, grain == 1 ? limit_1(more) : grain == 2 ? limit_2(more) : limit_4(more));
			if (grain == 3)	/* what is left is coarser, like the noise of the colours */
				bright = sub2(bright, limit_1(sub2(bright, wide >> 4 & 0x0fff0fff)));
			uv = sub2(uv, grain == 1 ? limit_2(tint) : grain == 2 ? limit_4(tint) : limit_8(tint));
			line[i] = tone_pair(&finish_tone, bright, add2(uv, finish_tone.rest));
		}
	}
}

/* These lines of the picture, of so many. "band" has a copy of them. Calls for the next lines have to follow. */
static void finish_lines(unsigned int *band, const volatile unsigned int *p, int first, int count, int lines)
{
	static unsigned int across[8][WIDTH / 2], other[WIDTH / 2], colours[ACROSS + 2], brights[ACROSS + 2];
	static int next = -10;

	if (!finish.grain) {
		if (finish.light)
			tone_words(band, count * (WIDTH / 2), &finish_tone);
		return;
	}
	if (next != first + 2)
		next = first - 2;
	for (int y = first; y < first + count; y++, band += WIDTH / 2) {
		const unsigned int *five[5];
		int cell = (y + 4) / 8, part = (y + 4) & 7, below = cell < lines / 8 ? cell : lines / 8 - 1, above = cell ? cell - 1 : 0;

		for (; next <= y + 2; next++) {
			int from = next < 0 ? 0 : next < lines ? next : lines - 1;

			if (from < y || from >= first + count)
				copy_lines(other, p + from * (WIDTH / 2), WIDTH * 2);
			finish_across(across[next & 7], from < y || from >= first + count ? other : band + (from - y) * (WIDTH / 2));
		}
		for (int i = 0; i < 5; i++)
			five[i] = across[(y - 2 + i) & 7];
		for (int x = 0; x < ACROSS; x++)
			colours[x + 1] = finish_colours[above][x] * (8 - part) + finish_colours[below][x] * part;
		colours[0] = colours[1];
		colours[ACROSS + 1] = colours[ACROSS];
		for (int x = 0; x < ACROSS; x++)
			brights[x + 1] = finish_bright[above][x] * (8 - part) + finish_bright[below][x] * part;
		brights[0] = brights[1];
		brights[ACROSS + 1] = brights[ACROSS];
		switch (finish.grain) {
		case 1: finish_line(band, five, colours, brights, 1); break;
		case 2: finish_line(band, five, colours, brights, 2); break;
		default: finish_line(band, five, colours, brights, 3);
		}
	}
}
