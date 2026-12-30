#pragma once
/* What has to be sharp: the parts of live view that are looked at. The camera app draws the ones that the focus was found with (FocusArea.java), so it has the same numbers. */
#include "autofocus.h"
#include "../android/camera/shared.h"

struct window { unsigned int x, y, wide, high; };	/* the middle and the size, in thousandths of the picture's width and height */

/* Whether the camera chooses what is sharp in there */
static int place_parts(const volatile struct live_wish *w)
{
	return !w->focus_size || w->focus_size >= 250;
}

/* Where to look, as up to WINDOWS places line by line. A large place is nine smaller ones, and if the camera shall decide it is 5 x 3 places, nearly all of the picture. one: a face, or what is followed, and nothing else counts then if it has a size. Returns how many there are. */
static unsigned int places_wished(const volatile struct live_wish *w, const struct live_face *one, struct window *to)
{
	unsigned int wide = w->focus_size, high = w->focus_high ? w->focus_high : wide, x = w->focus_x, y = w->focus_y, across = 3, down = 3, n = 0;

	if (one->size)
		wide = one->size, high = divide(wide * 16, 9), x = one->x, y = one->y, across = down = 1;
	else if (!place_parts(w))
		across = down = 1;
	else if (!wide || wide >= 1000)
		wide = 850, high = 780, x = y = 500, across = 5;
	for (unsigned int j = 0; j < down; j++)
		for (unsigned int i = 0; i < across; i++)	/* beyond the edge it is a very large number, place_points() takes the last place there */
			to[n++] = (struct window){ x + divide(wide * (2 * i + 1), 2 * across) - wide / 2, y + divide(high * (2 * j + 1), 2 * down) - high / 2, divide(wide, across), divide(high, down) };
	return n;
}

/* Which points that is, of so many, at least "least" of them: the first one. *count: how many */
static unsigned int place_points(unsigned int middle, unsigned int size, unsigned int all, unsigned int least, unsigned int *count)
{
	unsigned int n = divide(size * all, 1000), at = (int)middle < 0 ? 0 : divide(middle * all, 1000);

	n = n < least ? least : n > all ? all : n;
	*count = n;
	return at < n / 2 ? 0 : at > all - n + n / 2 ? all - n : at - n / 2;
}

/* How much neighbouring points differ in each of these places: 640x360 UYVY. In relation to the brightness of all of them, so that this does not count. */
static void sharpness(const unsigned int *picture, const struct window *at, unsigned int count, volatile unsigned int *sharp)
{
	unsigned int light = 0, points = 0, sum[WINDOWS], many[WINDOWS], step = count > 9 ? 2 : 1;	/* many lines: every second one is enough, and quicker */

	for (unsigned int i = 0; i < count; i++) {
		unsigned int wide, high, x0 = place_points(at[i].x, at[i].wide, 320, 16, &wide), y0 = place_points(at[i].y, at[i].high, 360, 24, &high);

		sum[i] = many[i] = 0;
		for (unsigned int y = y0; y < y0 + high; y += step) {
			const unsigned int *p = picture + y * 320 + x0;
			int before = p[0] >> 8 & 255;

			for (unsigned int x = 1; x < wide; x++) {	/* every second point: the one between them is not much different in a picture that was made smaller */
				int now = p[x] >> 8 & 255, d = now - before;

				sum[i] += d * d;
				light += now;
				before = now;
			}
			many[i] += wide - 1;
		}
		points += many[i];
	}
	light = divide(light, points) + 1;
	light = light * light >> 6 ? light * light >> 6 : 1;
	for (unsigned int i = 0; i < count; i++)
		sharp[i] = divide(divide(sum[i], divide(many[i], 256) + 1) << 6, light);	/* 256 times the mean square */
}
