#pragma once
/*
 * How long the sensor collects light, and its gain. "Light" is the time in us that is as bright at gain 1 (ISO 100).
 * Live view and a photo need the same light for the same brightness. Sony's software goes by that too: 1/100 s at gain 5.15, then a photo of 1/160 s at ISO 800.
 */
#include "divide.h"

#define LIVE_LINES	1500	/* of 13.3 us, in one of live view's pictures. Light falls on a line for as many of them as follow the shutter register's value */
#define LIVE_MOST	19980	/* us */
#define STEADY		10000	/* us. Lamps on 50 Hz mains flicker 100 times a second. Times that are a multiple of this show no bands */
#define GAIN_1		256
#define GAIN_MOST	(16 * GAIN_1)
#define SENSOR_GAIN(g)	(4096 - divide(4096 * GAIN_1, g))
#define BRIGHTNESS	140	/* what the automatic exposure aims at: the root of the mean square of all brightness values, 0 to 255. Sony's was at 147 to 190 */

struct light { unsigned int time, gain; };

static struct light light_split(unsigned int light, unsigned int least, unsigned int steady, unsigned int most)
{
	struct light l = { light < steady ? light : steady, 0 };

	if (light / (GAIN_MOST / GAIN_1) > steady)
		l.time = light / (GAIN_MOST / GAIN_1);
	if (l.time < least)
		l.time = least;
	if (l.time > most)
		l.time = most;
	light = light < 16 * most ? light : 16 * most;
	l.gain = light < l.time ? GAIN_1 : divide(light * 16, l.time) * (GAIN_1 / 16);
	if (l.gain > GAIN_MOST)
		l.gain = GAIN_MOST;
	return l;
}
