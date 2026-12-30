#pragma once
/*
 * More light after the fact. A value of a picture goes back to the light it stands for, gets more or less of that, and goes forward again. So a photo with the sensor's highest gain becomes one of up to
 * ISO 25600: bright parts run out of room as softly as Sony's do. With the values of 8 bits instead of the sensor's nothing is lost: at ISO 1600 the noise is eight times as large as what rounding adds.
 */
#include "jpeg.h"
#include "light.h"

#ifdef __arm__
#define SATURATE2(name, instruction, bits) static inline unsigned int name(unsigned int a) { unsigned int r; asm(instruction " %0, #" #bits ", %1" : "=r"(r) : "r"(a)); return r; }
#else
static inline unsigned int within2(unsigned int a, int least, int most)
{
	int low = LOW(a), high = HIGH(a);

	low = low < least ? least : low > most ? most : low;
	high = high < least ? least : high > most ? most : high;
	return PAIR(low & 0xffff, high & 0xffff);
}
#define SATURATE2(name, instruction, bits) static inline unsigned int name(unsigned int a) { return instruction[0] == 'u' ? within2(a, 0, (1 << bits) - 1) : within2(a, -(1 << (bits - 1)), (1 << (bits - 1)) - 1); }
#endif
SATURATE2(bytes2, "usat16", 8)

#define TONE_TOP	(255 * 16)	/* brightness is counted in 16ths here */

struct tone {
	unsigned char bright[4096];	/* for each 16th of a value */
	unsigned short colour[256];	/* how much further from grey the colours go, 256: as they are */
	unsigned int rest;		/* the picture units leave black this much short of grey, in 16ths for U and V. More light would make it green */
};

/* How much light a brightness from 0 to 255 stands for, in stops (light.h). It begins at any place. Sony's tone curve (tone_curve in picture.h) with what the steps behind it change: up to 0.4 stops,
 * measured with 17 photos of two scenes with 1 to 12 times the light. */
static const short tone_light[][2] = {
	{ 1, 517 }, { 2, 882 }, { 3, 1057 }, { 5, 1286 }, { 8, 1492 }, { 12, 1656 }, { 18, 1827 }, { 25, 1999 }, { 35, 2185 }, { 45, 2342 }, { 60, 2528 }, { 75, 2709 },
	{ 90, 2861 }, { 105, 3003 }, { 120, 3145 }, { 140, 3337 }, { 160, 3515 }, { 180, 3692 }, { 200, 3872 }, { 220, 4053 }, { 235, 4228 }, { 247, 4423 }, { 255, 4559 },
};

/* The brightness (in 16ths) of what was this bright, with so many steps more light */
static unsigned int tone_with(unsigned int bright, int steps)
{
	enum { LAST = sizeof(tone_light) / sizeof(tone_light[0]) - 1 };
	int i = 0, from = stops(bright), low, high, light;

	if (!steps || !bright)
		return bright;
	while (i < LAST - 1 && stops(tone_light[i + 1][0] * 16) <= from)
		i++;
	low = stops(tone_light[i][0] * 16);
	high = stops(tone_light[i + 1][0] * 16);
	light = tone_light[i][1] + steps + (from < low ? from - low : divide((from - low) * (tone_light[i + 1][1] - tone_light[i][1]), high - low));	/* in black twice the light is twice the value */
	if (light >= tone_light[LAST][1])
		return TONE_TOP;
	for (i = 0; tone_light[i + 1][1] <= light; i++)
		;
	low = stops(tone_light[i][0] * 16);
	high = stops(tone_light[i + 1][0] * 16);
	return amount(light < tone_light[i][1] ? low + light - tone_light[i][1] : low + divide((light - tone_light[i][1]) * (high - low), tone_light[i + 1][1] - tone_light[i][1]));
}

/* Colours follow the slope of the new curve, as they would in the picture units, where red, green and blue go through it one by one. Black has little more than noise, and its average is not quite grey: how far
 * off depends on the gain, and on the white balance, probably because the sensor cuts the lower half of the noise off. More light makes that purple, so colours darker than a quarter of white get less, down
 * to half. gain: what the photo has in all. With the values for low gains, a photo at ISO 25600 had 5 values too much red in its dark parts. */
static void tone_make(struct tone *t, int steps, int gain)
{
	int above = gain < 2 * STOP ? 0 : gain < 4 * STOP ? gain - 2 * STOP : 2 * STOP;
	unsigned int to[257];

	t->rest = steps > 0 ? (16 - 6 * above / (2 * STOP)) << 16 | (8 - 2 * above / (2 * STOP)) : 0;
	for (unsigned int i = 0; i < 257; i++)
		to[i] = tone_with(i < 255 ? i * 16 : TONE_TOP, steps);
	for (unsigned int i = 0; i < 4096; i++)
		t->bright[i] = (to[i >> 4] * (16 - (i & 15)) + to[(i >> 4) + 1] * (i & 15) + 128) >> 8;
	for (unsigned int i = 0; i < 256; i++) {
		unsigned int low = i < 4 ? 0 : i - 4, high = i > 251 ? 255 : i + 4, slope = divide((to[high] - to[low]) * 16, high - low), most = divide((to[i] + 64) * 16, i + 2);

		slope = slope < most ? slope : most;
		t->colour[i] = steps > 0 && to[i] < 1024 ? slope * (1024 + to[i]) >> 11 : slope;
	}
}

/* U and V in 16ths of a value, multiplied by 1/256 of "by". They come back as bytes. */
static inline unsigned int tone_colour(unsigned int uv, int by)
{
	unsigned int from_grey = sub2(uv, 0x08000800);
	int u = ((short)from_grey * by + 2048) >> 12, v = (((int)from_grey >> 16) * by + 2048) >> 12;

	return bytes2(add2((u & 0xffff) | (unsigned int)v << 16, 0x00800080));
}

/* Two points: their brightness and colours, both in 16ths. The result is U Y V Y. */
static inline unsigned int tone_pair(const struct tone *t, unsigned int bright, unsigned int uv)
{
	unsigned int a = bright & 0xffff, b = bright >> 16;

	return t->bright[a] << 8 | (unsigned int)t->bright[b] << 24 | tone_colour(uv, t->colour[(a + b) >> 5]);
}

static void tone_words(unsigned int *uyvy, unsigned int count, const struct tone *t)
{
	for (; count; count--, uyvy++)
		*uyvy = tone_pair(t, bytes13(*uyvy) << 4, (bytes02(*uyvy) << 4) + t->rest);
}
