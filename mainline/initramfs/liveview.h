#pragma once
/*
 * Live view under mainline: takes 25 pictures a second (picture.h), lets the raw engine correct each one (correct.h) and shows it on the camera's screen.
 *
 * The screen has two layers. The lower one, reader 0xf3441200, takes corrected pictures and scales them, as Sony's software set it up. The upper one has Linux's text, so it is made transparent.
 * A reader works through one picture and stops, so it is started again for every frame of the screen.
 * With l.copy set, somebody else gets a small copy of every picture (serve.c).
 * With l.automatic set, light time and gain follow the brightness of a small copy of every fifth picture (light.h), and the white balance makes its nearly grey parts grey (white.h).
 */
#ifdef SIMULATE
#include "liveview_sim.h"
#else
#include "registers.h"
#endif
#include "correct.h"
#include "picture.h"
#include "convert.h"
#include "light.h"

#define READER		0xf3441200
#define READER_ON	3
#define FRAMES		0xf3402098	/* counts the frames of the screen, 50 a second */
#define TEXT_LAYER	0xf3441320	/* the address of its picture, 640x480 with 16 bits a pixel */
#define TEXT_SIZE	(640 * 480 * 2)
#define RAW_ADDRESS	0xf38812a0	/* where the writer puts the raw picture, from the start of the RAM */

static const struct buffer { unsigned int raw, list, fixed; } buffers[2] = { { RAW_A, LIST_B, FIXED_A }, { RAW_B, LIST_A, FIXED_B } };

enum { REST = 0, SCALING, COPYING, READING };
struct meter {
	int doing, measure;
	unsigned int since, begin, line, sum, failed;
	unsigned int light;	/* what the sensor gets, 0 if that is not known */
	unsigned int wanted;	/* what would bring the brightness that light.h aims at. Can be more than live view is able to do */
	struct tint tint[2];	/* of all points that are neither black nor white, and of the nearly grey ones */
	struct white white;	/* what the picture gets */
};

struct live {
	struct cycle c;
	const struct buffer *now;	/* the picture that is being corrected */
	unsigned int shown;		/* the corrected picture on the screen */
	unsigned int frame, taken, corrected, frames, busy;
	int automatic;
	volatile int *copy;		/* 1: the small copy is complete, please take it. The other process sets it to 0 when it has it */
	struct meter meter;
};

static const volatile unsigned int *small_picture;

/* Checks everything first and starts nothing if it is not as Sony's live view leaves it. screen: whether live view gets the screen. If not, l.shown must stay 0. */
static void live_prepare(int screen)
{
	unsigned int addr = rd(TEXT_LAYER);
	volatile unsigned int *p;

	if (screen && (rd(READER) & 1 || rd(READER + 0x24) != 1024 || rd(READER + 0x28) != LINE - 1024 || rd(READER + 0x2c) != 683))
		stop("the screen's camera layer is not set up", rd(READER), rd(READER + 0x2c));
	if (!bank_ready(0) || !bank_ready(1))
		stop("Sony's copy commands are not in memory", 0, 0);
	if (screen && (addr < 0x90000000 || addr >= 0x9c000000 || addr & 4095))
		stop("text layer at", addr, 0);
	for (int i = 0; i < 2; i++)
		correct_prepare(buffers[i].list, buffers[i].raw, buffers[i].fixed);
	if (screen) {
		p = mmap(0, TEXT_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, open(MEM, O_RDWR | O_SYNC, 0), addr);
		if (p == MAP_FAILED)
			stop("cannot map", addr, TEXT_SIZE);
		for (unsigned int i = 0; i < TEXT_SIZE / 4; i++)
			p[i] = 0;
		munmap((void *)p, TEXT_SIZE);
	}
	small_picture = mmap(0, COLOUR_SIZE, PROT_READ, MAP_SHARED, open(MEM, O_RDONLY | O_SYNC, 0), COLOUR);
	if (small_picture == MAP_FAILED)
		stop("cannot map", COLOUR, COLOUR_SIZE);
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

static void live_light(struct live *l, unsigned int light)
{
	struct light s = light_split(light, 14, STEADY, LIVE_MOST);

	l->meter.light = s.time * s.gain / GAIN_1;
	l->meter.since = l->corrected;
	l->c.shutter = LIVE_LINES - s.time * 3 / 40;
	l->c.gain = SENSOR_GAIN(s.gain);
	l->c.light = 1;
}

/* Make the picture's nearly grey points grey. If there are few of them, the average of all points. */
static void live_white(struct live *l)
{
	struct meter *m = &l->meter;
	const struct tint *t = &m->tint[m->tint[1].count > 360];
	struct white w = m->white;

	if (t->count < 360)
		return;
	w.red = white_step(w.red, t->v, t, 6);	/* 2.2 for the gamma, times 1.4 for red and 1.8 for blue, times 2 */
	w.blue = white_step(w.blue, t->u, t, 8);
	if (w.red != m->white.red || w.blue != m->white.blue)
		l->c.white = m->white = w;
}

/* Starts the sensor's cycle. The sensor may have other settings now. */
static void live_begin(struct live *l)
{
	cycle_begin(&l->c);
	l->now = 0;
	l->frame = rd(FRAMES);
	l->meter.doing = REST;
	if (l->automatic)
		live_light(l, l->meter.light ? l->meter.light : 5 * STEADY);
	if (l->automatic && !l->meter.white.red) {
		l->meter.white = (struct white){ rd(0xf3014200) & 0xffff, rd(0xf3014204) >> 16 };	/* Sony's last choice */
		if (!white_sane(l->meter.white))
			l->meter.white = (struct white){ 664, 479 };
	}
	if (l->automatic)
		l->c.white = l->meter.white;
}

/* Measure brightness and colours in small steps, so that nothing else has to wait. ready: a picture that was just corrected, or 0. small: the small copy is complete. */
static void live_meter(struct live *l, unsigned int ready, int small)
{
	enum { STEP = 8, W = 640, H = 360, GREY = 24 };
	struct meter *m = &l->meter;
	unsigned int mean;

	if (m->doing == REST && ready && (l->copy || l->corrected - m->since >= 5)) {
		convert_start(ready, SCALER_B, 0);
		m->begin = now_us();
		m->measure = l->corrected - m->since >= 5;
		m->doing = SCALING;
	} else if (m->doing == SCALING && (small || now_us() - m->begin > 30000)) {
		convert_end(SCALER_B, small);
		m->failed += !small;
		if (m->measure)
			m->since = l->corrected;
		if (small && l->copy) {
			__sync_synchronize();
			*l->copy = 1;
		}
		m->doing = small ? COPYING : REST;
	} else if (m->doing == COPYING && !(l->copy && *l->copy)) {
		m->doing = m->measure ? READING : REST;
		m->line = m->sum = 0;
		memset(m->tint, 0, sizeof(m->tint));
	} else if (m->doing == READING) {
		for (unsigned int x = 0; x < W / 2; x += STEP / 2) {
			unsigned int uyvy = small_picture[m->line * W / 2 + x], y = uyvy >> 8 & 255;
			int u = (uyvy & 255) - 128, v = (uyvy >> 16 & 255) - 128;

			m->sum += y * y;
			for (int i = 0; y >= 32 && y <= 220 && i <= (abs(u) <= GREY && abs(v) <= GREY); i++) {
				m->tint[i].u += u;
				m->tint[i].v += v;
				m->tint[i].bright += y;
				m->tint[i].count++;
			}
		}
		m->line += STEP;
		if (m->line < H)
			return;
		m->doing = REST;
		live_white(l);
		mean = m->sum / (W / STEP * (H / STEP)) + 1;
		mean = divide(BRIGHTNESS * BRIGHTNESS * 64, mean);	/* 64: as bright as it should be */
		mean = mean < 8 ? 8 : mean > 512 ? 512 : mean;
		m->wanted = m->light * mean / 64;
		if (m->wanted < 14)
			m->wanted = 14;
		if (mean < 61 || mean > 67)
			live_light(l, m->wanted);
	}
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
	if (l->automatic)
		live_meter(l, ready, done >> SMALL_DONE & 1);
	live_show(l);
	return ready;
}

/* Finish the picture that is on its way, then stop the sensor's cycle. Gives up after 100 ms. */
static void live_stop(struct live *l)
{
	unsigned int begin = now_us();

	while ((!cycle_rests(&l->c) || l->now || l->meter.doing == SCALING || l->meter.doing == COPYING) && now_us() - begin < 100000)
		live_step(l);
	cycle_end(&l->c);
}
