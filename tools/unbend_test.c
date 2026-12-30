/*
 * Tries the second half of the distortion correction (mainline/initramfs/unbend.h) on the laptop: lines that the lens has bent get straight, and what needs no shift stays as it is.
 *
 *	gcc -O2 -Wall -Wno-unused -o build/unbend_test tools/unbend_test.c -lm && build/unbend_test
 *	build/unbend_test IN OUT	does it with a developed picture: 6000x4000 points, U Y V Y. Compared with the photo that Sony's software made of the same one, 0.3 lines remain
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../mainline/initramfs/divide.h"
enum { WIDTH = 6000, HEIGHT = 4000, ROW = WIDTH / 2 };
static inline unsigned int bytes02(unsigned int w) { return w & 0xff00ff; }
static inline unsigned int bytes13(unsigned int w) { return w >> 8 & 0xff00ff; }
static void copy_lines(unsigned int *to, const volatile unsigned int *from, unsigned int bytes) { memcpy(to, (const void *)from, bytes); }
#include "../mainline/initramfs/unbend.h"

static int bad;
#define CHECK(ok, ...) do { if (!(ok)) { bad++; printf("BAD: " __VA_ARGS__); } } while (0)

static double bend(double x, double y, double much)	/* the line of the developed picture for a point of the photo, both from the middle */
{
	double r2 = (x * x + y * y) / (3000. * 3000 + 2000. * 2000);

	return y + much * y * (0.0458 - 0.1615 * r2 + 0.0368 * r2 * r2);
}

/* A picture of horizontal lines, 40 apart and soft, as this lens would show them */
static void draw(unsigned int *p, double much)
{
	for (int x = 0; x < ROW; x++) {
		double y = -2100;

		for (int line = 0; line < HEIGHT; line++) {
			int v;

			while (bend(2 * x + .5 - WIDTH / 2, y, much) < line + .5 - HEIGHT / 2)
				y += .25;
			while (y > -2200 && bend(2 * x + .5 - WIDTH / 2, y, much) > line + .5 - HEIGHT / 2)
				y -= .02;
			v = 128 + 90 * cos(y * 2 * M_PI / 40);
			p[line * ROW + x] = v << 24 | (255 - v) << 16 | v << 8 | 60;
		}
	}
}

/* The greatest distance between where the lines are and where they belong, for lines from "first" on */
static double wrong(const unsigned int *p, int first, int count)
{
	double most = 0;

	for (int x = 0; x < ROW; x += 25)
		for (int from = 40; from + 40 <= count; from += 40) {
			double c = 0, s = 0, e;

			for (int i = from; i < from + 40; i++) {
				double at = (first + i + .5 - HEIGHT / 2) * 2 * M_PI / 40, v = p[i * ROW + x] >> 8 & 255;

				c += v * cos(at);
				s += v * sin(at);
			}
			e = fabs(atan2(s, c)) / 2 / M_PI * 40;
			most = e > most ? e : most;
		}
	return most;
}

int main(int n, char **a)
{
	unsigned int *in = malloc(48000000), *out = malloc(48000000);
	double before;
	clock_t t;

	if (n == 3) {
		FILE *f = fopen(a[1], "rb"), *g = fopen(a[2], "wb");

		if (!f || !g || fread(in, 1, 48000000, f) != 48000000)
			return 1;
		unbend = BEND_ALL;
		t = clock();
		for (int y = 0; y < HEIGHT; y += 8)
			unbend_lines(out + y * ROW, in, y, 8, HEIGHT);
		printf("%.0f ms\n", (clock() - t) * 1000. / CLOCKS_PER_SEC);
		return fwrite(out, 1, 48000000, g) != 48000000;
	}
	for (int y = -1995; y < 1995; y += 37)	/* the last lines have too few around them */
		for (int x = -3000; x < 3000; x += 41) {
			unbend = BEND_ALL;
			CHECK(fabs(unbend_from(x + 3000, y + 2000) / 65536. - (bend(x + .5, y + .5, 1) - .5 + 2000)) < .15, "%d %d comes from line %.2f\n", x, y, unbend_from(x + 3000, y + 2000) / 65536.);
		}
	CHECK(bend_at(160) == 256 && bend_at(165) == 235 && bend_at(200) == 158 && bend_at(500) == 0 && bend_at(100) == 256, "focal lengths: %d %d %d %d\n", bend_at(160), bend_at(165), bend_at(200), bend_at(500));

	draw(in, 1);
	before = wrong(in, 0, HEIGHT);
	unbend = BEND_ALL;
	for (int y = 0; y < HEIGHT; y += 8)
		unbend_lines(out + y * ROW, in, y, 8, HEIGHT);
	printf("lines at 16 mm: up to %.1f away from their place before (20 is the most that this can tell), %.2f after\n", before, wrong(out, 0, HEIGHT));
	CHECK(before > 15 && wrong(out, 0, HEIGHT) < .3, "not straight\n");
	for (int y = 0; y < 3376; y += 16)	/* 16:9, and 16 lines at once as for the small photo */
		unbend_lines(out + y * ROW, in + 312 * ROW, y, 16, 3376);
	CHECK(wrong(out, 312, 3376) < .2, "16:9 is not straight: %.2f\n", wrong(out, 312, 3376));
	unbend = 0;
	unbend_lines(out, in + 312 * ROW, 800, 8, 3376);
	CHECK(!memcmp(out, in + 1112 * ROW, 8 * ROW * 4), "without the lens it is not a copy\n");
	for (int i = 0; i < HEIGHT; i++)	/* every brightness and colour stays, also the ends of the range */
		for (int x = 0; x < ROW; x++)
			in[i * ROW + x] = x % 256 * 0x01010101u;
	unbend = BEND_ALL;
	unbend_lines(out, in, 0, 8, HEIGHT);
	CHECK(!memcmp(out, in, 8 * ROW * 4), "an even column changes\n");
	for (int i = 0; i < HEIGHT; i++)	/* white and black stripes: the curve goes beyond both, which must not turn one into the other */
		memset(in + i * ROW, i / 20 % 2 ? 255 : 0, ROW * 4);
	for (int y = 0; y < 400; y += 16)
		unbend_lines(out + y * ROW, in, 400 + y, 16, HEIGHT);
	for (int x = 0, run = 99; x < ROW; x += 7, run = 99)
		for (int i = 1; i < 400; i++, run++)
			if ((out[i * ROW + x] >> 8 & 255) / 128 != (out[(i - 1) * ROW + x] >> 8 & 255) / 128) {
				CHECK(run > 14, "a stripe of %d lines at %d %d\n", run, x, i);
				run = 0;
			}
	puts(bad ? "BAD" : "ALL GOOD");
	return !!bad;
}
