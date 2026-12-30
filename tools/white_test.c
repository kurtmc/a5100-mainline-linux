/*
 * Tries the white balance (mainline/initramfs/white.h) on the laptop: fine tuning, the table of colour temperatures, and the automatic white balance on made-up pictures. Those have the camera's colours:
 * dcraw's matrix of the sensor, gains that end at white, the curve of a screen, and the brightness and colour values that live view is measured by.
 *
 *	gcc -O2 -Wall -Wno-unused -o build/white_test tools/white_test.c -lm && build/white_test
 *
 * "before" is what the camera did until now: it made the average of the nearly grey points grey, or that of all points if there were few.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../mainline/initramfs/white.h"

enum { W = 80, H = 45, POINTS = W * H };
static double scene[POINTS][3];	/* what the sensor sees of it by white light, 1 is white */
static int bad;
static double vivid = 1;	/* live view may show colours stronger than they are */
#define CHECK(ok, ...) do { if (!(ok)) { bad++; printf("BAD: " __VA_ARGS__); } } while (0)

static const double sensor[3][3] = { { .5751, .2797, .1452 }, { .0621, .6755, .2625 }, { .0175, .1944, .7881 } };	/* from the colours of a screen */
static const double back[3][3] = { { 1.82, -.7267, -.0934 }, { -.1676, 1.7043, -.5367 }, { .0009, -.4043, 1.4034 } };

static double noises[5003];	/* made once, because this is asked for 100 million times */
static double noise(void) { static int n; return noises[n = (n + 1) % 5003]; }
static void noise_make(void) { for (int n = 0; n < 5003; n++) { noises[n] = -3; for (int i = 0; i < 6; i++) noises[n] += rand() / (double)RAND_MAX; } }
static double curve_at(double v) { return v <= 0 ? 0 : v >= 1 ? 1 : v <= .0031308 ? 12.92 * v : 1.055 * pow(v, 1 / 2.4) - .055; }

static double curve(double v) { static double at[8193]; if (!at[8192]) for (int i = 0; i <= 8192; i++) at[i] = curve_at(i / 8192.); return v <= 0 ? 0 : v >= 1 ? 1 : at[(int)(v * 8192 + .5)]; }

/* A part of the scene gets a colour of a screen, 0 to 255, in light that needs these gains and is so many stops stronger. */
static void paint(int x0, int y0, int x1, int y1, int rgb, struct white light, double stronger)
{
	double c[3], raw[3];

	for (int i = 0; i < 3; i++) {
		c[i] = (rgb >> (16 - 8 * i) & 255) / 255.;
		c[i] = c[i] <= .04045 ? c[i] / 12.92 : pow((c[i] + .055) / 1.055, 2.4);
	}
	for (int i = 0; i < 3; i++)
		raw[i] = sensor[i][0] * c[0] + sensor[i][1] * c[1] + sensor[i][2] * c[2];
	raw[0] *= 256. / light.red;
	raw[2] *= 256. / light.blue;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			for (int i = 0; i < 3; i++)
				scene[y * W + x][i] = raw[i] * pow(2, stronger);
}

/* One point of the small picture that live view is measured by */
static void look(int point, struct white w, double light, int *y, int *u, int *v)
{
	double raw[3], c[3], bright;

	for (int i = 0; i < 3; i++) {
		raw[i] = scene[point][i] * light * (i == 0 ? w.red / 256. : i == 2 ? w.blue / 256. : 1) * (1 + .03 * noise());
		raw[i] = raw[i] > 1 ? 1 : raw[i];
	}
	for (int i = 0; i < 3; i++)
		c[i] = 255 * curve(back[i][0] * raw[0] + back[i][1] * raw[1] + back[i][2] * raw[2]);
	bright = .299 * c[0] + .587 * c[1] + .114 * c[2];
	*y = bright + .5;
	*u = lround(vivid * (c[2] - bright) / 1.772);
	*v = lround(vivid * (c[0] - bright) / 1.402);
}

/* As long as the average is too bright or too dark, light changes, like the automatic exposure does it. card: only the middle counts */
static double exposed(struct white w, int card)
{
	double light = 1;

	for (int i = 0; i < 12; i++) {
		double sum = 0;
		int n = 0;

		for (int p = 0; p < POINTS; p += card ? 1 : 7) {
			int y, u, v;

			look(p, w, light, &y, &u, &v);
			if (card && (abs(p / W - H / 2) > 2 || abs(p % W - W / 2) > 2))
				continue;
			sum += y * y;
			n++;
		}
		light *= pow(BRIGHTNESS / sqrt(sum / n + 1), 2);
	}
	return light;
}

static unsigned int step_before(unsigned int gain, int colour, const struct tint *t, unsigned int slope)
{
	unsigned int wrong = divide((abs(colour) >> 6) * slope * 256, (t->bright >> 6) + 1);

	if (wrong < 4)
		return gain;
	wrong = gain * (wrong > 64 ? 64 : wrong) >> 9;
	gain = colour > 0 ? gain - wrong : gain + wrong;
	return gain < WHITE_LEAST ? WHITE_LEAST : gain > WHITE_MOST ? WHITE_MOST : gain;
}

/* lost: for how long nothing was grey before. darker: how many stops less than BRIGHTNESS the picture gets, as when Metering keeps a bright table or the sky from being burnt out */
static struct white follow(struct white w, int need, int now, int times, unsigned int lost, double darker, int *swing)
{
	double light = exposed(w, 0) * pow(2, -darker);

	struct white half = w;
	int way = 0;

	*swing = 0;
	for (int n = 0; n < times; n++) {
		struct tint all = { 0 }, grey = { 0 }, perhaps = { 0 };
		struct lights lights = white_lights(need);
		struct hue hue = white_hue(w);
		struct white last = w;

		if (n % 5 == 0)
			light = exposed(w, 0) * pow(2, -darker);
		for (int p = 0; p < POINTS; p++) {
			int y, u, v, is;

			look(p, w, light, &y, &u, &v);
			if (y < 32 || y > 220)
				continue;
			tint_add(&all, y, u, v);
			is = now ? white_grey(&lights, hue, y, u, v) : abs(u) <= 24 && abs(v) <= 24 ? GREY : COLOURED;
			if (is)
				tint_add(is == GREY ? &grey : &perhaps, y, u, v);
		}
		if (now) {
			w = white_next(w, &grey, (lost = grey.count >= WHITE_FEW ? 0 : lost + (lost < WHITE_LOST)) == WHITE_LOST ? &perhaps : 0, hue, &lights);
		} else {
			const struct tint *t = grey.count > 360 ? &grey : &all;

			if (t->count >= 360)
				w.red = step_before(w.red, t->v, t, 6), w.blue = step_before(w.blue, t->u, t, 8);
		}
		if (n >= times / 2) {
			if (n == times / 2)
				half = last;
			way += abs(stops(w.red) - stops(last.red)) + abs(stops(w.blue) - stops(last.blue));
			*swing = way - abs(stops(w.red) - stops(half.red)) - abs(stops(w.blue) - stops(half.blue));	/* one step to the right gains is none */
		}
	}
	return w;
}

/* The 24 colours of the usual test card */
static const int card[24] = { 0x735244, 0xc29682, 0x627a9d, 0x576c43, 0x8580b1, 0x67bdaa, 0xd67e2c, 0x505ba6, 0xc15a63, 0x5e3c6c, 0x9dbc40, 0xe0a32e, 0x383d96, 0x469449, 0xaf363c, 0xe7c71f, 0xbb5695, 0x0885a1, 0xf3f3f2, 0xc8c8c8, 0xa0a0a0, 0x7a7a79, 0x555555, 0x343434 };

static void room(struct white light, int walls)	/* many things and a wall */
{
	paint(0, 0, W, H, walls, light, 0);
	for (int i = 0; i < 18; i++)
		paint(4 + i % 6 * 12, 14 + i / 6 * 10, 12 + i % 6 * 12, 21 + i / 6 * 10, card[i], light, -.3);
}

enum { WALL = 0xc8c4bc, BRICK = 0xa8423a, LAWN = 0x4f7a34, PLANT = 0x406b35, SKY = 0x86a9d8, WOOD = 0x9c6b3f, SKIN = 0xc29682, BLUE = 0x3b5aa6, YELLOW = 0xe0b83c };

int main(void)
{
	const struct white lamp = white_kelvin(2850), warm = white_kelvin(3200), sun = white_kelvin(5300), shade = white_kelvin(7500), tube = { 628, 633 };	/* the last one: Sony's cool white tube */
	/* most: the greatest error, in percent. any: from any white balance on. If one colour fills the picture in a room, only from the right one on: nothing else says what is right */
	static const struct { const char *name; int need, any, most; } scenes[] = {
		{ "many colours, sun", 6, 1, 8 }, { "many colours, shade", 8, 1, 8 }, { "many colours, warm lamps", 12, 1, 9 }, { "many colours, light bulb", 12, 1, 9 }, { "many colours, cool tubes", 11, 1, 9 },
		{ "white wall, light bulb", 12, 1, 9 }, { "lawn, sun", 6, 1, 20 }, { "leaves everywhere, sun", 6, 1, 20 }, { "brick wall, sun", 6, 1, 20 }, { "blue wall, sun", 6, 1, 20 }, { "yellow wall, sun", 6, 1, 20 },
		{ "brick wall, warm lamps", 12, 0, 9 }, { "blue sky and lawn", 6, 1, 9 }, { "a face near, sun", 6, 1, 20 }, { "wooden table, grey cloth", 12, 1, 9 }, { "window and lamp", 11, 1, 40 },
		{ "dark chair, white table, bulb", 12, 1, 9 }, { "a face near, warm lamps", 12, 0, 20 }, { "wood everywhere, warm lamps", 12, 0, 20 },
	};

	noise_make();
	/* The table goes through Sony's own values, and the hues of them all lie on the line */
	static const struct { unsigned int kelvin; struct white w; } sony[] = { { 2500, { 383, 934 } }, { 3200, { 487, 670 } }, { 4500, { 627, 482 } }, { 6000, { 735, 396 } }, { 8500, { 849, 334 } }, { 5200, { 690, 428 } }, { 7500, { 810, 353 } }, { 2850, { 438, 774 } } };

	for (unsigned int i = 0; i < sizeof(sony) / sizeof(*sony); i++) {
		struct white w = white_kelvin(sony[i].kelvin);
		struct hue h = white_hue(sony[i].w);

		CHECK(fabs(w.red / (double)sony[i].w.red - 1) < .015 && fabs(w.blue / (double)sony[i].w.blue - 1) < .025, "%u K: %u %u, Sony has %u %u\n", sony[i].kelvin, w.red, w.blue, sony[i].w.red, sony[i].w.blue);
		CHECK(abs(h.off) <= 14, "%u K is %d off the line\n", sony[i].kelvin, h.off);
	}
	/* Fine tuning: each step is as large as the last, both ways cancel, and nothing leaves the range */
	for (int k = 3000; k <= 7500; k += 500) {
		struct white w = white_kelvin(k), a = white_tuned(w, 1, 0), g = white_tuned(w, 0, 1), b = white_tuned(white_tuned(w, 3, -2), -3, 2);

		CHECK(fabs(a.red / (double)w.red - 1.03) < .006 && fabs(a.blue / (double)w.blue - .966) < .006, "a step to amber at %d K: red x %.3f, blue x %.3f\n", k, a.red / (double)w.red, a.blue / (double)w.blue);
		CHECK(g.red < w.red && g.blue < w.blue, "a step to green at %d K is none\n", k);
		CHECK(fabs(b.red / (double)w.red - 1) < .008 && fabs(b.blue / (double)w.blue - 1) < .008, "3 steps and back at %d K: %u %u, not %u %u\n", k, b.red, b.blue, w.red, w.blue);
		for (int n = -9; n <= 9; n += 9)
			for (int m = -9; m <= 9; m += 9)
				CHECK(white_sane(white_tuned(w, n, m)), "%d %d at %d K leaves the range\n", n, m, k);
	}
	CHECK(white_tuned(sun, 0, 0).red == sun.red, "no fine tuning changes something\n");

	printf("%-28s %7s   before      now         (red and blue, and the greatest error from 1 to 4 beginnings)\n", "", "right");
	for (unsigned int n = 0; n < sizeof(scenes) / sizeof(*scenes); n++) {
		struct white right = n == 1 ? shade : n == 2 || n == 11 || n == 14 || n > 16 ? warm : n == 3 || n == 5 || n == 16 ? lamp : n == 4 ? tube : sun, got[2] = { 0 };
		const struct white start[] = { right, { 664, 479 }, { 383, 934 }, { 886, 316 } };
		int worst[2] = { 0 }, apart = 0, swings = 0;

		if (n < 5) room(right, WALL);
		if (n == 5) paint(0, 0, W, H, WALL, right, 0);
		if (n == 6) paint(0, 0, W, H, LAWN, right, 0), paint(30, 10, 36, 18, WALL, right, 0);
		if (n == 7) for (int i = 0; i < W; i += 4) paint(i, 0, i + 4, H, i % 8 ? LAWN : PLANT, right, i % 12 ? 0 : -1);
		if (n == 8 || n == 11) paint(0, 0, W, H, BRICK, right, 0), paint(0, 0, W, 2, WALL, right, 0);
		if (n == 9) paint(0, 0, W, H, BLUE, right, 0);
		if (n == 10) paint(0, 0, W, H, YELLOW, right, 0);
		if (n == 12) paint(0, 0, W, 20, SKY, right, 0), paint(0, 20, W, H, LAWN, right, 0), paint(50, 14, 60, 22, WALL, right, 0);
		if (n == 13) paint(0, 0, W, H, PLANT, right, 0), paint(20, 5, 60, H, SKIN, right, 0);
		if (n == 14) paint(0, 0, W, H, WOOD, right, 0), paint(30, 20, 50, 32, 0x8c8c8c, right, 0);
		if (n == 15) paint(0, 0, W / 2, H, WALL, warm, 0), paint(W / 2, 0, W, H, WALL, sun, 0);
		if (n == 16) paint(0, 0, W, H, 0x9a958c, right, 0), paint(0, 25, W, H, WALL, right, .6), paint(25, 8, 55, 34, 0x38332f, right, 0), paint(4, 6, 14, 20, WOOD, right, 0);
		if (n == 17) paint(0, 0, W, H, PLANT, right, 0), paint(20, 5, 60, H, SKIN, right, 0);
		if (n == 18) paint(0, 0, W, H, WOOD, right, 0);
		for (int now = 0; now < 2; now++) {
			for (int s = 0; s < (scenes[n].any ? 4 : 1); s++) {
				int swing, wrong;
				struct white w;

				w = follow(start[s], scenes[n].need * STOP, now, now ? s ? 40 : 60 : 80, s ? WHITE_LOST : 0, 0, &swing);
				wrong = 100 * fmax(fabs(w.red / (double)right.red - 1), fabs(w.blue / (double)right.blue - 1)) + .5;
				worst[now] = wrong > worst[now] ? wrong : worst[now];
				if (!s)
					got[now] = w;
				else if (now)
					apart = fmax(apart, 100 * fmax(fabs(w.red / (double)got[1].red - 1), fabs(w.blue / (double)got[1].blue - 1)));
				if (now)
					swings = swing > swings ? swing : swings;
			}
		}
		printf("%-28s %3u %3u  %3u %3u %3d%%   %3u %3u %3d%%%s\n", scenes[n].name, right.red, right.blue, got[0].red, got[0].blue, worst[0], got[1].red, got[1].blue, worst[1], worst[1] > scenes[n].most ? "  BAD" : "");
		bad += worst[1] > scenes[n].most;
		CHECK(scenes[n].most > 9 || apart <= 6, "%s: from another white balance on it ends %d%% apart\n", scenes[n].name, apart);
		for (int way = 1; way < 6; way++)	/* darker, more vivid, and both. With vivid colours it only has to come near: in the open there are few lights to choose from, and the first guess can stay */
			for (int s = 0; s < (scenes[n].any ? 4 : 1); s++) {
				int swing, wrong;
				struct white w;

				vivid = way < 3 ? 1 : 1.4;
				w = follow(start[s], scenes[n].need * STOP, 1, s ? 40 : 60, s ? WHITE_LOST : 0, way % 3 * 1.5, &swing);
				vivid = 1;
				wrong = 100 * fmax(fabs(w.red / (double)right.red - 1), fabs(w.blue / (double)right.blue - 1)) + .5;
				if (n == 15)	/* the lamp's gains are as right as the window's */
					wrong = fmin(wrong, 100 * fmax(fabs(w.red / (double)warm.red - 1), fabs(w.blue / (double)warm.blue - 1)));
				CHECK(wrong <= (way < 3 || scenes[n].most > 36 ? scenes[n].most : 36) && swing <= 24, "%s, %.1f stops darker, colours x %.1f, from %u %u on: %u %u, %d%% wrong, still changes by %d\n", scenes[n].name, way % 3 * 1.5, way < 3 ? 1 : 1.4, start[s].red, start[s].blue, w.red, w.blue, wrong, swing);
			}
		CHECK(swings <= 24, "%s: it still changes by %.1f%%\n", scenes[n].name, 100 * (pow(2, swings / (double)STOP) - 1));
	}
	/* White paper in the middle, as live_white() in liveview.h measures it: again and again with the gains of the last time, 12 times at most */
	int most = 0;
	double worst = 0;

	for (int kelvin = 2600; kelvin <= 9000; kelvin += 200)
		for (int start = 0; start < 3; start++) {
			struct white right = kelvin == 9000 ? tube : white_kelvin(kelvin), w = start == 0 ? sun : start == 1 ? lamp : shade;
			double light, wrong;
			int n = 0;

			paint(0, 0, W, H, BRICK, right, 0);
			paint(W / 2 - 8, H / 2 - 8, W / 2 + 8, H / 2 + 8, 0xf0f0f0, right, 0);
			for (; n < 12; n++) {
				struct tint card = { 0 };
				struct hue hue = white_hue(w), to;

				light = exposed(w, 1);
				for (int p = 0; p < POINTS; p++) {
					int y, u, v;

					look(p, w, light, &y, &u, &v);
					if (y >= 32 && y <= 220 && abs(p / W - H / 2) <= 6 && abs(p % W - W / 2) <= 6)
						tint_add(&card, y, u, v);
				}
				if (card.count < 50)
					continue;
				to = white_of(&card, hue);
				w = white_gains(to);
				if (white_near(to, hue))
					break;
			}
			wrong = 100 * fmax(fabs(w.red / (double)right.red - 1), fabs(w.blue / (double)right.blue - 1));
			worst = fmax(worst, wrong);
			most = n + 1 > most ? n + 1 : most;
			CHECK(n < 12 && wrong < 3, "white paper at %d K from %d on: %u %u after %d measurements, not %u %u\n", kelvin, start, w.red, w.blue, n + 1, right.red, right.blue);
		}
	printf("white paper: at most %d measurements, then up to %.1f%% wrong\n", most, worst);
	puts(bad ? "BAD" : "ALL GOOD");
	return !!bad;
}
