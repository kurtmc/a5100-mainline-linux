#pragma once
/*
 * Steps two and three from a raw picture to a colour one. A scaler makes 640x360 of the corrected picture (correct.h) and sends it through a link inside the chip to the unit at 0xf3040000.
 * That unit writes it to memory as U Y V Y, with four smaller copies. The includer has rd() and wr(), and colour.h from correct.h.
 */
#include "divide.h"
#define COLOUR		0x93022000u
#define COLOUR_SIZE	(640 * 360 * 2)
#define SCALER(b)	((b) ? 0xf30b0000u : 0xf30a0000u)	/* Sony's live view uses the second one */
#define SCALER_B	1
#define SCALER_DONE	0xf0
#define CONVERT_DONE	2	/* in 0xf3040004 */
#define CONVERT(list)	convert_set(list, sizeof(list) / sizeof(list[0]), fixed)

static unsigned int convert_link = 2;	/* 0 to 3, one that nothing else uses at the same time: live view's raw pictures take 0, the development of a photo 1. Two pictures on one link damage both */

/*
 * A part of the picture, larger. The scaler takes a point of its 1024x684 picture for each point it makes: the first at "start", the next "step" further, both in 1/4096 of a point.
 * "smooth" is 256 / step, how much of its neighbours a point gets. These are the formulas of the list: with all of the picture they give its values (tools/closer_test.c).
 * Starts up to 0xdd00 were in the recording, larger ones are not proved.
 */
struct look { unsigned int smooth[2], step[2], start[2]; };	/* across, down */
static struct look convert_look;	/* for the next start only. step 0: all of the picture */

static struct look look_closer(unsigned int by, unsigned int x, unsigned int y)	/* by: 1 to 8. x, y: thousandths of the picture, what comes to the middle if possible */
{
	static const int from[2] = { 1024, 684 }, to[2] = { 640, 360 };
	const int middle[2] = { x, y };
	struct look l;

	for (int i = 0; i < 2; i++) {
		int step = divide(divide(from[i] * 4096, to[i]), by), most = (from[i] - 1) * 4096 - (to[i] - 1) * step, start = (int)divide(middle[i] * (from[i] - 1) * 4096u, 1000) - ((to[i] - 1) * step + 1) / 2;

		l.step[i] = step;
		l.smooth[i] = step < 4096 ? 256 : divide(256 * 4096, step);
		l.start[i] = start < 0 ? 0 : start > most ? most : start;
	}
	return l;
}

static void convert_set(const unsigned int (*list)[2], unsigned int n, unsigned int fixed)
{
	for (unsigned int i = 0; i < n; i++) {
		unsigned int v = list[i][1];

		if ((list[i][0] & ~0x10000u) == (0xf30a1220 & ~0x10000u))
			v = ON_BUS(fixed);
		else if (list[i][0] == 0xf3041200 || (list[i][0] & ~0x10000u) == 0xf30a1280)
			v = (v & 0xffff) | convert_link << 16;
		else if (convert_look.step[0] && list[i][0] >= SCALER(SCALER_B) + 0x200c && list[i][0] <= SCALER(SCALER_B) + 0x2024) {
			const struct look *l = &convert_look;
			unsigned int at = (list[i][0] >> 2 & 63) - 3;	/* 0x200c, 0x2010, 0x2018, 0x201c, 0x2020, 0x2024 */

			v = at < 2 ? l->smooth[at] << 16 | l->smooth[at] : at < 5 ? l->step[at - 3] : l->start[at - 5];
		}
		wr(list[i][0], v);
	}
}

/* An attempt that got stuck leaves its unit waiting. Sony's way to end that: clocks off, reset, and set up again. keep leaves the scaler as it is. */
static void convert_start(unsigned int fixed, int b, int keep)
{
	CONVERT(colour_clock_off);
	for (unsigned int c = 0xf3400064; !keep && c <= 0xf3400074; c += 0x10) {
		wr(c, 0x15);
		wr(c + 0x200, 0x15);
	}
	CONVERT(colour_clock_on);
	if (!keep) {
		if (b)
			CONVERT(colour_open_b);
		else
			CONVERT(colour_open_a);
	}
	CONVERT(colour_output);
	wr(SCALER(b) + 0x1000, SCALER_DONE);
	if (b)
		CONVERT(colour_scale_b);
	else
		CONVERT(colour_scale_a);
	convert_look.step[0] = 0;
}

#define CONVERTED()	(rd(0xf3040004) & CONVERT_DONE)

/* done: whether the picture is complete. An attempt that got stuck keeps its clocks. */
static void convert_end(int b, int done)
{
	unsigned int fixed = 0;

	wr(SCALER(b) + 0x1000, SCALER_DONE);
	wr(SCALER(b) + 0x34, 1);
	wr(0xf3040004, CONVERT_DONE);
	if (done)
		CONVERT(colour_clock_off);
}
