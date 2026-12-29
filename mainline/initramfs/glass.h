#pragma once
/*
 * The lens for Android: a process of its own, on a core of its own, that talks with the lens all the time (lens.h), sets the aperture and finds the focus (autofocus.h). serve.c starts it.
 * The lens wants an answer 50 times a second, also while a photo is taken: after an hour of silence it did not listen any more until its power was cut.
 */
#include "../android/camera/shared.h"
#include "../android/camera/decide.h"
#define LENS_SUPPLY(on) glass_supply(on)
static int glass_supply(int on);
#include "lens.h"
#include "autofocus.h"
#include "subject.h"

#define SUPPLY		"/sys/bus/platform/devices/f2405600.front/lens_supply"	/* drivers/front-cxd90014.c */
#define SYNC_AT		0xf3c30038	/* ticks() at the sensor's last sync, picture.h */
#define PICTURE_DELAY	90000		/* us from the first light of a live view picture until its sharpness is known */
#define CLOSEST		4000		/* thousandths of a dioptre: 0.25 m. What the lens says about it is not traced */
#define ARRIVES		400000		/* us. A lens that is not where it should be by now does not get there */

/* What serve.c's processes tell each other about the lens */
struct glass {
	volatile int open;		/* serve: the aperture that live view or the next photo wants, in stops (light.h) */
	volatile int resting;		/* serve: nobody looks, or a photo is being taken. Then the focus stays */
	volatile int aperture;		/* the real one. 0: not known */
	volatile int widest;		/* the same for the lens at this focal length */
	volatile int steady;		/* the value of "open" that the lens has reached. 0: it moves */
	volatile int searching;		/* the focus moves, so the exposure should stay */
	volatile unsigned int picture, picture_at, sharp;	/* the copying process: number, when it was ready, and sharpness of the last picture */
};

static int glass_supply(int on)
{
	static int said = 1;
	char text[8] = { 0 };
	int fd = open(SUPPLY, O_RDWR), n;

	if (fd < 0)
		return -1;
	if (on != said && write(fd, on ? "1" : "0", 1) == 1)
		said = on;
	lseek(fd, 0, SEEK_SET);
	n = read(fd, text, 7);
	close(fd);
	return n > 0 ? atoi(text) : -1;
}

/* How much neighbouring points differ, in the part of the picture that the photographer wants to be sharp: 640x360 UYVY. In relation to the brightness, so that this does not count. */
static unsigned int sharpness(const unsigned int *picture, struct place at)
{
	unsigned int wide, high, x0 = place_points(at.x, at.wide, 320, 16, &wide), y0 = place_points(at.y, at.high, 360, 24, &high), sum = 0, light = 0, step = high > 180 ? 2 : 1;

	for (unsigned int y = y0; y < y0 + high; y += step) {
		const unsigned int *p = picture + y * 320 + x0;
		int before = p[0] >> 8 & 255;

		for (unsigned int x = 1; x < wide; x++) {	/* every second point: the one between them is not much different in a picture that was made smaller */
			int now = p[x] >> 8 & 255, d = now - before;

			sum += d * d;
			light += now;
			before = now;
		}
	}
	light = divide(light, (divide(high + step - 1, step)) * (wide - 1)) + 1;
	sum = divide(sum, divide((divide(high + step - 1, step)) * (wide - 1), 256) + 1);	/* 256 times the mean square */
	return divide(sum << 6, light * light >> 6 ? light * light >> 6 : 1);
}

/* The motor's position for a distance in thousandths of a dioptre. The way of the motor is in proportion to them. */
static int glass_place(const struct lens *l, unsigned int distance, unsigned int closest)
{
	return l->focus_far + divide((l->focus_near - l->focus_far) * (distance < closest ? distance : closest), closest);
}

/* The motor's position so many thousandths of a dioptre nearer than another one, or farther */
static int glass_beside(const struct lens *l, int place, int by, unsigned int closest)
{
	int way = divide((l->focus_near - l->focus_far) * (by < 0 ? -by : by) + closest / 2, closest), to = by < 0 ? place - way : place + way;

	return to < (int)l->focus_far ? (int)l->focus_far : to > (int)l->focus_near ? (int)l->focus_near : to;
}

/* The focus. Three things happen to it: the photographer wants something else, the lens arrives, and there is a new picture. */
struct finder {
	struct focus_search search;	/* .state: SEARCH_RESTS if there is nothing to find */
	int goal;			/* where the lens was sent */
	unsigned int sent, there;	/* when, and since when it is there. 0: it is on its way */
	unsigned int begun;		/* the search */
	unsigned int sharp, other;	/* how sharp it was after the search, and how many pictures in a row are very different from that */
	int locked;			/* by the photographer, until focus_stop or another way to focus. With focus_on it follows nevertheless */
	unsigned int mode;
	unsigned int started, stopped, distance, picture;
	int by;				/* the photographer's correction, live_wish.focus_by */
};

static void finder_send(struct finder *f, struct lens *l, int to)
{
	f->goal = to;
	f->sent = now_us();
	f->there = 0;
	lens_focus_to(l, to);
}

static void finder_search(struct finder *f, struct lens *l, volatile struct live_state *state)
{
	search_begin(&f->search, l->focus, l->focus_far, l->focus_near);
	f->begun = now_us();
	state->focus = FOCUS_SEARCHES;
	finder_send(f, l, f->search.target);
}

static void finder_wish(struct finder *f, struct lens *l, volatile struct live_state *state, const struct live_wish *w, unsigned int closest)
{
	if (w->focus != f->mode)
		f->locked = f->other = 0;
	f->mode = w->focus;
	if (w->focus == FOCUS_BY_HAND) {
		f->search.state = SEARCH_RESTS;
		state->focus = FOCUS_RESTS;
		if (w->distance != f->distance)
			finder_send(f, l, glass_place(l, w->distance, closest));
		f->distance = w->distance;
	} else {
		f->distance = ~0u;
		if (w->focus_stop != f->stopped) {
			f->search.state = SEARCH_RESTS;
			f->locked = 0;
			f->other = 0;
			if (state->focus == FOCUS_SEARCHES)
				state->focus = FOCUS_RESTS;
		}
		if (w->focus_start != f->started) {
			int follows = w->focus == FOCUS_FOLLOW && w->focus_on && !f->locked && ((state->focus == FOCUS_SHARP && !f->other) || state->focus == FOCUS_SEARCHES);

			f->locked = 1;
			if (!follows)	/* it is sharp already, or will be soon */
				finder_search(f, l, state);
		} else if (w->focus_by != f->by && f->locked && f->search.state == SEARCH_RESTS) {
			finder_send(f, l, glass_beside(l, f->search.target, w->focus_by, closest));
		}
	}
	f->by = w->focus_by;
	f->started = w->focus_start;
	f->stopped = w->focus_stop;
	__sync_synchronize();
	state->focus_number = f->started;
}

/* The zoom runs: every focal length has its own places for the focus, so a search now would find nothing */
static void finder_rest(struct finder *f, volatile struct live_state *state)
{
	if (f->search.state == SEARCH_RESTS)
		return;
	f->search.state = SEARCH_RESTS;
	state->focus = FOCUS_RESTS;
}

static void finder_zoomed(struct finder *f, struct lens *l, volatile struct live_state *state, unsigned int closest)
{
	if (f->mode == FOCUS_BY_HAND)
		finder_send(f, l, glass_place(l, f->distance, closest));
	else if (!f->locked)
		state->focus = FOCUS_RESTS;	/* FOCUS_FOLLOW searches again */
}

static void finder_picture(struct finder *f, struct lens *l, volatile struct live_state *state, const struct live_wish *w, unsigned int at, unsigned int sharp)
{
	int is;

	if (f->search.state == SEARCH_RESTS) {
		if (f->locked ? !w->focus_on : w->focus != FOCUS_FOLLOW)
			return;
		f->other = state->focus == FOCUS_RESTS || sharp * 3 < f->sharp * 2 || sharp * 2 > f->sharp * 3 ? f->other + 1 : 0;
		if (f->other > 8)
			finder_search(f, l, state);
		return;
	}
	if (!f->there || (int)(at - f->there) < PICTURE_DELAY)
		return;
	is = search_picture(&f->search, sharp);
	finder_send(f, l, f->search.target);
	if (is == SEARCH_GOES_ON)
		return;
	f->sharp = sharp;
	f->other = 0;
	state->focus = is == SEARCH_FOUND ? FOCUS_SHARP : FOCUS_NOT_FOUND;
	printf("focus %s at %d in %u ms, sharpness %u\n", is == SEARCH_FOUND ? "found" : "not found", f->search.target, (now_us() - f->begun) / 1000, sharp);
}

/* The process. It never ends. */
static void glass_work(struct glass *g, volatile struct live_shared *s)
{
	static struct lens l;
	static struct finder f;
	static struct live_wish wish;
	unsigned int seen = 0, moved = 0, since = now_us(), now;
	int priority = 9, state = -1, asked = 0, zoomed = 0;

	use_cores(4);
	syscall(__NR_sched_setscheduler, 0, 1 /* SCHED_FIFO */, &priority);
	f.distance = ~0u;
	lens_begin(&l);
	for (;; usleep(lens_free(&l, l.sync) < 400 ? lens_free(&l, l.sync) : 400)) {
		unsigned int sync_at = rd(SYNC_AT);

		lens_step(&l, (ticks() - sync_at) / 2 < 100000 ? sync_at | 1 : 0);
		now = now_us();
		if (l.state != state) {
			if (l.state == LENS_RUNS || state == LENS_RUNS || l.state == LENS_GONE || l.state == LENS_NONE || l.state == LENS_CUT)
				printf("lens: state %d after %u ms, id %04x, try %u, %u reports of a fault\n", l.state, (now - since) / 1000, l.id, l.tries, l.faults);
			state = l.state;
			since = now;
		}
		if (l.state != LENS_RUNS) {
			s->able &= ~(ABLE_APERTURE | ABLE_FOCUS | ABLE_ZOOM);
			g->aperture = g->steady = g->searching = 0;
			f.search.state = SEARCH_RESTS;
			f.distance = ~0u;
			s->state.focus = FOCUS_RESTS;
			asked = zoomed = 0;
			if ((l.state == LENS_NONE || l.state == LENS_GONE) && now - since > (l.state == LENS_NONE ? 1000000 : 30000000)) {	/* is there one now? */
				since = now;
				if (!pin_get(LENS_IS_THERE))
					lens_begin(&l);
			}
			continue;
		}
		if (!l.pictures || !l.focus_near)
			continue;

		g->widest = lens_stops(l.widest);
		s->widest = aperture_name(g->widest);
		s->narrowest = aperture_name(lens_stops(l.narrowest));
		s->state.focal = l.focal_marked;
		s->focal_least = l.id == LENS_KIT ? 160 : l.focal_marked;
		s->focal_most = l.id == LENS_KIT ? 500 : l.focal_marked;
		s->closest = CLOSEST;
		s->state.distance = l.focus <= l.focus_far ? 0 : divide((l.focus - l.focus_far) * CLOSEST, l.focus_near - l.focus_far);
		__sync_synchronize();
		s->able |= (l.widest < l.narrowest ? ABLE_APERTURE : 0) | (lens_able(&l, 0x1d) ? ABLE_FOCUS : 0) | (l.id == LENS_KIT && lens_able(&l, 0x1e) ? ABLE_ZOOM : 0);

		if (g->open && g->open != asked) {
			asked = g->open;
			lens_aperture(&l, asked);
			moved = now;
			g->steady = 0;
		}
		if (g->aperture != lens_stops(l.aperture)) {
			g->aperture = lens_stops(l.aperture);
			moved = now;
		}
		g->steady = now - moved > 80000 ? asked : 0;

		if (wishes_read(s, &wish, &seen))
			finder_wish(&f, &l, &s->state, &wish, CLOSEST);
		lens_zoom(&l, g->resting || !(s->able & ABLE_ZOOM) ? 0 : wish.zoom);
		if (l.zooms)
			finder_rest(&f, &s->state);
		else if (zoomed) {
			printf("zoom: %u.%u mm\n", l.focal / 10, l.focal % 10);
			finder_zoomed(&f, &l, &s->state, CLOSEST);
		}
		zoomed = l.zooms;
		if (!f.there && (((int)l.focus - f.goal < 3 && f.goal - (int)l.focus < 3) || now - f.sent > ARRIVES))
			f.there = now | 1;
		if (g->resting && f.there)
			f.there = now | 1;
		if (g->picture != f.picture) {
			f.picture = g->picture;
			if (!g->resting && !l.zooms)
				finder_picture(&f, &l, &s->state, &wish, g->picture_at, g->sharp);
		}
		g->searching = f.search.state != SEARCH_RESTS;
	}
}
