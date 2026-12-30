/*
 * Tries the metering "Multi" (mainline/initramfs/zones.h) with made-up scenes on a PC. gcc -O2 -Wall -Wno-unused -o build/zones_test tools/zones_test.c -lm && build/zones_test
 * A scene says how many stops of light each of the 80x45 points has, and how bright the photographer wants what. A pretended live view with a tone curve, noise and a shaking hand is metered as in liveview.h, again and again, from far too dark
 * and far too bright on. Compared are the plain average, which this camera used before, and the zones. For an even scene both have to agree.
 *	build/zones_test FILE..		says what both think of pictures of live view: how many stops too bright
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../mainline/android/camera/decide.h"
#include "../mainline/initramfs/zones.h"

enum { W = WEIGHT_W, H = WEIGHT_H };
static double scene[H][W], shake;
static int needs;	/* light: what a point with 0 stops needs */
static double shoulder = 1;	/* the tone curve in the bright parts: 1 is the one that light.h has from the camera, and with more they are brighter */

static double noise(void)	/* from a list, a new number would take most of the test's time */
{
	static double some[4099];
	static unsigned int n;

	for (int i = 0; !some[4098] && i < 4099; i++)
		for (int k = some[i] = -6; k < 6; k++)
			some[i] += rand() / (double)RAND_MAX;
	return some[n++ % 4099];
}

/* The value in live view for a point with so many stops more than BRIGHTNESS, without noise */
static double tone(double stops_over)
{
	static const double curve[][2] = { { 0, 0 }, { 1, 278. / 384 }, { 2, 475. / 384 }, { 3, 588. / 384 }, { 4, 660. / 384 }, { 6, 692. / 384 }, { 99, 692. / 384 } };
	double s = stops_over;

	for (int i = 1; s > 0 && i < 7; i++)
		if (stops_over < curve[i][0]) {
			s = shoulder * (curve[i - 1][1] + (stops_over - curve[i - 1][0]) / (curve[i][0] - curve[i - 1][0]) * (curve[i][1] - curve[i - 1][1]));
			break;
		}
	return 140 * pow(2, s / 2);
}

static int seen(double stops_over)
{
	static double list[32 * 64], made;
	double v;

	for (int i = 0; made != shoulder && i < 32 * 64; i++)
		list[i] = tone((i - 16 * 64) / 64.);
	made = shoulder;
	v = list[(int)(fmax(-15.9, fmin(15.9, stops_over)) * 64 + 16 * 64)] + 0.8 * noise();
	return v < 0 ? 0 : v > 255 ? 255 : v + 0.5;
}

/* One measurement. light: the exposure, in STOP: with 0, a point of the scene with 0 stops is as bright as wanted. Returns how much brighter than wanted the picture is. */
static int measure(const struct zones *place, int light, int multi)
{
	struct zones z = *place;
	unsigned int sum = 0;
	int dx = lround(shake * noise()), dy = lround(shake * noise());

	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			int sx = x + dx, sy = y + dy, v = seen(scene[sy < 0 ? 0 : sy >= H ? H - 1 : sy][sx < 0 ? 0 : sx >= W ? W - 1 : sx] + light / (double)STOP);

			sum += v * v;
			z.sum[x / ZONE] += v * v;
		}
		if (y % ZONE == ZONE - 1)
			zones_row(&z, y / ZONE);
	}
	sum = brighter_than_wanted(divide(sum, W * H));
	return multi ? zones_brighter(&z, sum, needs + light) : (int)sum;
}

/* Follows the light like live_meter() does. Returns where it ends, *swing: the largest step after 15 measurements, 3 s */
static int settle(const struct live_wish *w, int from, int multi, int *swing)
{
	struct zones place;
	int light = from, need = from;

	zones_place(&place, w);
	*swing = 0;
	for (int i = 0; i < 60; i++) {
		int off = light - measure(&place, light, multi) - need, change;

		need += multi ? zones_calm(off) : off;
		change = need - light;
		if (change > -STOP / 14 && change < STOP / 14)
			continue;
		light += change;
		if (i >= 15 && abs(change) > *swing)
			*swing = abs(change);
	}
	return light;
}

static void fill(double v) { for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) scene[y][x] = v; }
static void box(int x0, int y0, int x1, int y1, double v) { for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) scene[y][x] = v; }
static void person(double cx, double cy, double size, double v)	/* a head and shoulders */
{
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			if (hypot(x - cx, (y - cy) * 0.8) < size || (y > cy + size && hypot((x - cx) / 2, y - cy - 3 * size) < 1.6 * size))
				scene[y][x] = v;
}

static int bad, shaken[2];
#define CHECK(ok, ...) do { if (!(ok)) { bad++; printf("BAD: " __VA_ARGS__); } } while (0)

/* What both meterings say to a picture of live view, 640x360 points, U Y V Y. If the camera's own software took it, 0 would be the same exposure. */
static int look(const char *file)
{
	static unsigned char p[640 * 360 * 2];
	struct zones z = { 0 };
	unsigned int sum = 0;
	FILE *f = fopen(file, "rb");
	int all, both, size = f ? fread(p, 1, sizeof(p), f) : 0;

	if (f)
		fclose(f);
	if (size != sizeof(p))
		return printf("%s: not a picture of live view\n", file), 1;
	zones_place(&z, &(struct live_wish){ .focus = FOCUS_ONCE });
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			int v = p[((y * 8 + 4) * 640 + x * 8 + 4) * 2 + 1];

			sum += v * v;
			z.sum[x / ZONE] += v * v;
		}
		if (y % ZONE == ZONE - 1)
			zones_row(&z, y / ZONE);
	}
	all = brighter_than_wanted(divide(sum, W * H));
	both = zones_brighter(&z, all, 23 * STOP / 2);	/* the light of a room */
	printf("%6.2f %6.2f  %s\n", all / (double)STOP, both / (double)STOP, file);
	return 0;
}

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++)
		bad += look(argv[i]);
	if (argc > 1)
		return !!bad;

	const struct live_wish wide = { .focus = FOCUS_ONCE }, spot = { .focus = FOCUS_ONCE, .focus_x = 250, .focus_y = 420, .focus_size = 100 };
	/* What the photographer looks at has 0 stops. least and most: how bright it may become, in stops. The zones may change the average by one stop at most, so what it gets very wrong stays partly wrong */
	static const struct { const char *name; int day, spot; double least, most; } scenes[] = {
		{ "even", 0, 0, -.03, .03 }, { "even, in the sun", 1, 0, -.03, .03 }, { "even, in every detail", 0, 0, -.6, .6 }, { "person before a bright sky", 1, 0, -1.7, .3 }, { "landscape with a bright sky", 1, 0, -.9, .3 },
		{ "room with a window", 0, 0, -.45, .3 }, { "person on a stage", 0, 0, -.3, 2 }, { "person in the snow", 1, 0, -1.5, .3 }, { "a face at the side, focus on it", 1, 1, -1.85, .3 }, { "a street at night with lamps", 0, 0, -.5, .5 },
		{ "black cat on a grey floor", 0, 0, 0, 2 }, { "white plate on a grey table", 0, 0, -1.8, 0 },
	};

	printf("%-34s %8s %8s   (stops, 0 is as bright as wanted)\n", "", "average", "zones");
	for (shoulder = 0.85; shoulder < 1.2; shoulder += 0.15)
		for (unsigned int n = 0; n < sizeof(scenes) / sizeof(*scenes); n++) {
			const struct live_wish *w = scenes[n].spot ? &spot : &wide;
			double got[2];

			srand(7);
			needs = (scenes[n].day ? 8 : 12) * STOP;
			fill(0);
			if (n == 2) for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) scene[y][x] = 0.8 * noise();
			if (n == 3) fill(3), person(40, 16, 7, 0);
			if (n == 4) box(0, 0, W, 20, 2.7);
			if (n == 5) box(52, 4, 72, 24, 4.5);
			if (n == 6) fill(-5), person(40, 16, 6, 0);
			if (n == 7) fill(2), person(40, 18, 5, 0);
			if (n == 8) fill(2.5), person(20, 18, 5, 0);
			if (n == 9) { for (int i = 0; i < 12; i++) box(i * 7, i * 3 % 14, i * 7 + 2, i * 3 % 14 + 2, 7); }
			if (n == 10) box(30, 12, 50, 34, -3);
			if (n == 11) box(30, 12, 50, 34, 2.5);
			for (int multi = 0; multi < 2; multi++) {
				int first = settle(w, 0, multi, &(int){ 0 });

				got[multi] = first / (double)STOP;
				for (int from = -9; from <= 9; from += 3) {
					int swing, is;

					shake = 0;
					is = settle(w, from * STOP, multi, &swing);
					CHECK(!multi || abs(is - first) < STOP / 3, "%s: from %d stops on it ends at %.2f, not %.2f\n", scenes[n].name, from, is / (double)STOP, first / (double)STOP);
					CHECK(!multi || swing <= STOP / 13, "%s: from %d stops on it still moves by %.2f after 15 measurements\n", scenes[n].name, from, swing / (double)STOP);	/* the smallest step is 1/14 */
					shake = 0.3;
					settle(w, from * STOP, multi, &swing);
					shaken[multi] = swing > shaken[multi] ? swing : shaken[multi];
					CHECK(!multi || swing < STOP / 4, "%s: with a shaking hand it moves by %.2f\n", scenes[n].name, swing / (double)STOP);
				}
				shake = 0;
			}
			printf("%-34s %8.2f %8.2f%s\n", scenes[n].name, got[0], got[1], got[1] < scenes[n].least || got[1] > scenes[n].most ? "  BAD" : "");
			bad += got[1] < scenes[n].least || got[1] > scenes[n].most;
			if (n < 2) CHECK(fabs(got[1] - got[0]) < 0.01, "an even scene is different now\n");
		}

	/* A slow way from one scene to another: no jump that the scene did not make */
	shoulder = 1;
	needs = 8 * STOP;
	double most = 0, before = 0;
	for (int k = 0; k <= 200; k++) {
		int swing;
		double is;

		srand(7);
		fill(3); person(k * .4, 16, 7, 0);
		is = settle(&wide, 0, 1, &swing) / (double)STOP;
		if (k) most = fmax(most, fabs(is - before));
		before = is;
	}
	printf("the largest step while a hand shakes: %.2f with the average, %.2f with the zones\n", shaken[0] / (double)STOP, shaken[1] / (double)STOP);
	printf("a person walks through the picture: steps of at most %.2f stops for half a point of 80\n", most);
	CHECK(most < 0.35, "it jumps\n");
	printf("%s\n", bad ? "BAD" : "ALL GOOD");
	return !!bad;
}
