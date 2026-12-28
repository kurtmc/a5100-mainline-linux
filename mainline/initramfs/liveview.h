#pragma once
/*
 * Live view under mainline: takes 25 pictures a second (picture.h), lets the raw engine correct each one (correct.h) and shows it on the camera's screen.
 *
 * The screen has two layers. The lower one, reader 0xf3441200, takes corrected pictures and scales them, as Sony's software set it up. The upper one has Linux's text, so it is made transparent.
 * A reader works through one picture and stops, so it is started again for every frame of the screen.
 */
#ifdef SIMULATE
#include "liveview_sim.h"
#else
#include "registers.h"
#endif
#include "correct.h"
#include "picture.h"

#define READER		0xf3441200
#define READER_ON	3
#define FRAMES		0xf3402098	/* counts the frames of the screen, 50 a second */
#define TEXT_LAYER	0xf3441320	/* the address of its picture, 640x480 with 16 bits a pixel */
#define TEXT_SIZE	(640 * 480 * 2)
#define RAW_ADDRESS	0xf38812a0	/* where the writer puts the raw picture, from the start of the RAM */

static const struct buffer { unsigned int raw, list, fixed; } buffers[2] = { { RAW_A, LIST_B, FIXED_A }, { RAW_B, LIST_A, FIXED_B } };

struct live {
	struct cycle c;
	const struct buffer *now;	/* the picture that is being corrected */
	unsigned int shown;		/* the corrected picture on the screen */
	unsigned int frame, taken, corrected, frames, busy;
};

/* Checks everything first and starts nothing if it is not as Sony's live view leaves it. */
static void live_prepare(void)
{
	unsigned int addr = rd(TEXT_LAYER);
	volatile unsigned int *p;

	if (rd(READER) & 1 || rd(READER + 0x24) != 1024 || rd(READER + 0x28) != LINE - 1024 || rd(READER + 0x2c) != 683)
		stop("the screen's camera layer is not set up", rd(READER), rd(READER + 0x2c));
	if (!bank_ready(0) || !bank_ready(1))
		stop("Sony's copy commands are not in memory", 0, 0);
	if (addr < 0x90000000 || addr >= 0x9c000000 || addr & 4095)
		stop("text layer at", addr, 0);
	for (int i = 0; i < 2; i++)
		correct_prepare(buffers[i].list, buffers[i].raw, buffers[i].fixed);
	p = mmap(0, TEXT_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, open(MEM, O_RDWR | O_SYNC, 0), addr);
	if (p == MAP_FAILED)
		stop("cannot map", addr, TEXT_SIZE);
	for (unsigned int i = 0; i < TEXT_SIZE / 4; i++)
		p[i] = 0;
	munmap((void *)p, TEXT_SIZE);
	phase_detect = rd(0x90f08000) == 0x4b434843 && rd(0x90f08020);	/* struct check_log in nloader/check.h: what the loader saw under Sony's software */
}

/* Give the screen its next frame when it is time. */
static void live_show(struct live *l)
{
	unsigned int frame = rd(FRAMES);

	if (frame == l->frame)
		return;
	l->frame = frame;
	if (!l->shown)
		return;
	wr(READER + 0x20, l->shown);
	wr(READER, READER_ON);
	l->frames++;
}

/* One turn of the loop. Returns the address of a corrected picture when one is complete. */
static unsigned int live_step(struct live *l)
{
	unsigned int done, ready = 0;

	front_end_event();
	cycle_step(&l->c, 1);
	done = unit_interrupts(&l->c);
	if (done >> WRITER_DONE & 1) {
		unsigned int raw = rd(RAW_ADDRESS) + 0x80000000;

		l->taken++;
		l->busy += !!l->now;
		for (int i = 0; i < 2 && !l->now; i++)	/* one start only: a picture that comes while the last one is still being corrected is left out */
			if (buffers[i].raw == raw) {
				l->now = &buffers[i];
				correct_start(l->now->list);
			}
	}
	if (l->now && correct_done()) {
		ready = l->shown = l->now->fixed;
		l->now = 0;
		l->corrected++;
	}
	live_show(l);
	return ready;
}

/* Finish the picture that is on its way, then stop the sensor's cycle. Gives up after 100 ms. */
static void live_stop(struct live *l)
{
	unsigned int begin = now_us();

	while ((!cycle_rests(&l->c) || l->now) && now_us() - begin < 100000)
		live_step(l);
	cycle_end(&l->c);
}
