#pragma once
/*
 * Live view under mainline: takes 25 pictures a second (picture.h), lets the raw engine correct each one (correct.h) and shows it on the camera's screen.
 *
 * The screen has two layers. The lower one, reader 0xf3441200, takes corrected pictures and scales them, as Sony's software set it up. The upper one has Linux's text, so it is made transparent.
 * A reader works through one picture and stops, so it is started again for every frame of the screen.
 * With l.copy set, somebody else gets a small copy of every picture (serve.c).
 * With l.automatic set, light time and gain follow the brightness of a small copy of every fifth picture (light.h), and the white balance makes those parts grey that can be grey (white.h).
 * l.wish has what the photographer set, and live view shows what the photo will look like (android/camera/decide.h).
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
#include "../android/camera/decide.h"
#include "scene.h"
#include "zones.h"
#include "wait.h"

#define READER		0xf3441200
#define READER_ON	3
#define FRAMES		0xf3402098	/* counts the frames of the screen, 50 a second */
#define TEXT_LAYER	0xf3441320	/* the address of its picture, 640x480 with 16 bits a pixel */
#define TEXT_SIZE	(640 * 480 * 2)
#define RAW_ADDRESS	0xf38812a0	/* where the writer puts the raw picture, from the start of the RAM */

static const struct buffer { unsigned int raw, fixed; } buffers[2] = { { RAW_A, FIXED_A }, { RAW_B, FIXED_B } };	/* each has the list of the same number */

enum { REST = 0, SCALING, COPYING, READING };
struct meter {
	int doing, measure;
	unsigned int ready;	/* a corrected picture that waits for the converter */
	unsigned int since, begin, line, sum, failed;
	int light;		/* time + gain of the sensor now (light.h), 0 if that is not known */
	struct light sensor;	/* the same */
	int need;		/* the light of a picture with the brightness that light.h aims at. Can be more than live view is able to do */
	int off;		/* how much brighter than that the photo will be */
	int settled;		/* the last measurement changed nothing */
	unsigned char weight[WEIGHT_W * WEIGHT_H];	/* what counts how much for the brightness */
	struct zones zones;	/* the same for METER_ALL */
	unsigned int bars[LIVE_BARS], counting[LIVE_BARS], weights;
	struct scene scene;
	struct tint tint;	/* of all points that can be grey */
	struct tint perhaps;	/* of those that can be grey if the gains are far off */
	unsigned int lost;	/* measurements without anything grey, up to WHITE_LOST */
	struct lights lights;	/* what they can be lit by */
	struct hue hue;		/* of the gains of the picture that is measured */
	struct white white;	/* what the camera found */
	struct tint card;	/* of the middle of the picture, while the photographer has it measured */
	struct white found;	/* the gains for that. They are tried on live view until the middle is grey. 0: no success */
	unsigned int number, tries;	/* number: wish.white_measure that this is about. tries: measurements that are left, 0: done */
};

struct live {
	struct cycle c;
	const struct buffer *now;	/* the picture that is being corrected */
	int waits;			/* it is not, because the development of a photo needs the engine */
	int beside;			/* what live_beside() said */
	unsigned int shown;		/* the corrected picture on the screen */
	unsigned int frame, taken, corrected, frames, busy;
	int automatic, stopping;
	struct live_wish wish;
	const volatile struct live_shared *lens;	/* what the lens can do. 0: not known, like one fixed aperture */
	int aperture;			/* of the lens now, in stops */
	int hold_light;			/* the exposure stays, because the lens looks for the focus */
	int flashes;			/* strobe.h has set the sensor's light, and nothing is measured */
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
	correct_find();
	for (int i = 0; i < 2; i++)
		correct_prepare(correct_list[i], buffers[i].raw, buffers[i].fixed);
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

static void live_sensor(struct live *l, struct light s)
{
	l->meter.sensor = s;
	l->meter.light = stops(s.time) + stops(s.gain) - 8 * STOP;
	l->meter.since = l->corrected;
	l->c.shutter = LIVE_LINES - s.time * 3 / 40;
	l->c.gain = SENSOR_GAIN(s.gain);
	l->c.light = 1;
}

static void live_light(struct live *l, int light)
{
	live_sensor(l, live_split(light));
}

/* The exposure of the next photo */
static struct exposure live_decide(struct live *l, const struct live_wish *w, int *off)
{
	static const struct live_shared fixed = { .widest = 350, .narrowest = 350, .time_least = 13760, .time_most = 500000 };

	return decide(w, l->meter.need, l->lens ? l->lens : &fixed, off);
}

/* How much the lens bends lines now, compared with 16 mm (bend.h). 0: not the kit lens */
static int live_bends(const struct live *l)
{
	return l->lens && l->lens->focal_least == 160 && l->lens->focal_most == 500 ? bend_at(l->lens->state.focal) : 0;
}

/* The tables of live view follow the zoom, if somebody wants that. */
static void live_bend(struct live *l)
{
	static int kept[2][BEND_VALUES];
	int much = l->wish.bend_follows ? live_bends(l) : BEND_ALL, before = bend_tables;

	if (much == before)
		return;
	bend_tables = much;
	for (int i = 0; i < 2; i++) {
		unsigned int entry = correct_list[i] + 16, from = rd(entry);	/* the second entry */

		if (rd(entry + 4) != 0xf3887010 || (rd(entry + 12) & 0xfff) != BEND_VALUES)
			continue;
		for (int k = 0; k < BEND_VALUES; k++) {
			if (before == BEND_ALL)
				kept[i][k] = rd(from + 4 * k);
			wr(from + 4 * k, bend_value(0, kept[i][k], 0));
		}
	}
}

/* What the picture gets */
static struct white live_gains(const struct live *l)
{
	return l->meter.tries ? l->meter.found : white_wished(&l->wish, l->meter.white);
}

/* Live view becomes as bright as the photo will be, as far as it can. */
static void live_follow(struct live *l)
{
	int light = light_of(live_decide(l, &l->wish, &l->meter.off)) + l->aperture, change = light - l->meter.light;

	if (l->flashes)
		return;
	l->meter.settled = change > -STOP / 14 && change < STOP / 14;
	if (!l->meter.settled)
		live_light(l, light);
}

/* What counts how much. While a grey card is measured, only that: white paper would be too bright to tell its colour. */
static void live_weights(struct live *l)
{
	struct live_wish w = l->wish;

	if (l->meter.tries) {
		w.metering = METER_SPOT;
		w.spot_x = w.spot_y = 500;
	}
	weights_make(l->meter.weight, &w);
	zones_place(&l->meter.zones, &w);
}

/* What the last measurement says about the light. brighter: how much brighter than wanted the picture is, by the weights. zones: METER_ALL */
static void live_need(struct live *l, int brighter, int zones)
{
	struct meter *m = &l->meter;
	int light = m->light - l->aperture;

	if (!zones)
		m->need = light - brighter;
	else if (!m->need)
		m->need = light - zones_brighter(&m->zones, brighter, light);
	else
		m->need += zones_calm(light - zones_brighter(&m->zones, brighter, light) - m->need);
}

/* The aperture has changed. The pictures that are on their way still have the old one, so they do not count. */
static void live_aperture(struct live *l, int aperture)
{
	l->aperture = aperture;
	l->meter.since = l->corrected;
	if (l->meter.need)
		live_follow(l);
}

/* The photographer changed something. */
static void live_wishes(struct live *l, const struct live_wish *w)
{
	struct white before = live_gains(l), after;

	l->wish = *w;
	if (w->white_measure != l->meter.number) {
		l->meter.tries = 0;
		l->meter.found = live_gains(l);
		l->meter.tries = w->white_measure ? 12 : 0;
		l->meter.number = w->white_measure;
	}
	live_weights(l);
	after = live_gains(l);
	if (after.red != before.red || after.blue != before.blue) {
		l->c.white = after;
		l->meter.since = l->corrected;	/* the pictures that are on their way have the old gains */
	}
	if (l->meter.need)
		live_follow(l);
}

/* A measurement of the colours is complete. */
static void live_white(struct live *l)
{
	struct meter *m = &l->meter;

	if (m->tries) {
		struct hue to = m->card.count >= 50 ? white_of(&m->card, m->hue) : m->hue;
		int grey = m->card.count >= 50 && white_near(to, m->hue);

		m->tries = grey ? 0 : m->tries - 1;
		m->found = grey || m->tries ? white_gains(to) : (struct white){ 0 };
	} else if (!l->wish.kelvin && !l->wish.white_red && !(l->wish.hold & HOLD_WHITE)) {
		m->lost = m->tint.count >= WHITE_FEW ? 0 : m->lost + (m->lost < WHITE_LOST);
		m->white = white_next(m->white, &m->tint, m->lost == WHITE_LOST ? &m->perhaps : 0, m->hue, &m->lights);
	}
	l->c.white = live_gains(l);
}

static int converting;	/* the small copy is being made */

/* Starts the sensor's cycle. The sensor may have other settings now. */
static void live_begin(struct live *l)
{
	cycle_begin(&l->c);
	l->now = 0;
	l->waits = 0;
	l->frame = rd(FRAMES);
	l->meter.doing = REST;
	l->meter.ready = converting = 0;
	if (l->automatic)
		live_light(l, l->meter.light ? l->meter.light : stops(5 * STEADY));
	if (!l->meter.weight[0] && !l->wish.metering)
		live_weights(l);
	if (l->automatic && !l->meter.white.red) {
		l->meter.lost = WHITE_LOST;	/* what follows is only a guess */
		l->meter.white = (struct white){ rd(0xf3014200) & 0xffff, rd(0xf3014204) >> 16 };	/* Sony's last choice */
		if (!white_sane(l->meter.white))
			l->meter.white = (struct white){ 664, 479 };
	}
	if (l->automatic)
		l->c.white = live_gains(l);
}

/* The development of a photo goes on while live view runs (photo.h). Does a small part of it. Returns which units live view must not start now. */
static int (*live_beside)(void);
enum { NO_CORRECTION = 1, NO_CONVERTER = 2 };

/* Measure brightness and colours in small steps, so that nothing else has to wait. ready: a picture that was just corrected, or 0. small: the small copy is complete. */
static void live_meter(struct live *l, unsigned int ready, int small)
{
	enum { STEP = 8, W = 640, H = 360, CARD = 48 };
	struct meter *m = &l->meter;

	if (ready || l->stopping)
		m->ready = m->doing == REST && !l->stopping && (l->copy || l->corrected - m->since >= 5) ? ready : 0;
	if (m->ready && !(l->beside & NO_CONVERTER)) {
		int part = l->copy && l->wish.closer >= 2;	/* it says nothing about the light of all of the picture */

		m->measure = l->corrected - m->since >= 5 && !part && !l->flashes;
		m->hue = white_hue(live_gains(l));
		if (part)
			convert_look = look_closer(l->wish.closer < 8 ? l->wish.closer : 8, l->wish.closer_x, l->wish.closer_y);
		converting = 1;
		convert_start(m->ready, SCALER_B, 0);
		m->ready = 0;
		m->begin = now_us();
		m->doing = SCALING;
	} else if (m->doing == SCALING && (small || now_us() - m->begin > 30000)) {
		convert_end(SCALER_B, small);
		converting = 0;
		m->failed += !small;
		if (m->measure)
			m->since = l->corrected;
		if (small && l->copy) {
			__sync_synchronize();
			*l->copy = 1;
			wake(l->copy);
		}
		m->doing = small ? COPYING : REST;
	} else if (m->doing == COPYING && !(l->copy && *l->copy)) {
		m->doing = m->measure ? READING : REST;
		m->line = m->sum = m->weights = 0;
		m->tint = m->perhaps = m->card = (struct tint){ 0 };
		m->lights = white_lights(m->need ? m->need : 10 * STOP);
		memset(m->counting, 0, sizeof(m->counting));
		memset(m->zones.sum, 0, sizeof(m->zones.sum));
	} else if (m->doing == READING) {
		const unsigned char *weight = m->weight + m->line / STEP * WEIGHT_W;
		unsigned char bright[WEIGHT_W], *next = bright;
		int card;

		for (unsigned int x = 0; x < W / 2; x += STEP / 2) {
			unsigned int uyvy = small_picture[m->line * W / 2 + x], y = uyvy >> 8 & 255;
			int u = (uyvy & 255) - 128, v = (uyvy >> 16 & 255) - 128, grey = y >= 32 && y <= 220 ? white_grey(&m->lights, m->hue, y, u, v) : COLOURED;

			*next++ = y;
			m->sum += y * y * *weight;
			m->weights += *weight++;
			m->zones.sum[x / (STEP / 2 * ZONE)] += y * y;
			m->counting[y / (256 / LIVE_BARS)]++;
			if (grey)
				tint_add(grey == GREY ? &m->tint : &m->perhaps, y, u, v);
			if (m->tries && y >= 32 && y <= 220 && abs((int)m->line - H / 2) <= CARD && abs((int)x - W / 4) <= CARD / 2)
				tint_add(&m->card, y, u, v);
		}
		scene_line(&m->scene, m->line / STEP, bright);
		m->line += STEP;
		if (m->line % (STEP * ZONE) == 0)
			zones_row(&m->zones, m->line / (STEP * ZONE) - 1);
		if (m->line < H)
			return;
		scene_done(&m->scene, m->light);
		m->doing = REST;
		card = m->tries;
		live_white(l);
		live_bend(l);
		memcpy(m->bars, m->counting, sizeof(m->bars));
		if (!(l->wish.hold & HOLD_EXPOSURE || l->hold_light) || !m->need)
			live_need(l, brighter_than_wanted(divide(m->sum, m->weights + !m->weights)), !l->wish.metering && !card);
		if (card && !m->tries)
			live_weights(l);
		live_follow(l);
	}
}

/* One turn of the loop. Returns the address of a corrected picture when one is complete. */
static unsigned int live_step(struct live *l)
{
	unsigned int done, ready = 0;

	l->beside = live_beside ? live_beside() : 0;
	front_end_event();
	cycle_step(&l->c, 1);
	done = unit_interrupts(&l->c);
	if (done >> WRITER_DONE & 1) {
		unsigned int raw = rd(RAW_ADDRESS) + 0x80000000;

		l->taken++;
		l->busy += !!l->now;
		if (l->waits)
			l->now = 0;	/* the new one is better */
		for (int i = 0; i < 2 && !l->now; i++)	/* one start only: a picture that comes while the last one is still being corrected is left out */
			if (buffers[i].raw == raw) {
				l->now = &buffers[i];
				l->waits = 1;
			}
	}
	if (l->waits && !(l->beside & NO_CORRECTION) && !(l->c.half && l->c.writing)) {	/* not while the next raw picture is written */
		l->waits = 0;
		correct_start(correct_list[l->now - buffers]);
	}
	if (l->now && !l->waits && correct_done()) {
		ready = l->shown = l->now->fixed;
		l->now = 0;
		l->corrected++;
	}
	if (l->automatic)
		live_meter(l, ready, done >> SMALL_DONE & 1);
	live_show(l);
	return ready;
}

static void (*live_meanwhile)(struct live *l);	/* what can be done before a photo while live_stop() waits, in small steps */

/* Finish the picture that is on its way, then stop the sensor's cycle. No measurement begins any more: one for each picture would cover the gap between two pictures, and a photo that does not begin
 * in that gap often fails. Gives up after 100 ms. */
static void live_stop(struct live *l)
{
	unsigned int begin = now_us();

	l->stopping = 1;
	while ((!cycle_rests(&l->c) || l->now || l->meter.doing == SCALING || l->meter.doing == COPYING) && now_us() - begin < 100000) {
		live_step(l);
		if (live_meanwhile)
			live_meanwhile(l);
	}
	if (now_us() - begin >= 100000)
		printf("live view did not come to rest: half %u next %u armed %u at %u us, correcting %d, measuring %d\n", l->c.half, l->c.next, l->c.armed, (ticks() - l->c.sync_at) / 2, !!l->now, l->meter.doing);
	l->stopping = 0;
	cycle_end(&l->c);
}
