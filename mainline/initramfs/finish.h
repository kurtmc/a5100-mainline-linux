#pragma once
/*
 * What the developed picture still needs before it becomes a file: light that the sensor's gain could not give (tone.h). picture_jpeg() in still.h calls it for each band of lines that it encodes.
 * finish_set() says what the next photo needs. If that is nothing, a photo takes no longer than without this file.
 */
#include "tone.h"

static struct finish {
	int light;		/* steps */
} finish;
static struct tone finish_tone;

/* For the photo's small copy (small.h) */
static void finish_small(unsigned char *uyvy, unsigned int width, unsigned int lines)
{
	tone_words((unsigned int *)uyvy, width * lines / 2, &finish_tone);
}

static void finish_set(struct finish wanted)
{
	finish = wanted;
	small_finish = finish.light ? finish_small : 0;
	if (finish.light)
		tone_make(&finish_tone, finish.light);
}

/* These lines of the picture, "band" has a copy of them. */
static void finish_lines(unsigned int *band, unsigned int count)
{
	if (finish.light)
		tone_words(band, count * (WIDTH / 2), &finish_tone);
}
