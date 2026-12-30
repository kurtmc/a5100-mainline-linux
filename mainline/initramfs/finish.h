#pragma once
/*
 * What the developed picture still needs before it becomes a file: light that the sensor's gain could not give (tone.h), and less noise. finish_set() says what the next photo needs. If that is nothing, a
 * photo takes no longer than without this file. picture_jpeg() in still.h has finish_prepare() called for the whole picture and then finish_lines() for each band of lines that it encodes.
 *
 * Noise: a point goes towards the average of its neighbours, but not further than a limit, so everything that stands out by more than the limit stays, edges above all, up to the limit itself.
 * For the brightness the neighbours are 5x5 points with the weights 1 4 6 4 1. The noise of the colours is coarser and the eye sees less detail there: their average is that of a cell of 16x8 points and
 * its neighbours, and the limit is higher. All of it is in 16ths of a value, so more light afterwards finds values between the 256.
 *
 * Dark parts (D-Range Optimizer): each point gets more light, the darker its surroundings are. So a dark part becomes brighter as a whole and keeps its contrast. "Surroundings" is a filter that follows
 * edges (a guided filter, He and others 2010): within 16x32 cells, brightness = slope * point + offset fits best. Where these cells have no edge the slope is almost 0 and the offset their average.
 * The developed picture is only read through unbend.h, so everything here knows straight lines only, and picture_jpeg() has to call unbend_lines() for a band before finish_band().
 * The includer has WIDTH, HEIGHT, unbend.h and decide.h.
 */
#include "tone.h"

SATURATE2(limit_1, "ssat16", 5)	/* one value of 256 */
SATURATE2(limit_2, "ssat16", 6)
SATURATE2(limit_4, "ssat16", 7)
SATURATE2(limit_8, "ssat16", 8)

enum { LIFT_AUTO = -1, LIFT_AUTO_MOST = 500 };
enum { FINISH_CORES = 4, ACROSS = WIDTH / 16, DOWN = HEIGHT / 8 };	/* cells */

static struct finish {
	int light;		/* steps */
	int gain;		/* what the sensor and "light" give together, in steps */
	int grain;		/* how much against noise, 0 to 3 */
	int lift;		/* steps more light for dark parts, or LIFT_AUTO */
	int around;		/* somebody else needs finish_around */
} finish;
static struct tone finish_tone, finish_lifted;
static unsigned short finish_part[256];		/* how much of the lift, of 256, where the surroundings are this bright */
static unsigned int (*finish_colours)[ACROSS], (*finish_bright)[ACROSS];	/* average U and V of the cells, times 4. The same for the brightness, both halves alike */
static unsigned int (*finish_around)[ACROSS];	/* slope (256: 1) and offset for the surroundings */
static unsigned int finish_down;		/* rows of cells */

static void finish_set(struct finish wanted)
{
	finish = wanted;
	if (finish.light || finish.grain || finish.lift || finish.around)
		tone_make(&finish_tone, finish.light, finish.gain);
}

/* NOISE_NORMAL and a sensitivity of 1000 is where it begins: below that the developed picture has no more noise than Sony's. */
static int finish_grain(unsigned int noise, unsigned int iso)
{
	int grain = (iso > 900) + (iso > 1800) + (iso > 5700) - (noise == NOISE_LOW);

	return noise == NOISE_OFF || grain < 0 ? 0 : grain;
}

/* What the next photo needs. range: DRO, 1 to 5 as Sony counts, 6: Auto */
static struct finish finish_for(unsigned int noise, unsigned int range, int gain)
{
	static const short lifts[] = { 0, 200, 350, 500, 650, 800, LIFT_AUTO };
	int lift = range < sizeof(lifts) / sizeof(*lifts) ? lifts[range] : 0;

	return (struct finish){ gain_beyond(gain), gain, finish_grain(noise, ISO(gain + (lift == LIFT_AUTO ? LIFT_AUTO_MOST : lift) / 2)), lift };	/* where there is more light, there is more noise */
}

/* Rows of cells: every second line is enough */
static void finish_cells(const volatile unsigned int *p, unsigned int from, unsigned int to)
{
	static unsigned int line[WIDTH / 2];

	for (; from < to; from++) {
		unsigned int *colours = finish_colours[from], *bright = finish_bright[from];

		for (unsigned int y = 0; y < 8; y += 2) {
			const unsigned int *at = line;

			unbend_rough(line, p, from * 8 + y, finish_down * 8);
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

/* Each cell gets the average of 16x32 cells around it. mask: which bits of a sum of 16, or of 32, divided by that many, belong to the result */
static void finish_box(unsigned int (*cells)[ACROSS], unsigned int down, unsigned int mask, unsigned int half)
{
	static unsigned int sums[ACROSS], row[ACROSS], window[32][ACROSS];

	for (unsigned int y = 0; y < down; y++) {
		unsigned int *line = cells[y], sum = 8 * half;

		for (int x = -8; x < 8; x++)
			sum += line[x < 0 ? 0 : x];
		memcpy(row, line, sizeof(row));
		for (unsigned int x = 0; x < ACROSS; x++) {
			line[x] = sum >> 4 & mask;
			sum += row[x + 8 < ACROSS ? x + 8 : ACROSS - 1] - row[x < 8 ? 0 : x - 8];
		}
	}
	for (unsigned int x = 0; x < ACROSS; x++)
		sums[x] = 16 * half;
	for (int y = -16; y < 16; y++) {
		memcpy(window[y & 31], cells[y < 0 ? 0 : y], sizeof(row));
		for (unsigned int x = 0; x < ACROSS; x++)
			sums[x] += window[y & 31][x];
	}
	for (unsigned int y = 0; y < down; y++) {	/* window: the 32 rows that the sums have */
		const unsigned int *next = y + 16 < down ? cells[y + 16] : window[(down - 1) & 31];

		memcpy(row, next, sizeof(row));
		for (unsigned int x = 0; x < ACROSS; x++) {
			unsigned int *old = &window[(y + 16) & 31][x];

			cells[y][x] = sums[x] >> 5 & mask;
			sums[x] += row[x] - *old;
			*old = row[x];
		}
	}
}

/* finish_around from finish_bright */
static void finish_look_around(unsigned int down)
{
	static unsigned int squares[DOWN * ACROSS];
	const unsigned int *bright = *finish_bright;
	unsigned int *around = *finish_around;

	for (unsigned int i = 0; i < down * ACROSS; i++) {
		around[i] = finish.around ? finish_tone.bright[(bright[i] & 0xffff) * 4] * 4u : bright[i] & 0xffff;	/* for others: after the light */
		squares[i] = around[i] * around[i];
	}
	finish_box(finish_around, down, ~0, 1);
	finish_box((unsigned int (*)[ACROSS])squares, down, ~0, 1);
	for (unsigned int i = 0; i < down * ACROSS; i++) {
		unsigned int mean = around[i], differ = squares[i] > mean * mean ? squares[i] - mean * mean : 0, slope = divide(differ * 256, differ + 100 * 100);	/* 100: 25 values, more is an edge */

		around[i] = slope | (mean * (256 - slope) >> 10) << 16;
	}
	finish_box(finish_around, down, 0x01ff01ff, 0x10001);
}

/* DRO Auto: as much as the smaller of two parts of the picture, the dark one and the bright one, asks for. An eighth of the picture is enough for all of it. */
static int finish_auto(unsigned int down)
{
	const unsigned int *cells = *finish_bright;
	unsigned int dark = 0, bright = 0, least;

	for (unsigned int i = 0; i < down * ACROSS; i++) {
		unsigned int v = finish_tone.bright[(cells[i] & 0xffff) * 4];

		dark += v < 50;
		bright += v > 170;
	}
	least = divide((dark < bright ? dark : bright) * 8 * 256, down * ACROSS);
	return LIFT_AUTO_MOST * (least < 256 ? least : 256) >> 8;
}

/* The lift ends where the surroundings are brighter than grey (150). */
static void finish_lift(void)
{
	tone_make(&finish_lifted, finish.light + finish.lift, finish.gain);
	for (unsigned int i = 0; i < 256; i++) {
		int bright = finish_tone.bright[i * 16];

		finish_part[i] = bright < 24 ? 256 : bright > 152 ? 0 : (152 - bright) * 2;
	}
}

static void finish_small(unsigned char *uyvy, unsigned int width, unsigned int lines);

/* Each core does a part of the rows. */
static void finish_cores(void (*work)(const volatile unsigned int *p, unsigned int from, unsigned int to), const volatile unsigned int *p, unsigned int count)
{
	unsigned int each = (count + FINISH_CORES - 1) / FINISH_CORES;
	int child[FINISH_CORES], status;

	for (unsigned int n = 0; n < FINISH_CORES; n++) {
		child[n] = fork();
		if (!child[n]) {
			work(p, n * each, (n + 1) * each < count ? (n + 1) * each : count);
			_exit(0);
		}
	}
	for (int n = 0; n < FINISH_CORES; n++)
		if (child[n] > 0)
			waitpid(child[n], &status, 0);
}

static void finish_prepare(const volatile unsigned int *p, unsigned int lines)
{
	unsigned int down = finish_down = lines / 8;

	small_finish = finish.light || finish.lift ? finish_small : 0;
	if (!finish.grain && !finish.lift && !finish.around)
		return;
	finish_colours = mmap(0, 3 * DOWN * sizeof(*finish_colours), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (finish_colours == MAP_FAILED) {
		finish.grain = finish.lift = 0;
		return;
	}
	finish_bright = finish_colours + DOWN;
	finish_around = finish_bright + DOWN;
	finish_cores(finish_cells, p, down);
	for (int i = 0; i < finish.grain; i++)
		finish_smooth(finish_colours, down);
	finish_smooth(finish_bright, down);
	if (finish.lift == LIFT_AUTO)
		finish.lift = finish_auto(down);
	if (finish.lift)
		finish_lift();
	if (finish.lift || finish.around)
		finish_look_around(down);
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

/* tone_pair() with the lift. around: slope and offset of the surroundings, times 64 */
static inline unsigned int finish_pair(unsigned int bright, unsigned int uv, unsigned int around)
{
	unsigned int a = bright & 0xffff, b = bright >> 16, mean = (a + b) >> 5, here = ((around & 0xffff) * mean >> 14) + (around >> 22), part = finish_part[here < 255 ? here : 255];
	unsigned int is = finish_tone.bright[a] | (unsigned int)finish_tone.bright[b] << 16, lifted = finish_lifted.bright[a] | (unsigned int)finish_lifted.bright[b] << 16;
	unsigned int rest = finish_tone.rest + ((finish_lifted.rest - finish_tone.rest) * part >> 8 & 0x001f001f);
	int colour = finish_tone.colour[mean] * (256 - part) + finish_lifted.colour[mean] * part;

	return ((lifted * part + is * (256 - part)) & 0xff00ff00) | tone_colour(uv + rest, colour >> 8);
}

/* One line. across: the results of finish_across() for the two lines above it, itself and the two below. colours: finish_colours at this line's height, times 8, with one more at each end */
static inline __attribute__((always_inline)) void finish_line(unsigned int *line, const unsigned int *const across[5], const unsigned int *colours, const unsigned int *brights, const unsigned int *arounds, int grain, int lift)
{
	const unsigned int *a = across[0], *b = across[1], *c = across[2], *d = across[3], *e = across[4];

	for (unsigned int cell = 0, i = 0; cell <= ACROSS; cell++) {	/* from the middle of one cell to the middle of the next */
		unsigned int end = cell * 8 + 4 < WIDTH / 2 ? cell * 8 + 4 : WIDTH / 2, change = colours[cell + 1] - colours[cell], average = colours[cell] * 8 + change * (cell ? 0 : 4);
		unsigned int change_bright = brights[cell + 1] - brights[cell], wide = brights[cell] * 8 + change_bright * (cell ? 0 : 4);

		unsigned int change_around = arounds[cell + 1] - arounds[cell], around = arounds[cell] * 8 + change_around * (cell ? 0 : 4);

		for (; i < end; i++, average += change, wide += change_bright, around += change_around) {
			unsigned int bright = bytes13(line[i]) << 4, uv = bytes02(line[i]) << 4, more, tint;

			if (!grain) {
				line[i] = finish_pair(bright, uv, around);
				continue;
			}
			more = sub2(bright, (a[i] + e[i] + 4 * (b[i] + d[i]) + 6 * c[i]) >> 4 & 0x0fff0fff);
			tint = sub2(uv, average >> 4 & 0x0fff0fff);

			bright = sub2(bright, grain == 1 ? limit_1(more) : grain == 2 ? limit_2(more) : limit_4(more));
			if (grain == 3)	/* what is left is coarser, like the noise of the colours */
				bright = sub2(bright, limit_1(sub2(bright, wide >> 4 & 0x0fff0fff)));
			uv = sub2(uv, grain == 1 ? limit_2(tint) : grain == 2 ? limit_4(tint) : limit_8(tint));
			line[i] = lift ? finish_pair(bright, uv, around) : tone_pair(&finish_tone, bright, add2(uv, finish_tone.rest));
		}
	}
}

/* For the photo's small copy (small.h). It has no noise. */
static void finish_small(unsigned char *uyvy, unsigned int width, unsigned int lines)
{
	unsigned int *p = (unsigned int *)uyvy;

	if (!finish.lift && !finish.around)
		return tone_words(p, width * lines / 2, &finish_tone);
	for (unsigned int y = 0; y < lines; y++)	/* one point is 25 of the photo */
		for (unsigned int x = 0; x < width; x += 2, p++)
			*p = finish_pair(bytes13(*p) << 4, bytes02(*p) << 4, finish_around[y * 25 / 8 < finish_down ? y * 25 / 8 : finish_down - 1][x * 25 / 16] << 6);
}

/* A row of cells for a line that is "part" eighths of the way from one to the next, times 8 */
static void finish_between(unsigned int *to, const unsigned int *above, const unsigned int *below, int part)
{
	for (int x = 0; x < ACROSS; x++)
		to[x + 1] = above[x] * (8 - part) + below[x] * part;
	to[0] = to[1];
	to[ACROSS + 1] = to[ACROSS];
}

/* These lines of the picture, of so many. "band" has a copy of them. Calls for the next lines have to follow. */
static void finish_lines(unsigned int *band, const volatile unsigned int *p, int first, int count, int lines)
{
	static unsigned int across[8][WIDTH / 2], other[WIDTH / 2], colours[ACROSS + 2], brights[ACROSS + 2], arounds[ACROSS + 2];
	static int next = -10;

	if (!finish.grain && !finish.lift) {
		if (finish.light)
			tone_words(band, count * (WIDTH / 2), &finish_tone);
		return;
	}
	if (next != first + 2)
		next = first - 2;
	for (int y = first; y < first + count; y++, band += WIDTH / 2) {
		const unsigned int *five[5];
		int cell = (y + 4) / 8, part = (y + 4) & 7, below = cell < lines / 8 ? cell : lines / 8 - 1, above = cell ? cell - 1 : 0;

		for (; finish.grain && next <= y + 2; next++) {
			int from = next < 0 ? 0 : next < lines ? next : lines - 1;

			if (from < y || from >= first + count)
				unbend_lines(other, p, from, 1, lines);
			finish_across(across[next & 7], from < y || from >= first + count ? other : band + (from - y) * (WIDTH / 2));
		}
		for (int i = 0; i < 5; i++)
			five[i] = across[(y - 2 + i) & 7];
		if (finish.grain)
			finish_between(colours, finish_colours[above], finish_colours[below], part);
		if (finish.grain == 3)
			finish_between(brights, finish_bright[above], finish_bright[below], part);
		if (finish.lift)
			finish_between(arounds, finish_around[above], finish_around[below], part);
		switch (finish.grain + 4 * !!finish.lift) {
		case 1: finish_line(band, five, colours, brights, arounds, 1, 0); break;
		case 2: finish_line(band, five, colours, brights, arounds, 2, 0); break;
		case 3: finish_line(band, five, colours, brights, arounds, 3, 0); break;
		case 4: finish_line(band, five, colours, brights, arounds, 0, 1); break;
		case 5: finish_line(band, five, colours, brights, arounds, 1, 1); break;
		case 6: finish_line(band, five, colours, brights, arounds, 2, 1); break;
		default: finish_line(band, five, colours, brights, arounds, 3, 1);
		}
	}
}
