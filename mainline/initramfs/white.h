#pragma once
/*
 * White balance: how much the red and the blue of the raw picture are multiplied, green stays as it is. Found by looking for the gains in the notes of Sony's own photos among the register writes of the same moment.
 * The unit that makes colours for live view (0xf3010000) and the one for photos (0xf3110000) have the same registers for it, and a change needs all of them: the gains, twice more for parts that work on corrected colours, and 0x4000 divided by them.
 */
#include "light.h"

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

/* What some points of a picture look like: the sums of U - 128, V - 128 and the brightness. */
struct tint { int u, v; unsigned int bright, count; };

static inline void tint_add(struct tint *t, int y, int u, int v)
{
	t->u += u;
	t->v += v;
	t->bright += y;
	t->count++;
}

/*
 * The colour of a light, as the gains that it needs, in stops (light.h). warm: red against blue, from about -500 for a light bulb to 500 in the shade. off: how far from the colours of a hot body and of the sky, more for the green light of tubes.
 * The gains of Sony's own white balances lie on a line to within 6 of these steps, from 2500 to 8500 K. Only its warm and cool white tubes are off it, by 80 and 126.
 */
struct hue { int warm, off; };
#define WHITE_LINE	7015

static inline struct hue white_hue(struct white w)
{
	int red = stops(w.red), blue = stops(w.blue);

	return (struct hue){ red - blue, red + blue + (red - blue) / 8 - WHITE_LINE };
}

static inline int white_near(struct hue a, struct hue b)	/* 1.5%: nobody sees that */
{
	return a.warm - b.warm < 9 && b.warm - a.warm < 9 && a.off - b.off < 9 && b.off - a.off < 9;
}

static inline struct white white_limit(struct white w)
{
	return (struct white){ up_to(w.red, WHITE_LEAST, WHITE_MOST), up_to(w.blue, WHITE_LEAST, WHITE_MOST) };
}

static inline struct white white_gains(struct hue h)
{
	int both = h.off + WHITE_LINE - h.warm / 8;

	return white_limit((struct white){ amount((both + h.warm) / 2), amount((both - h.warm) / 2) });
}

/* Fine tuning. A step to amber is as large as on Sony's cameras: red x 1.03, blue x 0.966, wherever it begins. That is about 10 mired. Sony's step to green is not known, this one looks as large as the other. */
static inline struct white white_tuned(struct white w, int amber, int green)
{
	struct hue h = white_hue(w);

	return amber || green ? white_gains((struct hue){ h.warm + 35 * amber, h.off - 32 * green }) : w;
}

/* What the hue of the gains has to change by, times the brightness, to make a point grey. From the matrix of this sensor and the curve of a screen (tools/white_test.c). */
#define HUE_WARM(u, v)	(1379 * (u) - 853 * (v))
#define HUE_OFF(u, v)	(-1039 * (u) - 1634 * (v))

/* The lights that there are. In a part of the picture that needs no light of one of these colours to be grey, something has a colour of its own. */
struct lights { struct hue least, most; };

/* need: the light that the picture needs, in stops. In the brightest lamplight 9 or 10, in the open 8 and less: there the light comes from the sun and the sky. */
static inline struct lights white_lights(int need)
{
	int day = up_to(10 * STOP - need, 0, 2 * STOP);

	return (struct lights){ { -400 + day * 2 / 3, -58 }, { 480, 161 - day / 8 } };	/* 2700 K, and in the open 4500 K, to 7800 K. Bluer light is rare, and a blue wall is not */
}

/*
 * Can this point be grey? The picture has gains with the hue "now". GREY: yes. PERHAPS: only if these gains are far off, for a much warmer light. Then all colours look stronger than they are, the more the
 * darker the picture is: a white wall under a light bulb seems to need a change of up to 1.5 times what it needs. And it seems to be less green than any light, which is why more of that is allowed the further the change goes.
 */
enum { COLOURED, PERHAPS, GREY };
static inline int white_grey(const struct lights *l, struct hue now, int y, int u, int v)
{
	int change = HUE_WARM(u, v), warm = change + now.warm * y, off = HUE_OFF(u, v) + now.off * y;

	if (off > l->most.off * y)
		return COLOURED;
	if (warm >= l->least.warm * y && warm <= l->most.warm * y && off >= l->least.off * y)
		return GREY;
	return change < -STOP * y && warm - change / 2 >= l->least.warm * y && off >= l->least.off * y + change * 5 / 8 ? PERHAPS : COLOURED;
}

/* The hue that makes these points grey */
static inline struct hue white_of(const struct tint *t, struct hue now)
{
	unsigned int bright = (t->bright >> 3) + 1;
	int warm = HUE_WARM(t->u / 8, t->v / 8), off = HUE_OFF(t->u / 8, t->v / 8);

	return (struct hue){ now.warm + ratio(warm, bright), now.off + ratio(off, bright) };
}

/*
 * The automatic white balance after one more measurement. t: the points that can be grey, of 3600. hue: of the gains that they had. If one colour fills the picture there are none, and what was found before is the best guess.
 * perhaps: those that can be grey if that guess is far off, 0: it is not. They count if there are many, as light falls on everything. They show the way, and half of it is enough until the others are found.
 */
#define WHITE_FEW	72	/* fewer grey points than this say nothing */
#define WHITE_LOST	25	/* measurements, 5 s. If nothing was grey for so long, the light may be another one. A wooden table in front of the camera is no reason to doubt what was found a moment ago */
static inline struct white white_next(struct white w, const struct tint *t, const struct tint *perhaps, struct hue hue, const struct lights *l)
{
	struct hue is = white_hue(w), to = { up_to(is.warm, l->least.warm, l->most.warm), up_to(is.off, l->least.off, l->most.off) };

	if (__builtin_abs(to.warm - is.warm) > STOP / 2)	/* from a room into the sun: that light is not there any more, and it makes other colours so wrong that nothing looks grey */
		return white_gains((struct hue){ (l->least.warm + l->most.warm) / 2, 0 });
	if (t->count >= WHITE_FEW) {
		to = white_of(t, hue);
	} else if (perhaps && perhaps->count >= 360) {
		to = white_of(perhaps, hue);
		to = (struct hue){ up_to((to.warm + hue.warm) / 2, l->least.warm, l->most.warm), up_to(to.off, l->least.off, l->most.off) };
	}
	if (white_near(to, is))
		return w;
	return white_gains((struct hue){ is.warm + (to.warm - is.warm) * 3 / 4, is.off + (to.off - is.off) * 3 / 4 });
}

/* The gains for light of a colour temperature: 2500 K, 3000 K and so on. Sony's own at five temperatures, and what lies between them. tools/white_table.py makes the numbers. */
static inline struct white white_kelvin(unsigned int kelvin)
{
	static const struct white at[] = { { 383, 934 }, { 460, 726 }, { 522, 601 }, { 580, 541 }, { 627, 482 }, { 669, 445 }, { 705, 418 }, { 735, 396 }, { 765, 378 }, { 790, 364 }, { 812, 352 }, { 832, 342 }, { 849, 334 }, { 863, 327 }, { 875, 321 }, { 886, 316 } };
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
