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
/*
 * us. When the light of a live view picture fell, counted back from the moment when its small copy is ready. The sensor's lines are read in the first 9 ms after a sync, light falls on each for up to 20 ms before that, and the
 * copy is ready 22 to 26 ms after the sync (docs/hardware.md, "The cycle"). An order for the lens goes out 10 ms after a sync. So the last one before the light went out 52 to 56 ms before the copy was ready, one in the middle of
 * the light 32 to 36 ms and one right behind it 12 to 16 ms before: these limits lie between them.
 * The lens has 10% of its way left 11 ms after an order (Sony's recording lens2, 28 moves).
 */
#define LIGHT_BEGINS	43000
#define LIGHT_ENDS	23000
#define LATE		40000		/* us. The lens tells where it was measured, too, always two syncs late. We take it that only the message is late. If it was the lens, it would get everywhere so much later */
#define PAUSE		12000		/* us. An order that is given so long after a picture was ready goes out right behind the light of the next one */
#define PERIOD		40000		/* us from picture to picture */
#define SEARCH_MOST	700000		/* us. Then the best place that was seen has to do */
#define CLOSEST		4000		/* thousandths of a dioptre: 0.25 m. What the lens says about it is not traced */
#define ARRIVES		400000		/* us. A lens that is not where it should be by now does not get there */
#define RECENT		100000		/* us. An older picture says nothing about what the camera sees now */

enum { ONE = 17 };	/* glass.places: only one thing counts, a face or something that is followed */

/* What serve.c's processes tell each other about the lens */
struct glass {
	volatile int open;		/* serve: the aperture that live view or the next photo wants, in stops (light.h) */
	volatile int leaving, left;	/* serve: the program ends. The answer: what lens_leaves() said */
	volatile int resting;		/* serve: nobody looks, or a photo is being taken. Then the focus stays */
	volatile int aperture;		/* the real one. 0: not known */
	volatile int widest;		/* the same for the lens at this focal length */
	volatile int steady;		/* the value of "open" that the lens has reached. 0: it moves */
	volatile int searching;		/* the focus moves, so the exposure should stay */
	volatile unsigned int picture, picture_at;	/* the copying process: number, and when it was ready, of the last picture */
	volatile unsigned int places, sharp[WINDOWS];	/* how many places it looked at (subject.h) or ONE, and their sharpness */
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

/* How the next photo gets its focus. Each one says so in the log: a photo out of focus without a word is worse than a late one. */
enum how { NOT_ASKED, BY_HAND, FOUND, WAS_READY, NOT_FOUND, STILL_SEARCHES, BROKEN_OFF };
static const char *const how_says[] = { "nobody asked for it", "by hand", "found", "ready from before", "not found", "GIVEN UP, the search still runs", "BROKEN OFF before it was found" };

#define RESTS		100000		/* us. The longest that the lens said that it moves was 60 ms, so after this time nobody asks it any more */

/*
 * What the phase detection of the front end says about a picture. Its processor writes it into its own memory, for the settings in bank 0 or 1, and Sony's software copies it from there (found in the program, and in three copies of
 * the memory). Reading it changes nothing. That the processor also does this for our pictures is not proved yet, so nothing depends on it: the line of a search shows it, to compare it with the places where the lens was.
 * Three words: the picture's name as in FE_FRAME, how many points there are, 1. Then five for each point: bit 5 says that it is sure and the upper half is how far the two images are apart, then the same with the gain of that
 * place in the picture, then three for the contrast. The first 179 points are 17 rows from the top, of 11 and 10 in turn, from the left. They reach over 9 tenths of the width and 19 twentieths of the height, from middle to middle.
 */
#define PHASE_NAME	0xfc0100f0
static const unsigned int phase_bank[2] = { 0xfc011d00, 0xfc012e00 };
#define PHASE_COUNT	0x00b400ce
struct phase { int way[WINDOWS]; unsigned int sure[WINDOWS]; };	/* the middle one of the sure points in each window, in 32nds, and how many of them there are */

static int phase_read(struct phase *to, const struct live_wish *w)
{
	struct window at[WINDOWS];
	unsigned int count = places_wished(w, &(struct live_face){ 0 }, at), name = rd(PHASE_NAME), from = 0;

	*to = (struct phase){ { 0 } };
	for (int i = 0; i < 2; i++)
		if (rd(phase_bank[i]) == name && rd(phase_bank[i] + 4) == PHASE_COUNT)
			from = phase_bank[i] + 12;
	if (!from || !name)
		return 0;
	for (unsigned int i = 0; i < count; i++) {
		int way[179], n = 0;

		for (unsigned int row = 0, point = 0; row < 17; row++)
			for (unsigned int k = 0; k < 11 - (row & 1); k++, point++) {
				int x = 50 + 90 * k + 45 * (row & 1) - at[i].x, y = 25 + row * 475 / 8 - at[i].y, v, j;

				if (x * 2 > (int)at[i].wide || -x * 2 > (int)at[i].wide || y * 2 > (int)at[i].high || -y * 2 > (int)at[i].high || !(rd(from + 20 * point) & 0x20))
					continue;
				v = (int)rd(from + 20 * point + 4) >> 5;
				for (j = n++; j && way[j - 1] > v; j--)
					way[j] = way[j - 1];
				way[j] = v;
			}
		to->sure[i] = n;
		to->way[i] = n ? way[n / 2] : 0;
	}
	return 1;
}

/* Sony gives the lens an order while it sweeps, but none was recorded that went out while the lens was on its way to a place, two syncs or three. 1: we do that, and a search is 20 ms shorter. Not proved on the camera */
static int focus_hasty;

/* The focus. Three things happen to it: the photographer wants something else, the lens arrives, and there is a new picture. */
struct finder {
	enum how how;
	unsigned int how_at;		/* since when. WAS_READY: when it was found */
	int asked;			/* the photographer wants the focus, and nothing has been done about it yet: that takes a picture of now, and a zoom that rests. 2: what was found before may do */
	unsigned int picture_at;	/* when the last picture was ready */
	struct focus_search search;	/* .state: SEARCH_RESTS if there is nothing to find */
	int careful;			/* this search waits at each place for a picture of the lens at rest */
	int checks;			/* the next picture of the lens at rest shows whether the place is right. 2: nobody is told about it before that */
	int trust;			/* a check that is good adds 1, one that is not takes 8. Above 0 a search is believed before its check, below -8 all are careful */
	int goal, from;			/* where the lens was sent, and where it was before */
	int waits;			/* that order has not gone out yet. 2: the lens still goes to the place before, and gets it after that */
	struct { unsigned int at; int from, to; } gone[4];	/* the last orders, the newest first */
	unsigned int sent, there;	/* when it was sent, and since when it is there. 0: it is on its way */
	unsigned int ahead;		/* the number of the last picture after which the lens was sent on */
	unsigned int begun;		/* the search */
	unsigned int margin;		/* us. How near an order came to LIGHT_BEGINS or LIGHT_ENDS in this search: if these are right it is 7 or more */
	unsigned int sharp, all;	/* how sharp it was after the search: the windows that counted, and all of them. 0: not known yet */
	struct { int at; struct phase phase; } shows[8];	/* for the pictures of the search */
	unsigned int shown;
	unsigned int recent[4], rested;	/* the same of the last pictures with the lens at rest, and how many there were */
	unsigned int noise;		/* how much the sharpness changes from one picture to the next, in 16384ths */
	unsigned int other, calm;	/* how many pictures in a row are very different from that, and how many are like the one before */
	unsigned int last[WINDOWS], many, windows, fresh;	/* the last picture's sharpness, how many windows it has, and a bit for each. fresh: it was taken with the lens at rest and shows what is wanted now */
	unsigned int changed;		/* when something else was wanted */
	int zoomed;			/* the zoom ran at the last look */
	int locked;			/* by the photographer, until focus_stop or another way to focus. With focus_on it follows nevertheless */
	unsigned int mode;
	unsigned int started, stopped, distance, picture;
	int by;				/* the photographer's correction, live_wish.focus_by */
	unsigned int x, y, size, closer;	/* and the place, live_wish.focus_x and so on */
};

/* Whether a time is before another one, by less than a second. now_us() runs round every 71.6 minutes, so of two times that are far from each other nobody can tell which was first */
static int just_before(unsigned int at, unsigned int then) { return then - at - 1 < 1000000; }

static void finder_is(struct finder *f, enum how how)
{
	f->how = how;
	f->how_at = now_us();
}

static int finder_moves(const struct lens *l) { return !focus_hasty && l->focus_moves && now_us() - l->order_at < RESTS; }

static void finder_send(struct finder *f, struct lens *l, int to)
{
	if (!f->waits)
		f->from = now_us() - f->gone[0].at < 200000 ? f->goal : (int)l->focus;
	f->goal = to;
	f->sent = now_us();
	f->there = f->fresh = f->rested = 0;
	for (int i = 0; i < 4; i++)
		f->recent[i] = 0;
	f->waits = finder_moves(l) ? 2 : lens_focus_to(l, to);
}

/* Remembers when each order went out. */
static void finder_went(struct finder *f, struct lens *l)
{
	if (f->waits == 2 && !finder_moves(l)) {
		f->waits = lens_focus_to(l, f->goal);
		return;
	}
	if (f->waits != 1 || l->order_size)
		return;
	for (int i = 3; i; i--)
		f->gone[i] = f->gone[i - 1];
	f->gone[0].at = l->order_at;
	f->gone[0].from = f->from;
	f->gone[0].to = f->goal;
	f->waits = 0;
}

/* Where the lens was while the light of this picture fell. 0: it moved */
static int finder_where(const struct finder *f, const struct lens *l, unsigned int ready)
{
	int where = l->focus;

	for (int i = 0; i < 4; i++) {
		unsigned int at = f->gone[i].at;

		if (just_before(ready - LIGHT_ENDS, at))	/* it went out after the light */
			where = f->gone[i].from;
		else if (just_before(ready - LIGHT_BEGINS, at))
			return 0;
		else
			return ready - at < 200000 ? f->gone[i].to : where;
	}
	return where;
}

static void finder_margin(struct finder *f, unsigned int ready)
{
	for (int i = 0; i < 2; i++) {
		unsigned int age = ready - f->gone[i].at, a = age > LIGHT_BEGINS ? age - LIGHT_BEGINS : LIGHT_BEGINS - age, b = age > LIGHT_ENDS ? age - LIGHT_ENDS : LIGHT_ENDS - age;

		if (age < 100000)
			f->margin = a < f->margin && a < b ? a : b < f->margin ? b : f->margin;
	}
}

/* Whether the lens was where it was sent last, and already for a while, when the light of this picture began */
static int finder_rests(const struct finder *f, unsigned int ready) { return !f->waits && !just_before(ready - LIGHT_BEGINS - LATE, f->gone[0].at); }

static void finder_shows(struct finder *f, const struct live_wish *w, int at)
{
	if (f->many != ONE && f->shown < 8 && phase_read(&f->shows[f->shown].phase, w))
		f->shows[f->shown++].at = at;
}

/* For each place of the lens: how far the images were apart in the windows that counted, and in brackets how many points say so */
static void finder_shown(const struct finder *f)
{
	for (unsigned int i = 0; i < f->shown; i++) {
		const struct phase *p = &f->shows[i].phase;

		printf("%s%d", i ? "; " : "phase: ", f->shows[i].at);
		for (int k = 0; k < WINDOWS; k++)
			if (f->search.windows >> k & 1)
				printf(" %d(%u)", p->way[k], p->sure[k]);
	}
	printf("%s", f->shown ? "\n" : "phase: nothing\n");
}

/* What came of the search */
static void finder_tells(struct finder *f, volatile struct live_state *state, int found)
{
	char seen[SEEN * 16] = "";
	int n = 0;

	finder_is(f, found ? FOUND : NOT_FOUND);
	state->focus_windows = f->many == ONE ? FOCUS_ON_ONE : f->search.windows;
	__sync_synchronize();
	state->focus = found ? FOCUS_SHARP : FOCUS_NOT_FOUND;
	for (unsigned int i = 0; i < f->search.count; i++)
		n += snprintf(seen + n, sizeof(seen) - n, " %d:%u", f->search.seen[i].at, search_sum(f->search.seen[i].sharp, f->search.windows));
	printf("focus %s at %d in %u ms, %u pictures, windows %x, sharpness %u, noise %u/1024, margin %u ms%s; seen%s\n", found ? "found" : "not found", f->search.target, (now_us() - f->begun) / 1000, f->search.count, f->search.windows, f->search.best, f->noise / 16, f->margin / 1000, f->careful ? ", careful" : "", seen);
}

/* A picture more for the search, or the time is over. */
static void finder_step(struct finder *f, struct lens *l, volatile struct live_state *state, int is)
{
	if (is == SEARCH_GOES_ON) {
		if (f->careful)
			finder_send(f, l, f->search.target);
		return;
	}
	finder_send(f, l, f->search.target);
	f->sharp = f->other = 0;
	f->checks = is == SEARCH_FAILED ? 0 : f->careful || f->trust > 0 ? 1 : 2;
	if (f->checks != 2)
		finder_tells(f, state, is == SEARCH_FOUND);
}

/* The peak of the sharpness is as wide as the depth of field allows: about six times that, in live view's few points. With a short focal length the search can take long steps.
 * The depth of field to one side is f-number * 20 / mm^2 dioptres (for a blur of 0.02 mm), and the motor's way is CLOSEST. */
static int finder_stride(const struct lens *l)
{
	return l->focal ? divide(aperture_name(lens_stops(l->aperture)) * 35 * (l->focus_near - l->focus_far), l->focal * l->focal) : 0;
}

static void finder_search(struct finder *f, struct lens *l, volatile struct live_state *state, int careful)
{
	int here = f->fresh;

	f->shown = 0;
	f->margin = 99000;
	search_begin(&f->search, l->focus, l->focus_far, l->focus_near, f->windows, finder_stride(l), f->noise / 16);
	f->begun = now_us();
	f->checks = 0;
	f->careful = careful || f->trust < -8;
	finder_is(f, STILL_SEARCHES);
	state->focus = FOCUS_SEARCHES;
	if (here)	/* the last picture is already the first one of the search */
		finder_step(f, l, state, search_picture(&f->search, l->focus, f->last));
	else
		finder_send(f, l, f->search.target);
}

/* The lens does not wait for what the last picture shows: it goes on right behind the light of each one. */
static void finder_goes_on(struct finder *f, struct lens *l, volatile struct live_state *state)
{
	unsigned int since = now_us() - f->picture_at;
	int to;

	if (f->search.state == SEARCH_RESTS)
		return;
	if (now_us() - f->begun > (f->careful ? 2 * SEARCH_MOST : SEARCH_MOST)) {
		finder_step(f, l, state, f->search.count ? search_decide(&f->search, f->goal, 1) : search_ends(&f->search, SEARCH_FAILED, f->search.begin));
		return;
	}
	if (f->careful || f->waits || finder_moves(l) || f->ahead == f->picture || since < PAUSE || (since > PERIOD - PAUSE && since < PERIOD + PAUSE))
		return;
	f->ahead = f->picture;
	to = search_ahead(&f->search, f->goal);
	if (to != f->goal)
		finder_send(f, l, to);
}

/* The lens rests where the search has sent it: is it as sharp there as it has to be? */
static void finder_checks(struct finder *f, struct lens *l, volatile struct live_state *state)
{
	unsigned int is = search_sum(f->last, f->search.windows), best = f->search.best, less = divide(best, 1024) * (40 + f->noise / 4);	/* what noise and a hand make of it */
	int good = is >= best - (less < best / 8 ? less : best / 8), told = f->checks == 1;

	f->checks = 0;
	printf("check at %d: sharpness %u after %u, %s\n", f->goal, is, best, good ? "good" : "NOT AS SHARP");
	f->trust = good ? f->trust + (f->trust < 4) : f->careful ? f->trust : f->trust < -12 ? -20 : f->trust - 8;
	if (good || f->careful) {
		if (!told)
			finder_tells(f, state, good);
		return;
	}
	finder_search(f, l, state, 1);
}

/* Whether the focus was found and everything still looks as it did then. A search that began by itself will find it soon, that is as good.
 * A hand that is not quite still makes some pictures less sharp and none sharper, so the best one of the last four counts. A twelfth less is what a lens makes of it that is twice the depth of field away. The last one must not
 * be much worse, or the camera was turned just now. */
static int finder_ready(const struct finder *f, const volatile struct live_state *state)
{
	unsigned int now = 0, last = search_sum(f->last, f->search.windows);

	if (f->search.state != SEARCH_RESTS || f->checks == 2)
		return 1;
	for (int i = 0; i < 4; i++)
		now = f->recent[i] > now ? f->recent[i] : now;
	return state->focus == FOCUS_SHARP && !f->other && (!f->sharp || (f->fresh && last >= f->sharp - f->sharp / 6 && now >= f->sharp - f->sharp / 12 && now <= f->sharp + f->sharp / 4));
}

/* What the photographer has asked for, as soon as there is something to go by. */
static void finder_answer(struct finder *f, struct lens *l, volatile struct live_state *state)
{
	if (!f->asked || l->zooms || now_us() - f->picture_at >= RECENT)
		return;
	if (f->asked != 2 || !finder_ready(f, state))
		finder_search(f, l, state, 0);
	else if (f->how == FOUND)
		f->how = WAS_READY;
	f->asked = 0;
}

static int finder_busy(const struct finder *f) { return f->asked || f->search.state != SEARCH_RESTS || f->checks == 2; }

/* The search ends before it has found anything. */
static void finder_ends(struct finder *f, volatile struct live_state *state)
{
	if (finder_busy(f))
		finder_is(f, BROKEN_OFF);
	f->asked = f->checks = 0;
	f->search.state = SEARCH_RESTS;
	if (state->focus == FOCUS_SEARCHES)
		state->focus = FOCUS_RESTS;
}

/* photo: one waits for the focus. Then the button may be up again, and the search goes on until it is done. */
static void finder_wish(struct finder *f, struct lens *l, volatile struct live_state *state, const struct live_wish *w, unsigned int closest, int photo)
{
	int later = photo && finder_busy(f) && w->focus_start == f->started && w->focus == f->mode;

	if (w->focus != f->mode) {
		f->locked = f->other = 0;
		finder_is(f, NOT_ASKED);
	}
	f->mode = w->focus;
	if (w->closer != f->closer) {	/* everything looks different now, but it is as sharp as it was */
		f->closer = w->closer;
		f->other = f->calm = 0;
	}
	if (w->focus_x != f->x || w->focus_y != f->y || w->focus_size != f->size) {	/* another place: what is known is about the old one */
		f->x = w->focus_x, f->y = w->focus_y, f->size = w->focus_size;
		f->changed = now_us();
		f->fresh = 0;
		if (!f->locked) {
			f->search.state = SEARCH_RESTS;
			f->checks = 0;
			state->focus = FOCUS_RESTS;
			finder_is(f, NOT_ASKED);
		} else if (f->search.state != SEARCH_RESTS || f->checks == 2) {
			finder_search(f, l, state, 0);
		}
	}
	if (w->focus == FOCUS_BY_HAND) {
		f->search.state = SEARCH_RESTS;
		f->asked = f->checks = 0;
		if (f->how != BY_HAND)
			finder_is(f, BY_HAND);
		state->focus = FOCUS_RESTS;
		if (w->distance != f->distance)
			finder_send(f, l, glass_place(l, w->distance, closest));
		f->distance = w->distance;
	} else {
		f->distance = ~0u;
		if (w->focus_stop != f->stopped && !later) {
			finder_ends(f, state);
			f->locked = 0;
			f->other = 0;
		}
		if (w->focus_start != f->started) {
			f->asked = !f->locked && (w->focus_early || (w->focus == FOCUS_FOLLOW && w->focus_on)) ? 2 : 1;
			f->locked = 1;
		} else if (w->focus_by != f->by && f->locked && !finder_busy(f)) {
			f->checks = 0;
			finder_send(f, l, glass_beside(l, f->search.target, w->focus_by, closest));
		}
	}
	f->by = w->focus_by;
	f->started = w->focus_start;
	if (!later)
		f->stopped = w->focus_stop;
}

/* The zoom runs: every focal length has its own places for the focus, so a search now would find nothing */
static void finder_rest(struct finder *f, volatile struct live_state *state)
{
	int again = f->locked && finder_busy(f);

	if (f->search.state == SEARCH_RESTS && !f->checks)
		return;
	finder_ends(f, state);
	f->asked = again;
}

static void finder_zoomed(struct finder *f, struct lens *l, volatile struct live_state *state, unsigned int closest)
{
	if (f->mode == FOCUS_BY_HAND)
		finder_send(f, l, glass_place(l, f->distance, closest));
	else if (f->locked)
		f->asked = 1;
	else
		state->focus = FOCUS_RESTS;	/* FOCUS_FOLLOW searches again */
}

static int finder_differs(unsigned int now, unsigned int then) { return now * 3 < then * 2 || now * 2 > then * 3; }

/* at: when the picture was ready. sharp: of each window. many: windows, or ONE */
static void finder_picture(struct finder *f, struct lens *l, volatile struct live_state *state, const struct live_wish *w, unsigned int at, const volatile unsigned int *sharp, unsigned int many)
{
	unsigned int windows = many == ONE ? 1 : many, now, all, before = search_sum(f->last, f->windows);
	int place, rests;

	if (just_before(at, f->changed))	/* it was still about another place */
		return;
	f->picture_at = at;
	f->windows = (1u << windows) - 1;
	for (unsigned int i = 0; i < windows; i++)
		f->last[i] = sharp[i];
	rests = finder_rests(f, at);
	place = rests || !f->careful ? finder_where(f, l, at) : 0;
	f->fresh = rests;
	if (many != f->many) {	/* a face has come or is gone, or the photographer chose another area */
		f->many = many;
		if ((f->search.state != SEARCH_RESTS && f->search.count) || f->checks == 2) {
			finder_search(f, l, state, 0);
			return;
		}
		f->search.windows = f->windows;
		f->sharp = f->checks = f->rested = 0;
		if (many == ONE && !f->locked && w->focus != FOCUS_BY_HAND)
			state->focus = FOCUS_RESTS;	/* and if it is gone, the focus stays until something changes */
	}
	if (f->search.state != SEARCH_RESTS) {
		if (!f->search.count)
			f->search.windows = f->windows;	/* the place may have changed right before the search */
		finder_margin(f, at);
		if (place)
			finder_shows(f, w, place);
		if (place)
			finder_step(f, l, state, search_picture(&f->search, place, f->last));
		return;
	}
	if (!rests)
		return;
	if (f->checks) {
		finder_shows(f, w, f->goal);
		finder_shown(f);
		finder_checks(f, l, state);
		if (f->search.state != SEARCH_RESTS)
			return;
	}
	now = search_sum(f->last, f->search.windows);
	all = search_sum(f->last, f->windows);
	f->recent[f->rested % 4] = now;
	if (f->rested++ < 4) {
		f->sharp = now > f->sharp ? now : f->sharp;
		f->all = all > f->all || f->rested == 1 ? all : f->all;
	}
	windows = divide(all > before ? all - before : before - all, divide(all, 1024) + 1);
	f->noise += ((int)((windows > 255 ? 255 : windows) * 16) - (int)f->noise) / 8;
	f->calm = all * 8 > before * 7 && all * 8 < before * 9 ? f->calm + 1 : 0;
	f->other = state->focus == FOCUS_RESTS || finder_differs(now, f->sharp) || (!f->locked && finder_differs(all, f->all)) ? f->other + 1 : 0;
	/* Follow the subject always, but before the button is pressed wait until the camera is held still. Every search moves the lens, and that costs energy */
	if (f->other > 8 && (f->locked ? w->focus_on : w->focus == FOCUS_FOLLOW || (w->focus_early && f->calm > 4)))
		finder_search(f, l, state, 0);
}

/* The photo that begins now: how it got its focus */
static void finder_says(const struct finder *f, const struct lens *l, unsigned int photo)
{
	if (l->state != LENS_RUNS || !lens_able(l, 0x1d))
		printf("photo %u focus: THERE IS NO LENS that listens, state %d\n", photo, l->state);
	else
		printf("photo %u focus: %s, since %u ms, sharpness %u, then %u, the lens at %u and sent to %d\n", photo, how_says[f->how], (now_us() - f->how_at) / 1000, search_sum(f->last, f->search.windows), f->sharp, l->focus, f->goal);
}

/* What there is to do for the focus while the lens runs. news: w is another wish than the last time. */
static void finder_turn(struct finder *f, struct lens *l, struct glass *g, volatile struct live_shared *s, const struct live_wish *w, int news)
{
	int photo = s->photo_wanted != s->photo_began;

	finder_went(f, l);
	if (news || w->focus_stop != f->stopped)
		finder_wish(f, l, &s->state, w, CLOSEST, photo);
	lens_zoom(l, g->resting || !(s->able & ABLE_ZOOM) || (f->locked && finder_busy(f)) ? 0 : w->zoom);	/* the focus that was asked for comes first */
	if (l->zooms) {
		finder_rest(f, &s->state);
	} else if (f->zoomed) {
		printf("zoom: %u.%u mm\n", l->focal / 10, l->focal % 10);
		finder_zoomed(f, l, &s->state, CLOSEST);
	}
	f->zoomed = l->zooms;
	if (!f->there && !f->waits && (!f->careful || now_us() - f->gone[0].at > LATE + PERIOD / 2) && (((int)l->focus - f->goal < 3 && f->goal - (int)l->focus < 3) || now_us() - f->sent > ARRIVES))
		f->there = now_us() | 1;
	if (g->picture != f->picture) {
		f->picture = g->picture;
		if (!g->resting && !l->zooms)
			finder_picture(f, l, &s->state, w, g->picture_at, g->sharp, g->places);
	}
	finder_answer(f, l, &s->state);
	finder_goes_on(f, l, &s->state);
	g->searching = f->search.state != SEARCH_RESTS || f->checks == 2 || (f->locked && !f->there);	/* the search ends with an order to go to the best place */
	__sync_synchronize();
	if (!f->asked)	/* only now: focus_awaited() must not find the order answered and no search yet */
		s->state.focus_number = f->started;
}

/* The process. It never ends. */
static void glass_work(struct glass *g, volatile struct live_shared *s)
{
	static struct lens l;
	static struct finder f;
	static struct live_wish wish;
	unsigned int seen = 0, moved = 0, since = now_us(), now, photo = s->photo_began;
	int priority = 9, state = -1, asked = 0;

	use_cores(4);
	syscall(__NR_sched_setscheduler, 0, 1 /* SCHED_FIFO */, &priority);
	f.distance = ~0u;
	lens_begin(&l);
	for (;;) {
		unsigned int free = lens_free(&l, l.sync), most = !l.sync ? 5000 : g->searching ? 400 : 1000, sync_at;	/* a search wants to know each picture before the next order goes out */

		usleep(free < most ? free : most);
		sync_at = rd(SYNC_AT);

		lens_step(&l, (ticks() - sync_at) / 2 < 100000 ? sync_at | 1 : 0);
		now = now_us();
		if (l.state != state) {
			if (l.state == LENS_RUNS || state == LENS_RUNS || l.state == LENS_GONE || l.state == LENS_NONE || l.state == LENS_CUT)
				printf("lens: state %d after %u ms, id %04x, try %u, %u reports of a fault, clock after %u reads\n", l.state, (now - since) / 1000, l.id, l.tries, l.faults, l.clock_reads);
			state = l.state;
			since = now;
		}
		if (s->photo_began != photo)
			finder_says(&f, &l, photo = s->photo_began);
		if (g->leaving) {
			while ((g->left = lens_leaves(&l)))
				usleep(100000);
			continue;
		}
		if (l.state != LENS_RUNS) {
			s->able &= ~(ABLE_APERTURE | ABLE_FOCUS | ABLE_ZOOM);
			g->aperture = g->steady = g->searching = 0;
			f.search.state = SEARCH_RESTS;
			f.distance = ~0u;
			s->state.focus = FOCUS_RESTS;
			asked = f.zoomed = 0;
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

		finder_turn(&f, &l, g, s, &wish, wishes_read(s, &wish, &seen));
	}
}
