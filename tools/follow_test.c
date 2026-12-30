/*
 * Tests mainline/initramfs/follow.h with drawn pictures on a PC. gcc -O2 -Wall -Wno-unused-function -o build/follow_test tools/follow_test.c -lm && build/follow_test
 * A subject with some spots moves over a background with other ones. The frame has to stay on it.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../mainline/initramfs/follow.h"

enum { W = 640, H = 360 };
static unsigned char picture[W * H * 2];
static struct follower f;
static int wrong;
#define CHECK(ok, ...) do { if (!(ok)) { printf("line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); wrong++; } } while (0)

/* Spots of different brightness that are always at the same place of the thing: 0 to 255 */
static double spots(double x, double y, int seed)
{
	return 128 + 50 * sin(x / (7 + seed % 3) + seed) * cos(y / (9 - seed % 4)) + 45 * sin((x + y) / 17 + seed * 2) + 25 * sin((x * 1.7 - y) / 31 + seed);
}

static double noise(void) { return rand() / (double)RAND_MAX * 10 - 5; }

/* The subject is 100 points wide. bright: of the whole scene. size: of the subject. blur: the lens is somewhere else */
static void draw(double cx, double cy, double shift, double bright, double size, int hidden, int blur)
{
	static double line[W];

	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			double dx = (x - cx) / size, dy = (y - cy) / size;

			line[x] = !hidden && dx * dx + dy * dy < 50 * 50 ? spots(dx, dy, 5) : spots(x + shift, y, 1) * .8;
		}
		for (int x = 0; x < W; x++) {
			double v = 0;

			for (int i = -blur; i <= blur; i++)
				v += line[x + i < 0 ? 0 : x + i >= W ? W - 1 : x + i] / (2 * blur + 1);
			v = v * bright + noise();
			picture[(y * W + x) * 2 + 1] = v < 0 ? 0 : v > 255 ? 255 : v;
			picture[(y * W + x) * 2] = 128;
		}
	}
}

static double away(double x, double y)
{
	struct live_face p = follow_place(&f);

	return hypot(p.x * .64 - x, p.y * .36 - y);
}

int main(void)
{
	const unsigned int *p = (const unsigned int *)picture;
	double worst;

	draw(320, 180, 0, 1, 1, 0, 0);
	follow_begin(&f, p, 1, 500, 500);
	CHECK(away(320, 180) < 4, "begins %.0f away", away(320, 180));
	worst = 0;
	for (int i = 1; i <= 200; i++) {	/* up to 21 points between two pictures: across the picture in 1.5 s */
		double x = 320 + 210 * sin(i / 12.), y = 180 + 90 * sin(i / 8.);

		draw(x, y, i * 3, 1 + .25 * sin(i / 40.), 1, 0, 0);
		CHECK(follow_picture(&f, p, 1), "lost in picture %d", i);
		worst = fmax(worst, away(x, y));
	}
	printf("moves: at most %.0f points away\n", worst);
	CHECK(worst < 20, "too far");

	draw(320, 180, 0, 1, 1, 0, 0);
	follow_begin(&f, p, 5, 500, 500);
	worst = 0;
	for (int i = 0; i < 1500; i++) {	/* held in the hand for a minute: small steps must not add up */
		double x = 320 + 9 * sin(i / 7.) + 6 * sin(i / 31.), y = 180 + 7 * sin(i / 9.);

		draw(x, y, i % 400, 1, 1, 0, 0);
		follow_picture(&f, p, 1);
		worst = fmax(worst, away(x, y));
	}
	printf("a minute in the hand: at most %.0f points away\n", worst);
	CHECK(worst < 8, "slides away");

	draw(200, 180, 0, 1, 1, 0, 0);
	follow_begin(&f, p, 2, 200000 / W, 500);
	for (int i = 0; i <= 200; i++) {	/* comes nearer: 1.7 times larger in 8 s */
		draw(200 + i, 180, 0, 1, 1 + i / 280., 0, 0);
		follow_picture(&f, p, 1);
	}
	printf("comes nearer: %.0f points away\n", away(400, 180));
	CHECK(f.number && away(400, 180) < 40, "nearer: %.0f away", away(400, 180));

	draw(300, 180, 0, 1, 1, 0, 0);
	follow_begin(&f, p, 3, 300000 / W, 500);
	for (int i = 0; i < 40; i++) {	/* the lens looks for the focus */
		draw(300 + i * .75, 180, 0, 1, 1, 0, i < 36 ? 30 : 0);
		follow_picture(&f, p, 0);
	}
	CHECK(f.number && away(329, 180) < 10, "out of focus: %.0f away", away(329, 180));

	for (int i = 0; i < 15; i++) {	/* behind something, and it comes out somewhere else */
		draw(329 + i * 8, 180, 0, 1, 1, 1, 0);
		CHECK(follow_picture(&f, p, 1), "hidden: given up after %d pictures", i);
	}
	draw(470, 200, 0, 1, 1, 0, 0);
	for (int i = 0; i < 3; i++)
		follow_picture(&f, p, 1);
	CHECK(f.number && !f.lost && away(470, 200) < 10, "back again: %.0f away", away(470, 200));

	for (int i = 0; i < 40; i++) {	/* gone */
		draw(0, 0, i, 1, 1, 1, 0);
		follow_picture(&f, p, 1);
	}
	CHECK(!f.number, "it follows the background");
	draw(620, 340, 0, 1, 1, 0, 0);
	follow_begin(&f, p, 4, 1000, 1000);
	for (int i = 0; i < 100; i++) {	/* nothing outside of the picture is read */
		draw(620 - i * 6, 340 - i * 3, 0, 1, 1, 0, 0);
		follow_picture(&f, p, 1);
	}
	CHECK(f.number && away(26, 43) < 40, "from the corner: %.0f away", away(26, 43));
	printf("%s\n", wrong ? "BAD" : "ALL GOOD");
	return !!wrong;
}
