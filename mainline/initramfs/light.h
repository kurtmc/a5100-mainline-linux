#pragma once
/*
 * How much light a picture gets, counted in stops, so that time, gain and aperture just add up. One stop is STOP steps, twice the light is one stop more.
 * time: from 1 us on. gain: from ISO 100 on. aperture: from f/1 on, a higher value lets less light in. The light of a picture is time + gain - aperture.
 * Live view and a photo need the same light for the same brightness. Sony's software goes by that too: 1/100 s at gain 5.15, then a photo of 1/160 s at ISO 800.
 * The programs that use this have no floating point and no division. tools/light_test.c compares it with the exact values.
 */
#include "divide.h"

#define STOP		384
#define THIRD		(STOP / 3)	/* what photographers count in */
#define FREE		(-(1 << 20))	/* the camera may choose this value */
#define LIVE_LINES	1500		/* of 13.3 us, in one of live view's pictures. Light falls on a line for as many of them as follow the shutter register's value */
#define LIVE_LEAST	14		/* us */
#define LIVE_MOST	19980
#define STEADY		10000		/* us. Lamps on 50 Hz mains flicker 100 times a second. Times that are a multiple of this show no bands */
#define GAIN_1		256
#define GAIN_STOPS	4		/* the sensor's highest gain is 16, ISO 1600 */
#define GAIN_MOST	(8 * STOP)	/* ISO 25600. What the sensor cannot do is done with the developed picture (finish.h) */
#define SENSOR_GAIN(g)	(4096 - divide(4096 * GAIN_1, g))
#define BRIGHTNESS	140		/* what the automatic exposure aims at: the root of the mean square of all brightness values, 0 to 255. Sony's was at 147 to 190 */

struct exposure { int time, gain, aperture; };
struct limits { int time_least, time_steady, time_most, gain_most, wide, narrow, gain_least; };	/* time_steady: what the camera likes best. wide and narrow: the lens */
struct light { unsigned int time, gain; };	/* the same for the sensor: us, and GAIN_1 for ISO 100 */

static const unsigned short stops_table[65] = {
	0, 9, 17, 25, 34, 42, 50, 58, 65, 73, 80, 88, 95, 102, 110, 117, 124, 131, 137, 144, 151, 157, 164, 170, 176, 183, 189, 195, 201, 207, 213, 219, 225,
	230, 236, 242, 247, 253, 258, 264, 269, 274, 280, 285, 290, 295, 300, 305, 310, 315, 320, 325, 329, 334, 339, 344, 348, 353, 357, 362, 366, 371, 375, 380, 384,
};

/* STOP times the logarithm to base 2, for 1 and more */
static int stops(unsigned int x)
{
	int top = 31 - __builtin_clz(x | 1), part = (top > 16 ? x >> (top - 16) : x << (16 - top)) & 0xffff, i = part >> 10;

	return top * STOP + stops_table[i] + (((stops_table[i + 1] - stops_table[i]) * (part & 1023) + 512) >> 10);
}

/* The other way round, for 0 to 31 stops */
static unsigned int amount(int s)
{
	int top = 0, i = 0;
	unsigned int part;

	if (s <= 0)
		return 1;
	for (; s >= STOP; s -= STOP)
		top++;
	while (stops_table[i + 1] <= s)
		i++;
	part = 0x10000 + (i << 10) + divide((s - stops_table[i]) << 10, stops_table[i + 1] - stops_table[i]);
	return top > 16 ? part << (top - 16) : (part + (0x8000 >> top)) >> (16 - top);
}

static int light_of(struct exposure e)
{
	return e.time + e.gain - e.aperture;
}

/* Moves *value towards most, or towards a smaller one, as far as *left asks for. sign: whether a higher value gives more light. */
static void light_use(int *value, int *left, int to, int sign)
{
	int change = *left * sign;

	if (change > 0 ? *value + change > to : *value + change < to)
		change = to - *value;
	if ((change > 0) != (*left * sign > 0))	/* it is beyond that already */
		return;
	*value += change;
	*left -= change * sign;
}

/* The exposure that gives a picture the light it needs. What the photographer set stays (FREE: not set). In the dark the gain rises before the time, in bright light time and aperture share. */
static struct exposure expose(int need, struct exposure set, const struct limits *l)
{
	struct exposure e = { set.time == FREE ? l->time_steady : set.time, set.gain == FREE ? l->gain_least : set.gain, set.aperture == FREE ? l->wide : set.aperture };
	int left = need - light_of(e), half;

	if (left > 0 && set.gain == FREE)
		light_use(&e.gain, &left, l->gain_most, 1);
	if (left > 0 && set.time == FREE)
		light_use(&e.time, &left, l->time_most, 1);
	if (left < 0 && set.time == FREE && set.aperture == FREE) {
		half = left / 2 / THIRD * THIRD;	/* apertures have fixed places, a third of a stop apart */
		left -= half;
		light_use(&e.aperture, &half, l->narrow < 6 * STOP ? l->narrow : 6 * STOP, -1);	/* f/8: sharp, and all of the picture is in focus */
		left += half;
	}
	if (left < 0 && set.time == FREE)
		light_use(&e.time, &left, l->time_least, 1);
	if (left < 0 && set.aperture == FREE)
		light_use(&e.aperture, &left, l->narrow, -1);
	return e;
}

/* How much of a gain is left for the developed picture */
static int gain_beyond(int gain) { return gain > GAIN_STOPS * STOP ? gain - GAIN_STOPS * STOP : 0; }

/* The sensor's time and gain for live view with this much light behind the lens (time + gain) */
static struct light live_split(int light)
{
	static const struct exposure any = { FREE, FREE, 0 };
	const struct limits l = { stops(LIVE_LEAST), stops(STEADY), stops(LIVE_MOST), GAIN_STOPS * STOP, 0, 0 };
	struct exposure e = expose(light, any, &l);

	return (struct light){ amount(e.time), amount(e.gain + 8 * STOP) };
}

/* How much brighter than BRIGHTNESS a picture is, in stops, from the mean square of its values. Bright parts have no room to become brighter, so the curve gets flat there. In the dark the camera's
 * tone curve is steeper: these values are from photos of one scene with 1/2 to 1/23 of the light. */
static int brighter_than_wanted(unsigned int square)
{
	static const short curve[][2] = { { -2800, -6 * STOP }, { -2200, -5 * STOP }, { -1690, -4 * STOP }, { -1199, -3 * STOP }, { -783, -2 * STOP }, { -STOP, -STOP }, { 0, 0 }, { 278, STOP }, { 475, 2 * STOP }, { 588, 3 * STOP }, { 660, 4 * STOP } };
	int s = stops(square + 1) - stops(BRIGHTNESS * BRIGHTNESS);

	if (s <= curve[0][0])
		return s - curve[0][0] + curve[0][1];
	for (unsigned int i = 1; i < sizeof(curve) / sizeof(curve[0]); i++)
		if (s < curve[i][0])
			return curve[i - 1][1] + divide((s - curve[i - 1][0]) * STOP, curve[i][0] - curve[i - 1][0]);
	return 4 * STOP;
}
