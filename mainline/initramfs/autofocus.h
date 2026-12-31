#pragma once
/*
 * Finds the sharpest place of the focus by the contrast of live view's pictures. No registers here: the caller moves the lens, and gives each picture's sharpness to search_picture() with the place where the lens was
 * while its light fell. tools/focus_test.c tries it with pretended scenes.
 *
 * There is a picture every 40 ms, but what it shows is known only when the next one is already being taken. So the lens does not wait: search_ahead() says where it should go meanwhile. The first picture is of the place
 * where the lens is, the next two are a step to each side, and then it goes on uphill until there is a lower one on both sides of the best. A curve through these three tells where the peak is. If they are too far apart
 * for that, there is one more picture at the place that the curve gave. If all places are nearly the same it looks at the whole way, the peak can be far away.
 * The area can have several windows (subject.h), and they can have subjects at different distances. Then those count whose subject is nearest.
 */
#include "divide.h"

#define STEPS		8	/* for the whole way from far to near, if the peak may be narrow. tools/focus_test.c: 6 are quicker and miss some, 10 cost a picture more */
enum { WINDOWS = 15, SEEN = 20 };
enum { SEARCH_RESTS, SEARCH_RUNS };
enum { SEARCH_GOES_ON, SEARCH_FOUND, SEARCH_FAILED };

struct focus_search {
	int state, far, near, begin, step;
	int fine;			/* so far from the peak it is still sharp */
	int target;			/* where the next picture is needed, after what is known now. At the end: the peak */
	unsigned int windows, count, tries;	/* tries: pictures since the peak was between two others */
	unsigned int noise;		/* how much the sharpness changes from picture to picture when nothing changes, in 1024ths */
	unsigned int best;		/* the sharpness of the best place that was seen */
	struct seen { int at; unsigned int sharp[WINDOWS]; } seen[SEEN];	/* sorted by place */
};

/* far < near, the motor's positions. windows: a bit for each one that counts. wide: how far the sharpness of a peak reaches, it is six times what counts as sharp. The step from one picture to the next is as long, but at
 * least an eighth of the way, and at most a quarter */
static void search_begin(struct focus_search *f, int at, int far, int near, unsigned int windows, int wide, unsigned int noise)
{
	int least = divide(near - far, STEPS);

	*f = (struct focus_search){ .state = SEARCH_RUNS, .far = far, .near = near, .begin = at < far ? far : at > near ? near : at, .step = wide < least ? least : wide > 2 * least ? 2 * least : wide, .windows = windows, .noise = noise };
	f->fine = wide ? divide(wide, 6) : divide(least, 8);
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

/* The next place in this direction. What is left behind it is not worth a picture of its own */
static int search_clip(const struct focus_search *f, int to)
{
	return to - f->far < f->step / 3 ? f->far : f->near - to < f->step / 3 ? f->near : to;
}

static int search_go(struct focus_search *f, int to)
{
	f->target = search_clip(f, to);
	return SEARCH_GOES_ON;
}

static int search_ends(struct focus_search *f, int is, int at)
{
	f->state = SEARCH_RESTS;
	f->target = at;
	return is;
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

/*
 * Where the peak is, from the middle one of three places with these ways to the other two. The curve is height / (1 + (way / width)^2) on a base that is there without any focus: noise and large shapes. How high the base is
 * nobody knows, but the width of a peak is known from the depth of field, and the base is chosen so that it comes out. low: more than that it cannot be.
 * *narrow: the peak is narrower than the way between the places, so the curve says little more than the side.
 */
static int search_peak(int far, int near, unsigned int a, unsigned int b, unsigned int c, unsigned int low, int width, int *narrow)
{
	unsigned int left, right, sum, x, base = low - low / 16, step = base / 2, deep, wide;
	int to;

	while (b >> 23)
		a >>= 1, b >>= 1, c >>= 1, base >>= 1, step >>= 1;
	for (base -= step; ; step /= 2, base = wide < width * width ? base - step : base + step) {
		left = divide((b - base) * 256, a - base + (a == base)), right = divide((b - base) * 256, c - base + (c == base));
		left = left > 4095 ? 4095 - 256 : left - 256;
		right = right > 4095 ? 4095 - 256 : right - 256;
		sum = left * near + right * far;
		*narrow = left > 2 * 256 && right > 2 * 256;
		if (!sum)
			return 0;
		to = left * near * near - right * far * far;
		x = divide(to < 0 ? -to : to, 2 * sum);
		deep = divide(divide(sum * x, far + near) * x, far * near);	/* how much less 1 / sharpness is at the peak, in 256ths of the middle one */
		wide = divide((256 - (deep < 256 ? deep : 255)) * far * near, sum);
		wide = wide > 3000000 ? 3000000000u : wide * (far + near);
		if (step < 2 + low / 64)
			return to < 0 ? -(int)x : (int)x;
	}
}

/* What is known so far: is that enough, or which picture is missing? last: there will be no more */
static int search_decide(struct focus_search *f, int at, int last)
{
	unsigned int low, now, need;
	int best, to, x = 0, narrow = 0, beside, far = f->far + f->fine / 2, near = f->near - f->fine / 2;	/* as good as the ends */

	for (int pass = 0; ; pass++) {
		const struct seen *s = f->seen, *end = s + f->count - 1;
		int farther, nearer;

		best = search_best(f, f->windows, &low);
		now = f->best = search_sum(s[best].sharp, f->windows);
		need = divide(low, 1024) * 7 * f->noise;	/* less than that may be noise */
		need = need > low / 4 ? low / 4 : need < low / 24 ? low / 24 : need;
		farther = !best && s->at > far;
		nearer = s + best == end && end->at < near;
		if (farther && nearer)	/* the first one: where there is more room */
			nearer = !(farther = s->at - f->far > f->near - s->at);
		if (now - low < need && !farther && !nearer) {
			farther = s->at > far;
			nearer = end->at < near;
			if (farther && nearer)
				nearer = !(farther = at - s->at < end->at - at);
			if (last || (!farther && !nearer && (now - low < low / 12 || now - low < need)))
				return search_ends(f, SEARCH_FAILED, f->begin);
		}
		if (farther && !last)
			return search_go(f, s->at - f->step);
		if (nearer && !last)
			return search_go(f, end->at + f->step);
		if (pass || !(f->windows & (f->windows - 1)))
			break;
		if (end->at < near && !last && search_sees_nearer(f))
			return search_go(f, end->at + f->step);
		f->windows = search_nearest(f);
	}
	to = f->seen[best].at;
	if (f->count < 2)
		return search_ends(f, SEARCH_FAILED, f->begin);
	if (!best || best == f->count - 1) {	/* an end of the way: is it better a little before it? */
		beside = f->seen[best ? best - 1 : 1].at - to;
		x = beside / 2;
		narrow = (x < 0 ? -x : x) > f->step * 5 / 16;
		if (!narrow)
			x = 0;
	} else {
		x = search_peak(to - f->seen[best - 1].at, f->seen[best + 1].at - to, search_sum(f->seen[best - 1].sharp, f->windows), now, search_sum(f->seen[best + 1].sharp, f->windows), low, 6 * f->fine, &narrow);
	}
	if (narrow && (x < 0 ? -x : x) > f->fine && !last && ++f->tries < 4)
		return search_go(f, to + x);
	return search_ends(f, SEARCH_FOUND, to + x);
}

/* A picture that was taken while the lens was at this place, and what each window's sharpness is: any numbers that grow with it. SEARCH_FOUND: "target" is the peak. SEARCH_FAILED: it is where the search began */
static int search_picture(struct focus_search *f, int at, const unsigned int *sharp)
{
	int i = 0;

	while (i < f->count && f->seen[i].at < at - 2)
		i++;
	if (i < f->count && f->seen[i].at <= at + 2) {	/* seen before: two pictures know it better than one */
		for (int w = 0; w < WINDOWS; w++)
			f->seen[i].sharp[w] = f->seen[i].sharp[w] / 2 + sharp[w] / 2;
	} else {
		for (int k = f->count++; k > i; k--)
			f->seen[k] = f->seen[k - 1];
		f->seen[i].at = at;
		for (int w = 0; w < WINDOWS; w++)
			f->seen[i].sharp[w] = sharp[w];
	}
	return search_decide(f, at, f->count == SEEN);
}

/* Where the lens should go now, while it is at a place that no known picture shows yet. That picture probably says that the search has to go on there, so it goes on. */
static int search_ahead(const struct focus_search *f, int at)
{
	const struct seen *first = f->seen, *end = first + f->count - 1;
	int off = f->target - at, other;

	for (int i = 0; i < f->count; i++)
		if (first[i].at - at < 3 && at - first[i].at < 3)
			return f->target;
	if (!f->count || off > f->step / 3 || -off > f->step / 3)
		return f->target;
	if (f->count == 1) {	/* the other side of the first place: if the peak is near, these three pictures are enough */
		other = 2 * first->at - at;
		other = search_clip(f, other < f->far ? f->far : other > f->near ? f->near : other);
		if (other - first->at > f->step / 3 || first->at - other > f->step / 3)
			return other;
	}
	return at > end->at && at < f->near ? search_clip(f, at + f->step) : at < first->at && at > f->far ? search_clip(f, at - f->step) : at;
}
