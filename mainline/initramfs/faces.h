#pragma once
/*
 * Finds faces that look at the camera in a picture of live view, with whole numbers only.
 *
 * A grey copy of the picture, FACES_W points wide, is looked at through a window of FACE_SIZE x FACE_SIZE points, at every second point of every second line, then the same in smaller and smaller copies: so small faces
 * are found first and large ones last. face_table.h has a list of looks at the window, each compares the brightness of nine fields. Nearly all windows are given up after the first few looks. A face is where
 * several windows in a row were not. The sums of all points above and to the left of each point make the brightness of any field cost four memory accesses.
 *
 * tools/faces_test.c tries it with drawn faces, and tells the number of windows and looks: what it costs.
 */
#include "divide.h"
#include "face_table.h"
#include "../android/camera/shared.h"

#define FACES_W		320	/* The smallest face is FACE_SIZE / FACES_W of the picture's width: a thirteenth */
#define FACES_H		(FACES_W * 9 / 16)
#define FACES_LINE	328	/* from one line of the sums to the next. Not a power of two: the lines of a window would push each other out of the cache */
enum { FACES_HITS = 100, FACES_LEAST = 2 /* windows for a face */, FACES_FIELD = 16, FACES_AGAIN = 4, FACES_NEAR = 4, FACES_FAR = 4, FACES_LOOKS = sizeof(face_looks) / sizeof(*face_looks), FACES_STEPS = sizeof(face_steps) / sizeof(*face_steps) };

struct face_finder {
	unsigned char grey[FACES_H + 1][FACES_W + 4];
	unsigned int sums[(FACES_H + 1) * FACES_LINE];
	struct { int at, wide, down; } look[FACES_LOOKS];	/* where in the sums, from the window's corner */
	struct { int x, y, size, windows; } hit[FACES_HITS];	/* sums of all windows that belong together. x and y: of the corner */
	unsigned int hits, windows, looks;			/* the last two only for the test */
	unsigned int field[(FACES_H - 1) / FACES_FIELD][(FACES_W - 1) / FACES_FIELD], again;	/* the picture of the last search in large fields, and how many looks ago that was, + 1 */
};

static void faces_prepare(struct face_finder *f)
{
	for (int i = 0; i < FACES_LOOKS; i++) {
		f->look[i].at = face_looks[i].y * FACES_LINE + face_looks[i].x;
		f->look[i].wide = face_looks[i].w;
		f->look[i].down = face_looks[i].h * FACES_LINE;
	}
}

/* The sums for a copy of the grey picture that is "step" / 256 times smaller, 1 to 2 times */
static void faces_sum(struct face_finder *f, int wide, int high, unsigned int step)
{
	unsigned int *above = f->sums, *to = above + FACES_LINE;

	memset(above, 0, (wide + 1) * 4);
	for (unsigned int y = 0, down = 0; y < high; y++, down += step, above = to, to += FACES_LINE) {
		const unsigned char *a = f->grey[down >> 8], *b = f->grey[(down >> 8) + 1];
		unsigned int line = 0, low = down & 255;

		to[0] = 0;
		if (step == 256)
			for (int x = 0; x < wide; x++) {
				line += a[x];
				to[x + 1] = above[x + 1] + line;
			}
		else
			for (unsigned int x = 0, at = 0; x < wide; x++, at += step) {
				unsigned int i = at >> 8, right = at & 255, up = a[i] * (256 - right) + a[i + 1] * right, under = b[i] * (256 - right) + b[i + 1] * right;

				line += (up * (256 - low) + under * low) >> 16;
				to[x + 1] = above[x + 1] + line;
			}
	}
}

/* The grey copy of a picture with 640x360 points, U Y V Y. Each point is the mean of two neighbours. And its sums */
static void faces_read(struct face_finder *f, const unsigned int *picture)
{
	for (unsigned int y = 0; y < FACES_H; y++) {
		const unsigned int *from = picture + (divide(y * 360 * 2 + 360, FACES_H * 2)) * 320;
		unsigned char *to = f->grey[y];

		for (unsigned int x = 0, at = 65536 * 320 / FACES_W / 2; x < FACES_W; x++, at += 65536 * 320 / FACES_W) {
			unsigned int uyvy = from[at >> 16];

			to[x] = ((uyvy >> 8 & 255) + (uyvy >> 24)) >> 1;
		}
	}
	faces_sum(f, FACES_W - 1, FACES_H - 1, 256);
}

/* A search costs 16 times what faces_read() does (counted with qemu), and most of the time a camera looks at something that stands still. So if no field of the picture is more than 2 of 255 brighter or darker than in the last search,
 * its faces are still right. But not for longer than FACES_AGAIN looks. */
static int faces_same(struct face_finder *f)
{
	enum { N = FACES_FIELD, DOWN = N * FACES_LINE };
	int same = f->again && f->again < FACES_AGAIN;

	for (int keep = 0; keep < 2 - same; keep++)
		for (int y = 0; y < (FACES_H - 1) / N; y++)
			for (int x = 0; x < (FACES_W - 1) / N; x++) {
				const unsigned int *p = f->sums + y * DOWN + x * N, is = p[DOWN + N] - p[DOWN] - p[N] + p[0];

				if (keep)
					f->field[y][x] = is;
				else if (is - f->field[y][x] + 2 * N * N > 4 * N * N)
					same = 0;
			}
	f->again = same ? f->again + 1 : 1;
	return same;
}

/* How many steps the window that begins here gets. A face gets all of them. */
static int faces_window(struct face_finder *f, const unsigned int *corner)
{
	int i = 0;

	f->windows++;
	for (int step = 0; step < FACES_STEPS; step++) {
		int votes = 0;

		for (int end = i + face_steps[step].looks; i < end; i++) {
			int wide = f->look[i].wide, down = f->look[i].down;
			const unsigned int *p = corner + f->look[i].at;
			unsigned int a0, a1, a2, b0, b1, b2, c0, c1, c2, d0, d1, d2, middle, is;

			#define ROW(n) { unsigned int l = p[0], m = p[wide], o = p[wide * 2], q = p[wide * 3]; n##0 = m - l; n##1 = o - m; n##2 = q - o; p += down; }
			ROW(a) ROW(b) ROW(c) ROW(d)
			#undef ROW
			middle = c1 - b1;
			is = (b0 - a0 >= middle) << 7 | (b1 - a1 >= middle) << 6 | (b2 - a2 >= middle) << 5 | (c2 - b2 >= middle) << 4 | (d2 - c2 >= middle) << 3 | (d1 - c1 >= middle) << 2 | (d0 - c0 >= middle) << 1 | (c0 - b0 >= middle);
			votes += face_looks[i].like[is >> 5] >> (is & 31) & 1 ? face_looks[i].yes : face_looks[i].no;
		}
		if (votes < face_steps[step].least) {
			f->looks += i;
			return step;
		}
	}
	f->looks += i;
	return FACES_STEPS;
}

/* A window that has a face, in points of the first grey copy. It joins others that are nearly the same. */
static void faces_hit(struct face_finder *f, int x, int y, int size)
{
	unsigned int i;

	for (i = 0; i < f->hits; i++) {
		int n = f->hit[i].windows, near = size * n / 4;

		if (abs(f->hit[i].x - x * n) <= near && abs(f->hit[i].y - y * n) <= near && abs(f->hit[i].size - size * n) <= 2 * near)
			break;
	}
	if (i == FACES_HITS)
		return;
	if (i == f->hits) {
		f->hits++;
		f->hit[i].x = f->hit[i].y = f->hit[i].size = f->hit[i].windows = 0;
	}
	f->hit[i].x += x;
	f->hit[i].y += y;
	f->hit[i].size += size;
	f->hit[i].windows++;
}

/* All faces of the picture that faces_read() took, the largest first. Returns how many. */
static unsigned int faces_find(struct face_finder *f, struct live_face *to)
{
	static const unsigned short steps[] = { 256, 323, 406 };	/* a third of an octave apart */
	unsigned int n = 0, high = FACES_H, wide = FACES_W;

	f->hits = f->windows = f->looks = 0;
	for (int half = 0; high >= FACE_SIZE; half++) {
		int down = half ? 1 : 2;

		for (int s = 0; s < 3; s++) {
			int w = divide((wide - 1) * 256, steps[s]), h = divide((high - 1) * 256, steps[s]);

			if (h < FACE_SIZE)
				break;
			if (half || s)	/* faces_read() has made the first ones */
				faces_sum(f, w, h, steps[s]);
			for (int y = 0; y <= h - FACE_SIZE; y += down)
				for (int x = 0, got; x <= w - FACE_SIZE; x += got >= FACES_NEAR ? 1 : FACES_FAR) {
					got = faces_window(f, f->sums + y * FACES_LINE + x);
					if (got == FACES_STEPS)
						faces_hit(f, (x * steps[s] >> 8) << half, (y * steps[s] >> 8) << half, (FACE_SIZE * steps[s] >> 8) << half);
				}
		}
		wide /= 2;
		high /= 2;
		for (int y = 0; y < high; y++)	/* the next copies are made from one of half the size */
			for (int x = 0; x < wide; x++)
				f->grey[y][x] = (f->grey[y * 2][x * 2] + f->grey[y * 2][x * 2 + 1] + f->grey[y * 2 + 1][x * 2] + f->grey[y * 2 + 1][x * 2 + 1]) >> 2;
	}
	for (unsigned int i = 0; i < f->hits; i++)	/* one face, not another one inside of it: the one that more windows agree about */
		for (unsigned int j = 0; j < f->hits; j++) {
			int a = f->hit[i].windows, b = f->hit[j].windows, size, x, y;

			if (i == j || !a || !b || a < b)
				continue;
			size = f->hit[i].size * b > f->hit[j].size * a ? f->hit[i].size * b : f->hit[j].size * a;
			x = (f->hit[i].x * 2 + f->hit[i].size) * b - (f->hit[j].x * 2 + f->hit[j].size) * a;
			y = (f->hit[i].y * 2 + f->hit[i].size) * b - (f->hit[j].y * 2 + f->hit[j].size) * a;
			if (abs(x) < size && abs(y) < size)
				f->hit[j].windows = 0;
		}
	for (;;) {
		unsigned int best = 0, size = 0;

		for (unsigned int i = 0; i < f->hits; i++)
			if (f->hit[i].windows >= FACES_LEAST && divide(f->hit[i].size, f->hit[i].windows) > size) {
				best = i;
				size = divide(f->hit[i].size, f->hit[i].windows);
			}
		if (!size || n == LIVE_FACES)
			return n;
		to[n++] = (struct live_face){ divide((f->hit[best].x + f->hit[best].size / 2) * 1000, f->hit[best].windows * FACES_W), divide((f->hit[best].y + f->hit[best].size / 2) * 1000, f->hit[best].windows * FACES_H), divide(size * 1000, FACES_W) };
		f->hit[best].windows = 0;
	}
}
