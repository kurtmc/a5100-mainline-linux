#pragma once
/*
 * Center Lock-on AF: follows what was at one place of live view from picture to picture, so that the focus stays on it.
 *
 * It works on a grey picture of 160x90 points, each the mean of 4x4 points of live view, and looks for the piece of 16x16 points that differs least from what it remembers. It remembers two pieces: the first one, and
 * what it has become meanwhile. The second one finds the subject after it has turned or come nearer, the first one keeps the frame from sliding off it bit by bit.
 * Usually it only looks near the last place. If the subject is not there, in all of the picture, and after a second it gives up. tools/follow_test.c tries it with drawn pictures.
 */
#include "divide.h"
#include "../android/camera/shared.h"

enum { SMALL_W = 160, SMALL_H = 90, PATCH = 16, REACH = 14 /* how far it moves from one picture to the next */, GIVES_UP = 25 /* pictures */ };

struct follower {
	unsigned int number;		/* live_wish.lock of the subject. 0: there is none */
	int x, y, dx, dy;		/* the piece's corner in the grey picture, and how it moves */
	unsigned int lost, differs;	/* for how many pictures, and how much the points of the first piece differ from their mean, together */
	unsigned char small[SMALL_H][SMALL_W], first[PATCH][PATCH], recent[PATCH][PATCH];
};

static void follow_small(struct follower *f, const unsigned int *picture, int x0, int y0, int x1, int y1)
{
	for (int y = y0; y < y1; y++) {
		const unsigned int *a = picture + (y * 4 + 1) * 320 + x0 * 2, *b = a + 2 * 320;

		for (int x = x0; x < x1; x++, a += 2, b += 2) {
			unsigned int sum = (a[0] >> 8 & 0xff00ff) + (a[1] >> 8 & 0xff00ff) + (b[0] >> 8 & 0xff00ff) + (b[1] >> 8 & 0xff00ff);

			f->small[y][x] = ((sum & 0xffff) + (sum >> 16)) >> 3;
		}
	}
}

/* The sum of the differences between this piece of the grey picture and that one. Not more exact than needed if it is above "enough" */
static unsigned int follow_compare(const struct follower *f, int x, int y, const unsigned char piece[PATCH][PATCH], unsigned int enough)
{
	unsigned int sum = 0;

	for (int j = 0; j < PATCH && sum < enough; j++)
		for (int i = 0; i < PATCH; i += 4) {
#ifdef __arm__
			unsigned int a, b;

			__builtin_memcpy(&a, &f->small[y + j][x + i], 4);
			__builtin_memcpy(&b, &piece[j][i], 4);
			__asm__("usada8 %0, %1, %2, %0" : "+r"(sum) : "r"(a), "r"(b));
#else
			for (int k = i; k < i + 4; k++)
				sum += abs(f->small[y + j][x + k] - piece[j][k]);
#endif
		}
	return sum;
}

/* The best place for this piece from x0, y0 to x1, y1. A place far from cx, cy has to be better than a near one. */
static unsigned int follow_look(const struct follower *f, const unsigned char piece[PATCH][PATCH], int x0, int y0, int x1, int y1, int step, int cx, int cy, int *x, int *y)
{
	unsigned int best = ~0u;

	x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
	x1 = x1 > SMALL_W - PATCH ? SMALL_W - PATCH : x1, y1 = y1 > SMALL_H - PATCH ? SMALL_H - PATCH : y1;
	for (int j = y0; j <= y1; j += step)
		for (int i = x0; i <= x1; i += step) {
			unsigned int far = (abs(i - cx) + abs(j - cy)) * 8, is = far < best ? follow_compare(f, i, j, piece, best - far) + far : ~0u;

			if (is < best) {
				best = is;
				*x = i;
				*y = j;
			}
		}
	return best;
}

static void follow_begin(struct follower *f, const unsigned int *picture, unsigned int number, unsigned int x, unsigned int y)
{
	unsigned int mean = 0;

	f->number = number;
	f->x = divide(x * SMALL_W, 1000) < PATCH / 2 ? 0 : divide(x * SMALL_W, 1000) - PATCH / 2;
	f->y = divide(y * SMALL_H, 1000) < PATCH / 2 ? 0 : divide(y * SMALL_H, 1000) - PATCH / 2;
	f->x = f->x > SMALL_W - PATCH ? SMALL_W - PATCH : f->x;
	f->y = f->y > SMALL_H - PATCH ? SMALL_H - PATCH : f->y;
	f->dx = f->dy = f->lost = f->differs = 0;
	follow_small(f, picture, f->x, f->y, f->x + PATCH, f->y + PATCH);
	for (int j = 0; j < PATCH; j++)
		for (int i = 0; i < PATCH; i++)
			mean += f->first[j][i] = f->recent[j][i] = f->small[f->y + j][f->x + i];
	mean /= PATCH * PATCH;
	for (int j = 0; j < PATCH; j++)
		for (int i = 0; i < PATCH; i++)
			f->differs += abs(f->first[j][i] - (int)mean);
}

/* A new picture. sharp: the lens rests. Returns 0 if the subject is lost for good. */
static int follow_picture(struct follower *f, const unsigned int *picture, int sharp)
{
	unsigned int limit = f->differs * 3 / 8 > PATCH * PATCH * 4 ? f->differs * 3 / 8 : PATCH * PATCH * 4, is;	/* tools/follow_test.c: the right place differs by up to 0.3 of that, wrong ones hardly ever by less than 0.4 */
	int cx = f->x + f->dx, cy = f->y + f->dy, x = f->x, y = f->y, x0 = 0, y0 = 0, x1 = SMALL_W, y1 = SMALL_H, i, j;

	if (!f->lost) {
		x0 = cx - REACH < 0 ? 0 : cx - REACH, y0 = cy - REACH < 0 ? 0 : cy - REACH;
		x1 = cx + REACH + PATCH > SMALL_W ? SMALL_W : cx + REACH + PATCH, y1 = cy + REACH + PATCH > SMALL_H ? SMALL_H : cy + REACH + PATCH;
	}
	follow_small(f, picture, x0, y0, x1, y1);
	is = follow_look(f, f->recent, x0, y0, x1 - PATCH, y1 - PATCH, 2, f->lost ? f->x : cx, f->lost ? f->y : cy, &x, &y);
	is = follow_look(f, f->recent, x < x0 + 1 ? x0 : x - 1, y < y0 + 1 ? y0 : y - 1, x + 1 > x1 - PATCH ? x1 - PATCH : x + 1, y + 1 > y1 - PATCH ? y1 - PATCH : y + 1, 1, x, y, &x, &y);
	if (is > limit) {
		f->dx = f->dy = 0;
		if (sharp || f->lost > 4 * GIVES_UP)	/* everything looks different while the lens moves */
			f->lost++;
		if (f->lost > GIVES_UP)
			f->number = 0;
		return !!f->number;
	}
	i = x, j = y;
	if (x > x0 && y > y0 && x + 1 < x1 - PATCH && y + 1 < y1 - PATCH && follow_look(f, f->first, x - 1, y - 1, x + 1, y + 1, 1, x, y, &i, &j) < limit)
		x = i, y = j;
	f->dx = f->lost ? 0 : x - f->x;
	f->dy = f->lost ? 0 : y - f->y;
	f->lost = 0;
	f->x = x;
	f->y = y;
	if (sharp)
		for (j = 0; j < PATCH; j++)
			for (i = 0; i < PATCH; i++)
				f->recent[j][i] = (f->recent[j][i] * 3 + f->small[y + j][x + i] + 2) >> 2;
	return 1;
}

/* Where it is, for the focus and the frame on the screen */
static struct live_face follow_place(const struct follower *f)
{
	return (struct live_face){ divide((f->x + PATCH / 2) * 1000, SMALL_W), divide((f->y + PATCH / 2) * 1000, SMALL_H), PATCH * 1000 / SMALL_W };
}
