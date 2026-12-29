#pragma once
/* What the faces in live view are good for: the focus looks at one of them, and the exposure is right for it. */
#include "faces.h"
#include "subject.h"
#include "../android/camera/decide.h"

/* Which one: the same as before if it is still there, otherwise the largest. In a small area, only the ones in there. Returns 1 + its number, or 0. */
static unsigned int people_choose(const struct live_wish *w, const struct live_face *f, unsigned int n, const struct live_face *before)
{
	unsigned int best = 0;

	for (unsigned int i = 0; i < n; i++) {
		int dx = f[i].x - w->focus_x, dy = f[i].y - w->focus_y, across = f[i].x - before->x, down = f[i].y - before->y, size = before->size;

		if (w->focus_size && w->focus_size < 1000 && place_parts(w) && (abs(dx) * 2 > (int)w->focus_size || abs(dy) * 2 > (int)(w->focus_high ? w->focus_high : w->focus_size)))
			continue;
		if (size && abs(across) < size && abs(down) < 2 * size && f[i].size * 3 > size * 2 && f[i].size * 2 < size * 3)
			return i + 1;
		if (!best)	/* they are sorted by size */
			best = i + 1;
	}
	return best;
}

/* The camera has looked for faces. A face that is gone is often back in the next picture, so the last ones stay for a while. */
static void people_seen(volatile struct live_state *s, const struct live_wish *w, const struct live_face *f, unsigned int n, unsigned int *missed)
{
	struct live_face before = { 0 };
	unsigned int which;

	if (!n && !s->faces)
		return;
	if (s->face_main)
		before = *(const struct live_face *)&s->face[s->face_main - 1];
	which = people_choose(w, f, n, &before);
	if (!which && s->face_main && ++*missed < 4)
		return;
	*missed = 0;
	s->face_main = 0;
	__sync_synchronize();
	for (unsigned int i = 0; i < n; i++)
		*(struct live_face *)&s->face[i] = f[i];
	s->faces = n;
	__sync_synchronize();
	s->face_main = which;
	s->faces_looked++;
}

static void people_forget(volatile struct live_state *s)
{
	if (!s->faces && !s->face_main)
		return;
	s->faces = s->face_main = 0;
	s->faces_looked++;
}

/* The face gets three quarters of all weights, however small it is. weight: as weights_make() left it, all of them 1 */
static void people_weigh(unsigned char *weight, const struct live_face *f)
{
	unsigned int wide, high, x0 = place_points(f->x, f->size, WEIGHT_W, 2, &wide), y0 = place_points(f->y, divide(f->size * 16, 9), WEIGHT_H, 2, &high), each = divide(3 * WEIGHT_W * WEIGHT_H, wide * high);

	for (unsigned int y = y0; y < y0 + high; y++)
		for (unsigned int x = x0; x < x0 + wide; x++)
			weight[y * WEIGHT_W + x] = each > 255 ? 255 : each + !each;
}
