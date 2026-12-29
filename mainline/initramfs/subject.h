#pragma once
/* What has to be sharp: a part of live view. */
#include "divide.h"
#include "../android/camera/shared.h"

struct place { unsigned int x, y, wide, high; };	/* the middle and the size, in thousandths of the picture's width and height */

/* The photographer's choice */
static struct place place_wished(const volatile struct live_wish *w)
{
	unsigned int size = w->focus_size;

	return !size || size >= 1000 ? (struct place){ 500, 500, 400, 400 } : (struct place){ w->focus_x, w->focus_y, size, w->focus_high ? w->focus_high : size };
}

/* Which points that is, of so many, at least "least" of them: the first one. *count: how many */
static unsigned int place_points(unsigned int middle, unsigned int size, unsigned int all, unsigned int least, unsigned int *count)
{
	unsigned int n = divide(size * all, 1000), at = divide(middle * all, 1000);

	n = n < least ? least : n > all ? all : n;
	*count = n;
	return at < n / 2 ? 0 : at > all - n + n / 2 ? all - n : at - n / 2;
}
