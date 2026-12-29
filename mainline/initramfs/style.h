#pragma once
/*
 * The look of a photo and of live view: Sony's Creative Styles with contrast, saturation and sharpness, and those Picture Effects that need no more than a table for the brightness, eight factors for the colours,
 * the points next to each other and the distance from the middle.
 *
 * Every look is a row in "looks". style_make() makes tables from it and from what the photographer set. style_line() gives them to a line of U Y V Y, full range: the same function for the photo (photo_styled in still.h) and
 * for live view (style_live), so both look the same. tools/style_test.c checks that. It takes 28 instructions for two points, 32 more with sharpness, 23 more with dark corners.
 */
#include "divide.h"
#include "../android/camera/shared.h"

enum { STYLES = 6, STYLE_SHARP_LEAST = -4, STYLE_SHARP_MOST = 5 };

/* In percent, except the sharpness (the photographer's steps) and the brightness from 0 to 255 */
struct look_row {
	short sharp, contrast, lighter;	/* lighter: the middle, not black and white */
	short black, white;		/* what they become. Outside of 0 to 255 the ends are cut off */
	short levels, coarse;		/* so many steps of brightness, and steps of this size (a power of 2) in the colours, only without sharp and corners. 0: all */
	short tint_u, tint_v;		/* more blue, more red */
	short corners;			/* how much darker the middle of the left and right edge is */
	short colour[8];		/* how much of each. Colours between two of them get something between. Skin is orange, leaves are between yellow and green, the sky is the last one */
};
#define EACH(n) { n, n, n, n, n, n, n, n }
static const struct look_row looks[] = {
	/* sharp contrast lighter black white levels coarse  u   v  corners   blue magenta red orange yellow green cyan sky */
	{  0,    0,   0,    0, 255,  0,  0,    0,   0,   0, EACH(100) },	/* Standard */
	{  1,   22,   0,    0, 255,  0,  0,    0,   0,   0, { 130, 125, 128, 118, 125, 130, 130, 130 } },	/* Vivid */
	{ -1,  -14,   8,    0, 255,  0,  0,    0,   0,   0, { 98, 96, 94, 94, 96, 98, 98, 98 } },	/* Portrait */
	{  1,   26,   0,    0, 255,  0,  0,    0,   0,   0, { 128, 108, 112, 108, 125, 138, 130, 134 } },	/* Landscape */
	{  0,   12,   0,    0, 255,  0,  0,   -9,   7,   0, { 100, 120, 138, 138, 125, 95, 95, 95 } },	/* Sunset */
	{  0,    0,   0,    0, 255,  0,  0,    0,   0,   0, EACH(0) },	/* Black and white */

	{ -2,   30,  15,    0, 255,  0,  0,    0,   0,  58, EACH(118) },	/* Toy Camera */
	{ -2,   30,  15,    0, 255,  0,  0,   10,  -8,  58, EACH(112) },	/* cool */
	{ -2,   30,  15,    0, 255,  0,  0,  -12,   8,  58, EACH(112) },	/* warm */
	{ -2,   30,  15,    0, 255,  0,  0,   -7, -11,  58, EACH(112) },	/* green */
	{ -2,   30,  15,    0, 255,  0,  0,    6,  12,  58, EACH(112) },	/* magenta */
	{  1,   30,   0,    0, 255,  0,  0,    0,   0,   0, EACH(170) },	/* Pop Color */
	{  0,   60,   0,    0, 255,  4, 64,    0,   0,   0, EACH(260) },	/* Posterization */
	{  0,    0,   0,    0, 255,  2,  0,    0,   0,   0, EACH(0) },	/* the same, black and white */
	{ -1,  -20,   0,   30, 238,  0,  0,  -17,   9,   0, EACH(62) },	/* Retro Photo */
	{ -1,  -20,  72,   10, 255,  0,  0,    3,  -1,   0, EACH(88) },	/* Soft High-key */
	{  0,    0,   0,    0, 255,  0,  0,    0,   0,   0, { 0, 40, 125, 40, 0, 0, 0, 0 } },	/* Partial Color: red */
	{  0,    0,   0,    0, 255,  0,  0,    0,   0,   0, { 0, 0, 0, 0, 20, 130, 40, 0 } },	/* green */
	{  0,    0,   0,    0, 255,  0,  0,    0,   0,   0, { 115, 0, 0, 0, 0, 0, 30, 115 } },	/* blue */
	{  0,    0,   0,    0, 255,  0,  0,    0,   0,   0, { 0, 0, 0, 20, 125, 0, 0, 0 } },	/* yellow */
	{  1,   70,   0,  -45, 300,  0,  0,    0,   0,   0, EACH(0) },	/* High Contrast Mono. */
};
enum { EFFECTS = sizeof(looks) / sizeof(*looks) - STYLES };

struct style {
	unsigned char tone[256];
	struct { unsigned int u, v; } factor[8];	/* of U and of V, for the new U and the new V. Which of the eight: style_line() */
	unsigned int coarse;
	int tint_u, tint_v;
	unsigned int sharp;	/* factors of a point and of the four next to it. 0: leave that out */
	unsigned int corners;	/* 0: leave that out */
};
#define STYLE_ONE	8192	/* the factor 1 */
#define STYLE_GREY	(128 * STYLE_ONE + STYLE_ONE / 2)	/* and half, to round */
#define STYLE_PAIR(low, high) (((unsigned int)(low) & 0xffff) | (unsigned int)(high) << 16)

/* Two numbers of 16 bits in one word. style_colour: U and V, grey is 0. style_squares: U * U - V * V. style_add: a and both Y */
#ifdef __arm__
static inline int style_squares(unsigned int a) { int r; __asm__("smusd %0, %1, %1" : "=r"(r) : "r"(a)); return r; }
static inline unsigned int style_add(unsigned int a, unsigned int w) { unsigned int r; __asm__("uxtab16 %0, %1, %2, ror #8" : "=r"(r) : "r"(a), "r"(w)); return r; }
static inline unsigned int style_colour(unsigned int w) { unsigned int r; __asm__("sxtb16 %0, %1" : "=r"(r) : "r"(w ^ 0x800080)); return r; }
static inline int style_sum(unsigned int a, unsigned int b, int c) { int r; __asm__("smlad %0, %1, %2, %3" : "=r"(r) : "r"(a), "r"(b), "r"(c)); return r; }
static inline unsigned int style_bytes(unsigned int a) { unsigned int r; __asm__("usat16 %0, #8, %1" : "=r"(r) : "r"(a)); return r; }
#else
static inline unsigned int style_colour(unsigned int w) { return (((w & 255) - 128) & 0xffff) | ((w >> 16 & 255) - 128) << 16; }
static inline int style_squares(unsigned int a) { return (short)a * (short)a - (short)(a >> 16) * (short)(a >> 16); }
static inline unsigned int style_add(unsigned int a, unsigned int w) { return a + (w >> 8 & 0xff00ff); }
static inline int style_sum(unsigned int a, unsigned int b, int c) { return (short)a * (short)b + (short)(a >> 16) * (short)(b >> 16) + c; }
static inline unsigned int style_bytes(unsigned int a) { int l = (short)a, h = (short)(a >> 16); return (l < 0 ? 0 : l > 255 ? 255 : l) | (unsigned int)(h < 0 ? 0 : h > 255 ? 255 : h) << 16; }
#endif

static int style_between(int v, int least, int most) { return v < least ? least : v > most ? most : v; }

/* Returns 0 if the look is Standard and nothing was changed: then the picture stays as it is. */
static int style_make(struct style *s, const struct live_wish *w)
{
	unsigned int effect = w->effect <= EFFECTS ? w->effect : 0, style = !effect && w->style < STYLES ? w->style : 0;
	const struct look_row *l = &looks[effect ? STYLES + effect - 1 : style];
	int contrast = effect ? 0 : style_between(w->contrast, -3, 3), saturation = effect ? 0 : style_between(w->saturation, -3, 3), sharp = effect ? 0 : style_between(w->sharpness, -3, 3);
	int more = l->contrast + 20 * contrast, levels = l->levels, factor[8];

	if (!effect && !style && !contrast && !saturation && !sharp)
		return 0;
	for (int y = 0; y < 256; y++) {
		/* a curve that leaves black, the middle and white where they are, and one that lifts the middle. 255 * 255 is white */
		int v = (y * 6502500 + more * (y * (255 - y) * (2 * y - 255)) + l->lighter * (y * (255 - y) * 255)) / 25500;

		v = style_between((v * (l->white - l->black) + l->black * 65025 + 32512) / 65025, 0, 255);
		s->tone[y] = levels ? divide(divide(v * levels, 256) * 255, levels - 1) : v;
	}
	for (int i = 0; i < 8; i++)
		factor[i] = l->colour[i] * (100 + 15 * saturation) * STYLE_ONE / 10000;
	for (int i = 0; i < 8; i++) {	/* 1: V is further from grey than U. 2: U is below grey. 4: so is V */
		int side = i & 1 ? i & 4 ? 6 : 2 : i & 2 ? 4 : 0, corner = i & 4 ? i & 2 ? 5 : 7 : i & 2 ? 3 : 1;	/* the two colours it is between, in the order of the table: blue is U alone, magenta U and V, red V alone */
		int more_small = (factor[corner] - factor[side]) * (!(i & 2) == !(i & 4) ? 1 : -1);

		s->factor[i].u = i & 1 ? STYLE_PAIR(factor[corner], 0) : STYLE_PAIR(factor[side], more_small);
		s->factor[i].v = i & 1 ? STYLE_PAIR(more_small, factor[side]) : STYLE_PAIR(0, factor[corner]);
	}
	s->coarse = l->coarse ? STYLE_PAIR(-l->coarse, -l->coarse) : ~0u;
	s->tint_u = (l->tint_u + l->coarse / 2) * STYLE_ONE;
	s->tint_v = (l->tint_v + l->coarse / 2) * STYLE_ONE;
	sharp = 3 * style_between(sharp + l->sharp, STYLE_SHARP_LEAST, STYLE_SHARP_MOST);
	s->sharp = sharp ? STYLE_PAIR(64 + 4 * sharp, -sharp) : 0;
	s->corners = l->corners * 256 / 100;
	return 1;
}

/* sharp and corners are constants where this is used, so what is not needed costs nothing. */
static inline __attribute__((always_inline)) void style_points(const struct style *s, unsigned int *to, const unsigned int *from, unsigned int *above, const unsigned int *below, unsigned int width, int down, int sharp, int corners)
{
	const unsigned int n = width / 2, *tables = &s->factor[0].u, strength = s->sharp, coarse = s->coarse;
	unsigned int before = from[0] << 16;	/* the points next to the first and the last one are the same as they */
	int step = corners ? divide(4 << 24, width) : 0, across = step / 2 - (1 << 24), grey_u = s->tint_u + (corners ? 0 : STYLE_GREY), grey_v = s->tint_v + (corners ? 0 : STYLE_GREY);

	for (unsigned int i = 0; i < n; i++) {
		unsigned int w = from[i], colour = style_colour(w), light, kind;
		int u, v;

		if (sharp) {
			unsigned int next = i + 1 < n ? from[i + 1] : w >> 16, here = style_add(0, w), around = style_add(style_add(style_add(style_add(0, before >> 16 | w << 16), w >> 16 | next << 16), above[i]), below[i]);

			above[i] = before = w;
			light = s->tone[style_between(style_sum((here & 0xffff) | around << 16, strength, 32) >> 6, 0, 255)] | (unsigned int)s->tone[style_between(style_sum(here >> 16 | (around & 0xffff0000), strength, 32) >> 6, 0, 255)] << 16;
		} else {
			light = s->tone[w >> 8 & 255] | (unsigned int)s->tone[w >> 24] << 16;
		}
		kind = (colour >> 29 & 4) | (colour >> 14 & 2) | (unsigned int)style_squares(colour) >> 31;
		u = style_sum(colour, tables[2 * kind], grey_u);
		v = style_sum(colour, tables[2 * kind + 1], grey_v);
		if (corners) {
			int at = across >> 9, dark = (32768 - (int)(s->corners * (at * at >> 15) >> 8)) * down >> 22;	/* 256: as bright as in the middle */

			across += step;
			light = light * dark + 0x800080;
			u = (u >> 8) * dark + STYLE_GREY;
			v = (v >> 8) * dark + STYLE_GREY;
		} else {
			light <<= 8;
		}
		colour = STYLE_PAIR(u >> 13, v >> 13);
		to[i] = style_bytes(sharp || corners ? colour : colour & coarse) | (light & 0xff00ff00);
	}
}

/* Line y of a picture with "high" lines, width / 2 words. "to" can be the same as "from".
 * above: the line before as it was, this function puts this one there for the next. below: the next line. Both only matter for the sharpness, and 0 leaves that out. */
static void style_line(const struct style *s, unsigned int *to, const unsigned int *from, unsigned int *above, const unsigned int *below, unsigned int width, unsigned int y, unsigned int high)
{
	int sharp = s->sharp && above, down = 0;

	if (s->corners) {	/* the distance from the middle counts in halves of the width, across and down: live view does not show all lines of the photo */
		int middle = 2 * y + 1 - high, at = divide((unsigned int)(middle < 0 ? -middle : middle) << 15, width);

		down = 32768 - (int)(s->corners * (at * at >> 15) >> 8);
	}
	if (sharp && s->corners)
		style_points(s, to, from, above, below, width, down, 1, 1);
	else if (sharp)
		style_points(s, to, from, above, below, width, 0, 1, 0);
	else if (s->corners)
		style_points(s, to, from, 0, 0, width, down, 0, 1);
	else
		style_points(s, to, from, 0, 0, width, 0, 0, 0);
}

/* Line y of a picture that has to stay as it is, for live view: returns the line with the look. It stays there until the next call. */
static const unsigned int *style_live(const struct style *s, const unsigned int *picture, unsigned int width, unsigned int high, unsigned int y)
{
	enum { MOST = 640 };
	static unsigned int line[MOST / 2], above[MOST / 2];
	const unsigned int *here = picture + y * (width / 2), *before = y ? here - width / 2 : here;

	if (width > MOST)
		return here;
	for (unsigned int i = 0; s->sharp && i < width / 2; i++)
		above[i] = before[i];
	style_line(s, line, here, above, y + 1 < high ? here + width / 2 : here, width, y, high);
	return line;
}

/* What the look makes of a count of bright and dark points, for the histogram. */
static void style_bars(const struct style *s, unsigned int *bars)
{
	unsigned int before[LIVE_BARS];

	for (int i = 0; i < LIVE_BARS; i++) {
		before[i] = bars[i];
		bars[i] = 0;
	}
	for (int i = 0; i < LIVE_BARS; i++)
		bars[s->tone[i * (256 / LIVE_BARS) + 128 / LIVE_BARS] / (256 / LIVE_BARS)] += before[i];
}
