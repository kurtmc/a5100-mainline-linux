#pragma once
/*
 * How much the kit lens bends lines, compared with 16 mm. Everything that takes the bend out was recorded there: 11x11 values for the shift across in the front end (live view, 0xf3884010, chain.h) and in the unit that develops
 * a photo (0xf3894010), and as many for the shift down in live view's correction list (0xf3887010, correct.h). The photo's shift down is ours (unbend.h).
 * With the wish "bend_follows" the values of these tables shrink with the bend when the lens zooms. Sony's software surely changes them then, but nobody has recorded with which values, so that is off until it was tried on the camera.
 */
#include "divide.h"

enum { BEND_ALL = 256, BEND_VALUES = 121 };

static int bend_tables = BEND_ALL;	/* what the hardware's tables have now */

/* focal: of the kit lens, tenths of a millimetre as they are marked. By the public measurements of the lensfun project (E PZ 16-50mm F3.5-5.6 OSS, CC BY-SA 3.0). */
static inline int bend_at(unsigned int focal)
{
	static const struct { unsigned short focal, much; } at[] = { { 160, 256 }, { 170, 214 }, { 180, 203 }, { 200, 158 }, { 250, 62 }, { 390, 0 } };

	for (unsigned int i = 1; i < sizeof(at) / sizeof(*at); i++)
		if (focal < at[i].focal)
			return focal <= at[0].focal ? at[0].much : at[i - 1].much - (int)divide((at[i - 1].much - at[i].much) * (focal - at[i - 1].focal), at[i].focal - at[i - 1].focal);
	return 0;	/* it bends lines the other way by up to a hundredth there, which stays */
}

/* The value for a register, if it belongs to the table that begins at "table" */
static inline unsigned int bend_value(unsigned int at, unsigned int v, unsigned int table)
{
	return bend_tables != BEND_ALL && at - table < 4 * BEND_VALUES ? (unsigned int)((int)v * bend_tables / BEND_ALL) : v;
}
