#pragma once
/*
 * Finds the sharpest place of the focus by the contrast of live view's pictures. No registers here: the caller moves the lens to focus_search.target, waits until a picture was taken there,
 * and gives its sharpness to search_picture(). tools/focus_test.c tries it with pretended scenes.
 *
 * The way from far to near has PLACES places. From the one next to where the lens is it climbs until both neighbours of the best place are worse. If all are nearly the same it looks at every place, the
 * peak can be far away. Then it looks half a place to both sides of the best, and the peak of a parabola through three of these is the result. A last picture there has to be about as sharp as the best one.
 */
#include "divide.h"

#define PLACES		9
#define HALVES		(2 * PLACES - 1)	/* the places and those between them */
enum { SEARCH_RESTS, SEARCH_CLIMBS, SEARCH_ALL, SEARCH_FINE, SEARCH_LAST };
enum { SEARCH_GOES_ON, SEARCH_FOUND, SEARCH_FAILED };

struct focus_search {
	int state, far, near, begin, target;
	int half;			/* target's number, from 0 to HALVES - 1 */
	unsigned int sharp[HALVES];	/* 0: not seen yet */
};

static int search_place(const struct focus_search *f, int half) { return f->far + divide((f->near - f->far) * half + (HALVES - 1) / 2, HALVES - 1); }

static int search_go(struct focus_search *f, int state, int half)
{
	f->state = state;
	f->half = half;
	f->target = search_place(f, half);
	return SEARCH_GOES_ON;
}

/* far < near, the motor's positions */
static void search_begin(struct focus_search *f, int at, int far, int near)
{
	at = at < far ? far : at > near ? near : at;
	*f = (struct focus_search){ .far = far, .near = near, .begin = at };
	search_go(f, SEARCH_CLIMBS, divide((at - far) * (PLACES - 1) + (near - far) / 2, near - far) * 2);
}

static int search_best(const struct focus_search *f)
{
	int best = 0;

	for (int i = 1; i < HALVES; i++)
		if (f->sharp[i] > f->sharp[best])
			best = i;
	return best;
}

static int search_failed(struct focus_search *f)
{
	f->state = SEARCH_RESTS;
	f->target = f->begin;
	return SEARCH_FAILED;
}

/* The sharpness of a picture that was taken at the target, any number that grows with it */
static int search_picture(struct focus_search *f, unsigned int sharp)
{
	unsigned int low = ~0u, a, b, c;
	int best, offset;

	sharp += !sharp;
	if (f->state == SEARCH_LAST) {
		best = search_best(f);
		f->state = SEARCH_RESTS;
		if (sharp >= f->sharp[best] - f->sharp[best] / 8)
			return SEARCH_FOUND;
		return search_failed(f);
	}
	f->sharp[f->half] = sharp;
	best = search_best(f);
	if (f->state == SEARCH_CLIMBS) {
		int on = f->half < best ? 1 : -1;	/* first look beyond the best on the side away from where the last one was */

		if (best == f->half)
			on = best >= 2 && f->sharp[best - 2] ? 1 : best + 2 < HALVES && f->sharp[best + 2] ? -1 : best * 2 < HALVES ? 1 : -1;
		for (int i = 0; i < 2; i++, on = -on)
			if (best + 2 * on >= 0 && best + 2 * on < HALVES && !f->sharp[best + 2 * on])
				return search_go(f, SEARCH_CLIMBS, best + 2 * on);
	}
	for (int i = 0; i < HALVES; i += 2)
		if (f->sharp[i] && f->sharp[i] < low)
			low = f->sharp[i];
	if (f->state != SEARCH_FINE && f->sharp[best] - low < low / 4) {	/* that may be noise */
		int next = -1;

		for (int i = 0; i < HALVES; i += 2)
			if (!f->sharp[i] && (next < 0 || abs(i - f->half) < abs(next - f->half)))
				next = i;
		if (next >= 0)
			return search_go(f, SEARCH_ALL, next);
		if (f->sharp[best] - low < low / 12)
			return search_failed(f);
	}
	for (int on = -1; on <= 1; on += 2)
		if (best + on >= 0 && best + on < HALVES && !f->sharp[best + on])
			return search_go(f, SEARCH_FINE, best + on);
	f->state = SEARCH_LAST;
	f->target = search_place(f, best);
	if (!best || best == HALVES - 1)
		return SEARCH_GOES_ON;
	a = f->sharp[best - 1], b = f->sharp[best], c = f->sharp[best + 1];
	while (b >> 20)
		a >>= 1, b >>= 1, c >>= 1;
	low = 2 * b - a - c;
	if (low) {	/* the peak of the parabola, at most half the distance between two of them away */
		offset = divide((a > c ? a - c : c - a) * 256 / 2, low);
		offset = divide((unsigned int)(f->near - f->far) * offset, 256 * (HALVES - 1));
		f->target += c > a ? offset : -offset;
	}
	return SEARCH_GOES_ON;
}
