#pragma once
/*
 * Finds the sharpest place of the focus by the contrast of live view's pictures. No registers here: the caller moves the lens to focus_search.target, waits until a picture was taken there,
 * and gives its sharpness to search_picture(). tools/focus_test.c tries it with pretended scenes.
 *
 * Every picture costs about 0.15 s, so there should be few. The first one is of the place where the lens is, the next ones are a step apart, uphill, until there is a lower one on both sides of the best. A curve
 * through these three tells where the peak is. If the picture there is as sharp as the curve said, the lens is right already. If not, the curve gets better by it. If all places are nearly the same it looks at the
 * whole way, the peak can be far away.
 * The area can have several windows (subject.h), and they can have subjects at different distances. Then those count whose subject is nearest.
 */
#include "divide.h"

#define STEPS		8	/* for the whole way from far to near, if the peak may be narrow. tools/focus_test.c: 6 are quicker and miss some, 10 cost a picture more */
enum { WINDOWS = 15, SEEN = 20 };
enum { SEARCH_RESTS, SEARCH_RUNS, SEARCH_LAST };
enum { SEARCH_GOES_ON, SEARCH_FOUND, SEARCH_FAILED };

struct focus_search {
	int state, far, near, begin, target, step;
	unsigned int windows, count, tries;	/* tries: pictures since the peak was between two others */
	struct seen { int at; unsigned int sharp[WINDOWS]; } seen[SEEN];	/* sorted by place */
};

/* far < near, the motor's positions. windows: a bit for each one that counts. step: how far from one picture to the next at first, for wide peaks. It is at least an eighth of the way, and at most a quarter */
static void search_begin(struct focus_search *f, int at, int far, int near, unsigned int windows, int step)
{
	int least = divide(near - far, STEPS);

	*f = (struct focus_search){ .state = SEARCH_RUNS, .far = far, .near = near, .begin = at < far ? far : at > near ? near : at, .step = step < least ? least : step > 2 * least ? 2 * least : step, .windows = windows };
	f->target = f->begin;
}

/* The sharpness of some windows together */
static unsigned int search_sum(const unsigned int *sharp, unsigned int windows)
{
	unsigned int sum = 0;

	for (int i = 0; windows; i++, windows >>= 1)
		if (windows & 1)
			sum += sharp[i];
	return sum + !sum;
}

/* The sharpest one, and how sharp the least sharp one is */
static int search_best(const struct focus_search *f, unsigned int windows, unsigned int *low)
{
	int best = 0;

	*low = ~0u;
	for (int i = 0; i < f->count; i++) {
		unsigned int s = search_sum(f->seen[i].sharp, windows);

		*low = s < *low ? s : *low;
		if (s > search_sum(f->seen[best].sharp, windows))
			best = i;
	}
	return best;
}

static int search_go(struct focus_search *f, int to)
{
	/* what is left behind it is not worth a picture of its own */
	f->target = to - f->far < f->step / 3 ? f->far : f->near - to < f->step / 3 ? f->near : to;
	return SEARCH_GOES_ON;
}

static int search_failed(struct focus_search *f)
{
	f->state = SEARCH_RESTS;
	f->target = f->begin;
	return SEARCH_FAILED;
}

/* The windows with the nearest subject. One counts if its sharpness changes with the focus, and if there is not much more to see in another one. */
static unsigned int search_nearest(const struct focus_search *f)
{
	unsigned int low, most = 0, windows = 0;
	int nearest = 0;

	for (int pass = 0; pass < 3; pass++)
		for (int i = 0; i < WINDOWS; i++) {
			int best = f->windows >> i & 1 ? search_best(f, 1u << i, &low) : 0;
			unsigned int sharp = f->seen[best].sharp[i];

			if (!(f->windows >> i & 1) || sharp - low < low / 2 || sharp < most / 4)
				continue;
			if (pass == 0)
				most = sharp > most ? sharp : most;
			else if (pass == 1)
				nearest = best > nearest ? best : nearest;
			else if (sharp - f->seen[nearest].sharp[i] <= (sharp - low) / 4)
				windows |= 1u << i;
		}
	return windows ? windows : f->windows;
}

/* Whether something nearer begins to get sharp in one of the windows, although all of them together are less sharp there */
static int search_sees_nearer(const struct focus_search *f)
{
	const unsigned int *end = f->seen[f->count - 1].sharp, *before = f->seen[f->count - 2].sharp;

	for (int i = 0; i < WINDOWS; i++)
		if (f->windows >> i & 1 && end[i] > before[i] && end[i] - before[i] > before[i] / 16)
			return 1;
	return 0;
}

/* Where the peak of a curve through a place and its two neighbours is, from the middle one. Not of the sharpness but of 1 / sharpness, a parabola fits that better. *gain: how much sharper it is there, in 256ths */
static int search_peak(int far, int near, unsigned int a, unsigned int b, unsigned int c, unsigned int *gain)
{
	unsigned int left, right, sum, x;
	int to;

	while (b >> 23)
		a >>= 1, b >>= 1, c >>= 1;
	left = divide(b * 256, a + !a), right = divide(b * 256, c + !c);
	left = left > 4095 ? 4095 - 256 : left - 256;
	right = right > 4095 ? 4095 - 256 : right - 256;
	sum = left * near + right * far;
	*gain = 0;
	if (!sum)
		return 0;
	to = left * near * near - right * far * far;
	x = divide(to < 0 ? -to : to, 2 * sum);
	*gain = divide(divide(sum * x, far + near) * x, far * near);
	if (left > 2 * 256 && right > 2 * 256 && far + near > 100) {	/* the peak is narrower than the way between them, so the curve says little more than the side */
		x = divide(far < near ? far : near, 3);
		*gain = 256;
	}
	return to < 0 ? -(int)x : (int)x;
}

/* What each window's sharpness was in a picture that was taken at the target: any numbers that grow with it */
static int search_picture(struct focus_search *f, const unsigned int *sharp)
{
	unsigned int low, now, gain, base = 0;
	int best, at = f->target, i, to;

	if (f->state == SEARCH_LAST) {
		best = search_best(f, f->windows, &low);
		low = search_sum(f->seen[best].sharp, f->windows);
		if (search_sum(sharp, f->windows) < low - low / 8)
			return search_failed(f);
		f->state = SEARCH_RESTS;
		return SEARCH_FOUND;
	}
	for (i = f->count++; i && f->seen[i - 1].at > at; i--)
		f->seen[i] = f->seen[i - 1];
	f->seen[i].at = at;
	for (int w = 0; w < WINDOWS; w++)
		f->seen[i].sharp[w] = sharp[w];

	for (int pass = 0; ; pass++) {
		const struct seen *s = f->seen, *end = s + f->count - 1;
		int farther, nearer;

		best = search_best(f, f->windows, &low);
		base = low - low / 16;	/* what is there without any focus: noise and large shapes */
		now = search_sum(s[best].sharp, f->windows);
		farther = !best && s->at > f->far;
		nearer = s + best == end && end->at < f->near;
		if (farther && nearer)	/* the first one: where there is more room */
			nearer = !(farther = s->at - f->far > f->near - s->at);
		if (now - low < low / 4 && !farther && !nearer && f->count < SEEN) {	/* that may be noise */
			farther = s->at > f->far;
			nearer = end->at < f->near;
			if (farther && nearer)
				nearer = !(farther = at - s->at < end->at - at);
			if (!farther && !nearer && now - low < low / 12)
				return search_failed(f);
		}
		if (farther && f->count < SEEN)
			return search_go(f, s->at - f->step);
		if (nearer && f->count < SEEN)
			return search_go(f, end->at + f->step);
		if (pass || !(f->windows & (f->windows - 1)))
			break;
		if (end->at < f->near && f->count < SEEN && search_sees_nearer(f))
			return search_go(f, end->at + f->step);
		f->windows = search_nearest(f);
	}
	to = f->seen[best].at;
	gain = 0;
	if (!best || best == f->count - 1) {	/* an end of the way: is it better a little before it? */
		int beside = f->seen[best ? best - 1 : 1].at, far = beside > to ? beside - to : to - beside;

		if (far > f->step * 5 / 8)
			to = (to + beside) / 2, gain = 256;
	} else {
		to += search_peak(to - f->seen[best - 1].at, f->seen[best + 1].at - to, search_sum(f->seen[best - 1].sharp, f->windows) - base, now - base, search_sum(f->seen[best + 1].sharp, f->windows) - base, &gain);
	}
	if (gain > 8 && ++f->tries < 5 && f->count < SEEN) {
		f->target = to;
		return SEARCH_GOES_ON;
	}
	f->target = f->seen[best].at;
	if (f->target == at) {	/* the lens is there, and this picture shows it */
		f->state = SEARCH_RESTS;
		return SEARCH_FOUND;
	}
	f->state = SEARCH_LAST;
	return SEARCH_GOES_ON;
}
