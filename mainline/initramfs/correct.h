#pragma once
/*
 * The first step from a raw picture to a visible one: the raw engine corrects it to 1024x684, in 16 strips. A DMA channel feeds the engine from a list that Sony's software left in memory.
 * There are two lists, so that one can be ready for each raw buffer. They lead to places in the memory that Linux uses. Those are replaced, and nothing starts unless every address is above that memory.
 * The result is in a packed format. The display's camera layer reads it (view.c), and so do the scalers (colour.c). The includer has rd() and wr().
 */
#include "colour.h"
#include "clocks.h"

#define LIST_A		0x96190180u
#define LIST_B		0x96199980u
#define LIST_DATA	0x96190000u
#define LIST_DATA_END	0x961a4000u
#define ENTRIES		66		/* two for the whole picture, then four for each strip */
#define STRIPS		16
#define ON_BUS(a)	((a) - 0x80000000u)
#define RAW_A		0x94a28800u
#define RAW_B		0x94cd9000u
#define LINE		1152
#define RAW_SIZE	(570 * LINE)
#define FIXED_A		0x94bd1000u	/* corrected pictures, in the parts of the raw buffers that live view does not use */
#define FIXED_B		0x94e82000u
#define FIXED_SIZE	(684 * LINE)
#define FILL		0x94ad1800u	/* one word that both steps begin with */
#define FILL_VALUE	0xa0a0a0a0u
#define PASS_BITS	0xf000		/* in 0xf3881000. The bits 0xf0 belong to the unit that writes raw pictures */
#define PASS_DONE	0x1000
#define DMA_SETUP	0x100c800u	/* channel 0 as Sony's software sets it up when live view begins (3e1464), and as mainline finds it. It makes the channel wait for the engine after each strip */

static void stop(const char *why, unsigned int a, unsigned int b)
{
	printf("STOP, nothing started: %s %x %x\n", why, a, b);
	exit(1);
}

/* Lead a list from the raw picture to the place for the corrected one, and end it after this picture. */
static void correct_prepare(unsigned int list, unsigned int raw, unsigned int fixed)
{
	unsigned int entry = list, strip = 0;

	if ((rd(0xf2a300b0) | SHUTTER_CLOCKS) != 0xf7ffffee || rd(0xf2a30020) != 0x0107030e)
		stop("the clocks of live view are not on", rd(0xf2a300b0), rd(0xf2a30020));
	if (!(rd(0xf0103030) & 1))
		stop("the DMA controller is off", rd(0xf0103030), 0);
	for (int i = 0; i < ENTRIES; i++, entry += 16) {
		unsigned int from = rd(entry), to = rd(entry + 4), words = rd(entry + 12) & 0xfff;

		if (!i) {
			if (to != 0xf3886018 || words != 1)
				stop("first entry", to, words);
			wr(entry, FILL);
		} else if (from < LIST_DATA || from + 4 * words > LIST_DATA_END || from & 3 || to >> 16 != 0xf388) {
			stop("entry", entry, from);
		}
		if (i < ENTRIES - 1 && rd(entry + 8) != entry + 16)
			stop("order", entry, rd(entry + 8));
		if (to != 0xf388b000)
			continue;
		if (words != 28 || strip == STRIPS || rd(from) != 0x2003 || rd(from + 8) != 64 || rd(from + 12) != LINE - 64 || rd(from + 16) != 569 ||
		    (rd(from + 20) & ~0x2000u) != 3 || rd(from + 28) != 64 || rd(from + 32) != LINE - 64 || rd(from + 36) != 683)
			stop("strip", strip, from);
		wr(from + 4, ON_BUS(raw) + 64 * strip);
		wr(from + 24, ON_BUS(fixed) + 64 * strip);
		strip++;
	}
	if (strip != STRIPS)
		stop("strips", strip, STRIPS);
	wr(list + 16 * (ENTRIES - 1) + 8, 0);
	wr(FILL, FILL_VALUE);
}

/* The engine also writes the raw pictures to memory, so start this between two of them. Done after 3.3 ms. */
static void correct_start(unsigned int list)
{
	wr(0xf3881000, PASS_BITS);
	wr(0xf0103110, DMA_SETUP);
	for (unsigned int i = 0; i < sizeof(colour_fix) / sizeof(colour_fix[0]); i++) {
		unsigned int a = colour_fix[i][0], v = colour_fix[i][1];

		if (a == 0xf0103100)
			v = FILL;
		else if (a == 0xf0103108)
			v = list + 16;
		else if (a == 0xf0103110)
			v = DMA_SETUP | 1;
		else if (a == 0xf3881008)
			v |= rd(a);
		wr(a, v);
	}
}

/* True once when the corrected picture is complete. */
static int correct_done(void)
{
	if (!(rd(0xf3881000) & PASS_DONE))
		return 0;
	wr(0xf3881000, PASS_BITS);
	wr(0xf3880034, 0x100);
	return 1;
}
