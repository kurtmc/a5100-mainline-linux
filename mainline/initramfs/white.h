#pragma once
/*
 * White balance: how much the red and the blue of the raw picture are multiplied, green stays as it is. Found by looking for the gains in the notes of Sony's own photos among the register writes of the same moment.
 * The unit that makes colours for live view (0xf3010000) and the one for photos (0xf3110000) have the same registers for it, and a change needs all of them: the gains, twice more for parts that work on corrected colours, and 0x4000 divided by them.
 */
#include "divide.h"

#define WHITE_1		256
#define WHITE_LEAST	280	/* daylight has much red, a light bulb much blue: Sony's gains were red 646 to 665 and blue 479 to 481 in a room with both lamps and a window */
#define WHITE_MOST	1000
#define PHOTO_UNIT	0x100000

struct white { unsigned int red, blue; };

static const unsigned int white_at[10] = { 0xf3011900, 0xf3011908, 0xf3011400, 0xf301140c, 0xf3014200, 0xf3014204, 0xf3014400, 0xf301440c, 0xf3014900, 0xf3014908 };

/* What one of these registers gets, in either unit. 0 for all other registers. */
static unsigned int white_value(unsigned int at, struct white w)
{
	switch (at & ~PHOTO_UNIT) {
	case 0xf3011900: case 0xf3014900: return w.red;
	case 0xf3011908: case 0xf3014908: return w.blue;
	case 0xf3011400: case 0xf3014400: return divide(0x4000 * WHITE_1, w.red);
	case 0xf301140c: case 0xf301440c: return divide(0x4000 * WHITE_1, w.blue);
	case 0xf3014200: return WHITE_1 << 16 | w.red;
	case 0xf3014204: return w.blue << 16 | WHITE_1;
	}
	return 0;
}

static inline int white_sane(struct white w)
{
	return w.red >= WHITE_LEAST && w.red <= WHITE_MOST && w.blue >= WHITE_LEAST && w.blue <= WHITE_MOST;
}

/* What part of a picture looks like: the sums of U - 128, V - 128 and the brightness of its points. */
struct tint { int u, v; unsigned int bright, count; };

/* Half of the way to a gain that makes these points grey. The colour is off by slope / 2 of (U or V) / brightness, with the picture's gamma in it. */
static inline unsigned int white_step(unsigned int gain, int off, const struct tint *t, unsigned int slope)
{
	unsigned int size = off < 0 ? -off : off, change;

	if (size < t->count)	/* less than 1 of 256 on average */
		return gain;
	change = divide(gain * (size / 4), divide(t->bright, slope) + 1);
	change = change > gain / 4 ? gain / 4 : change;
	gain = off > 0 ? gain - change : gain + change;
	return gain < WHITE_LEAST ? WHITE_LEAST : gain > WHITE_MOST ? WHITE_MOST : gain;
}

/* The gains for light of a colour temperature: 2500 K, 3000 K and so on. From the public matrix of this sensor family (dcraw's, for the ILCE-6000) and the colour of daylight, below 4000 K of a hot body. tools/white_table.py makes the numbers. */
static inline struct white white_kelvin(unsigned int kelvin)
{
	static const struct white at[] = { { 358, 797 }, { 432, 633 }, { 495, 535 }, { 556, 490 }, { 606, 443 }, { 649, 408 }, { 685, 382 }, { 716, 362 }, { 742, 345 }, { 765, 332 }, { 785, 322 }, { 802, 313 }, { 817, 305 }, { 830, 299 }, { 842, 294 }, { 852, 289 } };
	unsigned int i, part;

	kelvin = kelvin < 2500 ? 2500 : kelvin > 9999 ? 9999 : kelvin;
	i = (kelvin - 2500) / 500;
	part = kelvin - 2500 - i * 500;
	return (struct white){ (at[i].red * (500 - part) + at[i + 1].red * part) / 500, (at[i].blue * (500 - part) + at[i + 1].blue * part) / 500 };
}

/* The same gains for a warmer picture, or a colder one with less than 0: as if the light's colour temperature, whatever it is, were so many mired (1000000 / K) away. An equal number of mired looks like an equal change everywhere. */
static inline struct white white_warmer(struct white w, int mired)
{
	unsigned int from = 2500, to = 9999;
	struct white is, wanted;
	int now;

	if (!mired)
		return w;
	while (to - from > 1) {	/* red rises with the temperature and blue falls */
		unsigned int middle = (from + to) / 2;

		is = white_kelvin(middle);
		if (is.red * w.blue < w.red * is.blue)
			from = middle;
		else
			to = middle;
	}
	now = divide(1000000, from) - mired;
	wanted = white_kelvin(now < 100 ? 9999 : divide(1000000, now));
	return (struct white){ divide(w.red * wanted.red, is.red), divide(w.blue * wanted.blue, is.blue) };
}
