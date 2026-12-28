#pragma once
/*
 * Steps two and three from a raw picture to a colour one. A scaler makes 640x360 of the corrected picture (correct.h) and sends it through a link inside the chip to the unit at 0xf3040000.
 * That unit writes it to memory as U Y V Y, with four smaller copies. The includer has rd() and wr(), and colour.h from correct.h.
 */
#define COLOUR		0x93022000u
#define COLOUR_SIZE	(640 * 360 * 2)
#define SCALER(b)	((b) ? 0xf30b0000u : 0xf30a0000u)	/* Sony's live view uses the second one */
#define SCALER_B	1
#define SCALER_DONE	0xf0
#define CONVERT_DONE	2	/* in 0xf3040004 */
#define CONVERT(list)	convert_set(list, sizeof(list) / sizeof(list[0]), fixed)

static unsigned int convert_link = 1;	/* 0 to 3 */

static void convert_set(const unsigned int (*list)[2], unsigned int n, unsigned int fixed)
{
	for (unsigned int i = 0; i < n; i++) {
		unsigned int v = list[i][1];

		if ((list[i][0] & ~0x10000u) == (0xf30a1220 & ~0x10000u))
			v = ON_BUS(fixed);
		else if (list[i][0] == 0xf3041200)
			v = (v & 0xffff) | convert_link << 16;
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
