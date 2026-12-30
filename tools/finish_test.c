/* Checks what happens to a developed photo before it becomes a file (mainline/initramfs/tone.h, finish.h, hdr.h) with made up pictures. gcc -O2 -o finish_test finish_test.c -lm */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
enum { WIDTH = 1600, HEIGHT = 800 };
#include "../mainline/initramfs/small.h"
#include "../mainline/android/camera/decide.h"

static void copy_lines(unsigned int *to, const volatile unsigned int *from, unsigned int bytes)
{
	memcpy(to, (const void *)from, bytes);
}
#include "../mainline/initramfs/white.h"
#include "../mainline/initramfs/unbend.h"
#include "../mainline/initramfs/hdr.h"

static int bad;
#define CHECK(ok, ...) do { if (!(ok) && bad++ < 20) printf(__VA_ARGS__); } while (0)

/* What tone_with() does in exact numbers: straight lines between the logarithms */
static double exact(double bright, double steps)
{
	enum { N = sizeof(tone_light) / sizeof(tone_light[0]) };
	double light;
	int i = 0;

	while (i < N - 2 && bright >= tone_light[i + 1][0])
		i++;
	light = bright < 1 ? 517 + STOP * log2(bright) : tone_light[i][1] + log2(bright / tone_light[i][0]) / log2((double)tone_light[i + 1][0] / tone_light[i][0]) * (tone_light[i + 1][1] - tone_light[i][1]);
	light += steps;
	if (light >= tone_light[N - 1][1])
		return 255;
	for (i = 0; tone_light[i + 1][1] <= light; i++)
		;
	return light < 517 ? exp2((light - 517) / STOP) : tone_light[i][0] * pow((double)tone_light[i + 1][0] / tone_light[i][0], (light - tone_light[i][1]) / (tone_light[i + 1][1] - tone_light[i][1]));
}

/* Black as the picture units leave it, U and V so many 16ths short of grey on average, has to stay grey with more light. */
static void black(int gain, unsigned int u, unsigned int v)
{
	static struct tone t;

	for (int steps = STOP; steps <= 4 * STOP; steps += STOP) {
		tone_make(&t, steps, gain);
		for (int y = 1; y < 6; y++) {
			double sum[2] = { 0 };

			for (unsigned int k = 0; k < 16; k++) {
				unsigned int w = (y << 24 | 128 << 16 | y << 8 | 128) - (k < v ? 1 << 16 : 0) - (k < u);

				tone_words(&w, 1, &t);
				sum[0] += (w & 255) / 16. - 8;
				sum[1] += (w >> 16 & 255) / 16. - 8;
			}
			CHECK(fabs(sum[0]) < 0.6 && fabs(sum[1]) < 0.6, "gain %d, %d steps more: black %d has the colour %f %f\n", gain, steps, y, sum[0], sum[1]);
		}
		for (int y = 0; t.bright[y * 16] < 16; y++)	/* noise gets less colour than light */
			CHECK(t.colour[y] / 256. < 0.65 * (t.bright[y * 16] + 4.5) / (y + 2), "%d steps more: %f times the colour in black, at %d\n", steps, t.colour[y] / 256., y);
	}
}

static void tones(void)
{
	static struct tone t;
	double worst = 0;

	for (int steps = -3 * STOP; steps <= 7 * STOP; steps += 48) {
		tone_make(&t, steps, 4 * STOP);
		for (int i = 1; i <= 4080; i++) {
			double off = fabs(t.bright[i] - exact(i / 16., steps));

			CHECK(t.bright[i] >= t.bright[i - 1], "%d steps: darker at %d\n", steps, i);
			if (!(i & 15))	/* between whole values it is a straight line */
				worst = off > worst ? off : worst;
		}
		CHECK(!t.bright[0] && (steps < 0 || t.bright[4080] == 255), "%d steps: black %d, white %d\n", steps, t.bright[0], t.bright[4080]);
	}
	CHECK(worst < 1.2, "a tone is off by %f\n", worst);
	tone_make(&t, 0, 4 * STOP);
	for (unsigned int k = 0, w = 1; k < 100000; k++, w = w * 1664525 + 1013904223) {
		unsigned int same = w;

		tone_words(&same, 1, &t);
		CHECK(same == w, "no more light, but %08x became %08x\n", w, same);
	}
	tone_make(&t, 4 * STOP, 4 * STOP);
	black(100, 8, 16);
	black(4 * STOP, 6, 10);
	printf("four stops more, brightness:new (colour): ");
	for (int y = 0; y < 256; y = y * 5 / 4 + 1)
		printf("%d:%d (%.1f) ", y, t.bright[y * 16], t.colour[y] / 256.);
	printf("\ntones within %.2f values of the exact ones\n", worst);
}

/* Noise with a normal distribution */
static double noise(double much)
{
	double sum = -6;

	for (int i = 0; i < 12; i++)
		sum += rand() / (RAND_MAX + 1.);
	return sum * much;
}

static unsigned char limit(double v) { return v < 0 ? 0 : v > 255 ? 255 : v + .5; }

/* Brightness and colours without noise. Four squares of 400: even grey, grey with lines and steps, colours with sharp borders, a ramp. The same again below, darker. */
static void scene(int x, int y, double *bright, double *u, double *v)
{
	int part = x / 400, dark = y >= 400;

	x %= 400;
	*u = *v = 128;
	*bright = dark ? 24 : 90;
	if (part == 1)
		*bright += (x / 50 & 1) * (dark ? 20 : 40) + (x % 50 == 25) * 30;	/* steps, and lines one point wide */
	if (part == 2 && (x / 100 + y / 100) % 2)
		*u = 100, *v = 170;
	if (part == 3)
		*bright = x / 4 + 20;
}

static unsigned int plain[WIDTH / 2 * HEIGHT], noisy[WIDTH / 2 * HEIGHT], done[WIDTH / 2 * HEIGHT];

static void develop(double much)
{
	for (int y = 0; y < HEIGHT; y++)
		for (int x = 0; x < WIDTH; x += 2) {
			unsigned char *p = (unsigned char *)&plain[y * (WIDTH / 2) + x / 2], *n = (unsigned char *)&noisy[y * (WIDTH / 2) + x / 2];
			double bright[2], u, v;

			scene(x + 1, y, &bright[1], &u, &v);
			scene(x, y, &bright[0], &u, &v);
			for (int i = 0; i < 2; i++) {
				p[i * 2 + 1] = limit(bright[i]);
				n[i * 2 + 1] = limit(bright[i] + noise(much));
			}
			p[0] = u, p[2] = v;
			n[0] = limit(u + noise(much * .6));
			n[2] = limit(v + noise(much * .8));
		}
}

/* As picture_jpeg() does it: each core has its quarter of the picture, in bands */
static void finish_all(struct finish how, int band, int cores)
{
	finish_set(how);
	finish_prepare(noisy, HEIGHT);
	memcpy(done, noisy, sizeof(done));
	for (int core = cores - 1; core >= 0; core--)
		for (int y = core * HEIGHT / cores; y < (core + 1) * HEIGHT / cores; y += band)
			finish_lines(done + y * (WIDTH / 2), noisy, y, band, HEIGHT);
	if (how.grain || how.lift)
		munmap(finish_colours, 3 * DOWN * sizeof(*finish_colours));
}

/* The noise in a part of the picture: how far a byte of each word is from its average in this place, on average. off: how far the average is from what it was without noise. */
static double left(const unsigned int *a, int byte, int x0, int x1, int y0, int y1, double *off)
{
	double sum = 0, square = 0, n = 0;

	for (int y = y0; y < y1; y++)
		for (int x = x0 / 2; x < x1 / 2; x++, n++) {
			double d = ((unsigned char *)&a[y * (WIDTH / 2) + x])[byte] - ((unsigned char *)&plain[y * (WIDTH / 2) + x])[byte];

			sum += d;
			square += d * d;
		}
	*off = sum / n;
	return sqrt(square / n - sum / n * sum / n);
}

static void noises(void)
{
	static const struct { int grain; double noise, bright, colour; } wanted[] = { { 1, 2.5, .8, .3 }, { 2, 2.5, .65, .2 }, { 3, 4, .4, .15 } };	/* what may be left of it */

	for (int k = 0; k < 3; k++) {
		double off[6], before[3], after[3], line = 0, step = 0, lines = 0, steps = 0, tint, all;

		develop(wanted[k].noise);
		finish_all((struct finish){ .grain = wanted[k].grain }, 8, 4);
		before[0] = left(noisy, 1, 40, 360, 40, 360, off); before[1] = left(noisy, 0, 40, 360, 40, 360, off); before[2] = left(noisy, 2, 40, 360, 40, 360, off);
		after[0] = left(done, 1, 40, 360, 40, 360, off); after[1] = left(done, 0, 40, 360, 40, 360, off + 1); after[2] = left(done, 2, 40, 360, 40, 360, off + 2);
		CHECK(after[0] < before[0] * wanted[k].bright && after[1] < before[1] * wanted[k].colour + .3 && after[2] < before[2] * wanted[k].colour + .3, "grain %d leaves too much noise\n", wanted[k].grain);
		CHECK(fabs(off[0]) < .3 && fabs(off[1]) < .3 && fabs(off[2]) < .3, "grain %d changes even grey by %f %f %f\n", wanted[k].grain, off[0], off[1], off[2]);
		for (int y = 20; y < 380; y++)
			for (int x = 450; x < 750; x += 50) {
				unsigned char *p = (unsigned char *)&done[y * (WIDTH / 2)];

				line += p[(x + 25) * 2 + 1] - (p[(x + 21) * 2 + 1] + p[(x + 29) * 2 + 1]) / 2.;
				lines++;
				step += abs(p[(x + 1) * 2 + 1] - p[(x - 2) * 2 + 1]);
				steps++;
			}
		line /= lines;
		step /= steps;
		tint = left(done, 0, 806, 894, 106, 194, off);	/* close to the borders of a coloured square */
		all = left(done, 1, 1210, 1590, 10, 390, off + 1);
		printf("grain %d: noise of brightness %.2f to %.2f, U %.2f to %.2f, V %.2f to %.2f; a line of 30 has %.1f, a step of 40 has %.1f; colour next to a border off by %.1f; on a ramp %.2f\n", wanted[k].grain, before[0], after[0], before[1], after[1], before[2], after[2], line, step, off[0], all);
		CHECK(line > 30 - (2 << wanted[k].grain) && step > 40 - (2 << wanted[k].grain), "grain %d: a line of 30 became %f, a step of 40 %f\n", wanted[k].grain, line, step);
		CHECK(fabs(off[0]) < 5 && tint < 5 && fabs(off[1]) < .5, "grain %d: colours at a border are off by %f, the ramp by %f\n", wanted[k].grain, off[0], off[1]);
	}
	/* However the picture is cut into bands, it is the same. */
	{
		static unsigned int first[WIDTH / 2 * HEIGHT];
		const struct finish how = { .light = STOP, .grain = 3 };

		finish_all(how, 8, 4);
		memcpy(first, done, sizeof(first));
		finish_all(how, 16, 1);
		CHECK(!memcmp(first, done, sizeof(first)), "borders of bands can be seen\n");
		finish_all((struct finish){ 0 }, 8, 4);
		CHECK(!memcmp(noisy, done, sizeof(done)), "nothing to do, but the picture changed\n");
	}
	CHECK(!finish_grain(NOISE_NORMAL, 800) && finish_grain(NOISE_NORMAL, 1000) == 1 && finish_grain(NOISE_NORMAL, 25600) == 3 && finish_grain(NOISE_LOW, 25600) == 2 && !finish_grain(NOISE_LOW, 1600) && !finish_grain(NOISE_OFF, 25600), "wrong strength\n");
}

static double mean(const unsigned int *a, int x0, int x1, int y0, int y1)
{
	double sum = 0;

	for (int y = y0; y < y1; y++)
		for (int x = x0 / 2; x < x1 / 2; x++)
			sum += bytes13(a[y * (WIDTH / 2) + x]) >> 16;
	return sum / (y1 - y0) / (x1 / 2 - x0 / 2);
}

/* A picture for the D-Range Optimizer: dark on the left and bright on the right, both with squares that differ a little */
static void two_halves(int dark, int bright)
{
	for (int y = 0; y < HEIGHT; y++)
		for (int x = 0; x < WIDTH / 2; x++)
			noisy[y * (WIDTH / 2) + x] = 0x00800080 | ((x < WIDTH / 4 ? dark : bright) + ((x / 20 + y / 40) & 1) * 4) * 0x01000100;
}

static void ranges(void)
{
	double before = 0;

	for (int level = 0; level <= 5; level++) {
		struct finish how = finish_for(NOISE_OFF, level, 0);
		double dark, bright, contrast, edge;

		CHECK(!how.grain && !how.light && how.lift >= 0, "level %d: %d %d %d\n", level, how.grain, how.light, how.lift);
		two_halves(20, 200);
		finish_all(how, 8, 4);
		dark = mean(done, 160, 480, 80, 720);
		bright = mean(done, 1120, 1440, 80, 720);
		contrast = (mean(done, 202, 238, 162, 198) - mean(done, 242, 278, 162, 198));
		edge = mean(done, 720, 798, 80, 720);
		printf("level %d: dark 22 became %.1f, its squares of 4 differ by %.1f, close to the border %.1f; bright 202 became %.1f\n", level, dark, fabs(contrast), edge, bright);
		CHECK(level ? dark > before + 3 : fabs(dark - 22) < .1, "level %d makes it no brighter\n", level);
		CHECK(fabs(bright - 202) < 1 && !memcmp(done + 200 * (WIDTH / 2) + WIDTH * 3 / 8, noisy + 200 * (WIDTH / 2) + WIDTH * 3 / 8, 400), "level %d changes the bright part\n", level);
		CHECK(fabs(contrast) > (level ? 5 : 3.9), "level %d: flat\n", level);
		CHECK(fabs(edge - dark) < 3 + dark * .05, "level %d: a rim\n", level);
		before = dark;
		finish_set(how);
		if (how.lift)
			finish_lift();
		for (int i = 16, last = 0, now; i <= 4080 && how.lift; i += 16, last = now) {	/* on an edge the surroundings are the point itself */
			now = finish_pair(i * 0x10001, 0x08000800, 256 << 6) >> 24;
			CHECK(now >= last, "level %d: %d is darker than %d\n", level, i / 16, i / 16 - 1);
		}
	}
	two_halves(20, 200);
	finish_all(finish_for(NOISE_OFF, RANGE_AUTO, 0), 8, 4);
	CHECK(finish.lift == LIFT_AUTO_MOST && mean(done, 160, 480, 80, 720) > 40, "Auto lifts by %d\n", finish.lift);
	two_halves(90, 100);
	finish_all(finish_for(NOISE_OFF, RANGE_AUTO, 0), 8, 4);
	CHECK(!finish.lift && !memcmp(done, noisy, sizeof(done)), "Auto lifts an even picture by %d\n", finish.lift);
}

/* A photo of a scene with more contrast than one photo can show: dark on the left, bright beyond white on the right, with squares of random brightness. moved: by so many points. object: something that is only in this photo */
static void take(int steps, int across, int down, double much, int object)
{
	for (int y = 0; y < HEIGHT; y++)
		for (int x = 0; x < WIDTH; x++) {
			int sx = x - across + 1000, sy = y - down + 1000, part = sx < 1500 ? 0 : sx < 2100 ? 1 : 2;
			unsigned int random = (sx / 37 * 7919 + sy / 23 * 104729) * 2654435761u >> 16;
			double light = (part == 0 ? 1550 : part == 1 ? 2900 : 4800) + (int)(random % 300) - 150 + (int)((sx / 37 * 2654435761u >> 16) % 100) + (int)((sy / 23 * 2654435761u >> 16) % 100) - 100 + steps;

			if (object && part == 0 && sx > 1200 && sx < 1300 && sy > 1300 && sy < 1400)
				light += 3 * STOP;
			((unsigned char *)noisy)[(y * WIDTH + x) * 2 + 1] = limit(exact(1, light - 517) + noise(much));
			((unsigned char *)noisy)[(y * WIDTH + x) * 2] = limit(128 + noise(much / 2));
		}
}

/* How much the squares differ in a part of the picture, and the noise in them */
static double squares(const unsigned int *a, int x0, int x1, double *noise)
{
	double sum = 0, square = 0, within = 0;
	int n = 0;

	for (int y = 1000 / 23 * 23 + 23 - 1000; y + 23 < HEIGHT; y += 23)
		for (int x = 1000 / 37 * 37 + 37 - 1000; x + 37 < x1; x += 37) {
			double here = 0, here2 = 0;

			if (x < x0)
				continue;
			for (int k = 0; k < 64; k++) {
				double v = ((const unsigned char *)a)[((y + 8 + k / 8) * WIDTH + x + 14 + k % 8) * 2 + 1];

				here += v / 64;
				here2 += v * v / 64;
			}
			sum += here, square += here * here, n++;
			within += here2 - here * here;
		}
	*noise = sqrt(within / n);
	return sqrt(square / n - sum / n * sum / n);
}

static void hdrs(void)
{
	static unsigned int first[WIDTH / 2 * HEIGHT];
	const unsigned int bars[LIVE_BARS] = { [2] = 100, [30] = 100, [63] = 100 };

	CHECK(hdr_begin(RANGE_OFF, bars) == 1 && !hdr.steps && hdr_begin(RANGE_AUTO, bars) == 1 && hdr_begin(RANGE_HDR + 7, bars) == 1, "HDR although nobody wants it\n");
	CHECK(hdr_begin(RANGE_HDR, bars) == 3 && hdr.steps == 2 * STOP, "Auto takes %d steps\n", hdr.steps);
	for (int range = 1; range <= 6; range++)
		for (int object = 0; object < 2; object++) {
			struct exposure normal = { stops(20000), 2 * STOP, 4 * STOP }, x;
			struct white white = { 400, 500 };
			double before, after, noise0, noise1, middle, ghost = 0;

			CHECK(hdr_begin(RANGE_HDR + range, bars) == 3 && hdr.steps == range * STOP / 2, "wrong steps\n");
			for (hdr.left = 2; hdr.left >= 0; hdr.left--) {
				x = hdr_exposure(hdr.left == 2 ? normal : (struct exposure){ 1, 2, 3 }, stops(250));
				white = hdr_white(hdr.left == 2 ? white : (struct white){ 1, 2 });
				CHECK(abs(light_of(x) - light_of(normal) - (hdr.left == 2 ? -hdr.steps : hdr.left ? hdr.steps : 0)) < 2 && x.aperture == normal.aperture && white.red == 400, "photo %d of HDR has the wrong light\n", hdr.left);
				take(light_of(x) - light_of(normal), hdr.left == 2 ? 46 : hdr.left ? -30 : 0, hdr.left == 2 ? -18 : hdr.left ? 24 : 0, 2, object && hdr.left);
				finish_set(hdr_finish((struct finish){ 0 }));
				if (hdr.left)
					hdr_keep(noisy);
			}
			hdr.left = 0;
			memcpy(done, noisy, sizeof(done));
			finish_picture(noisy, HEIGHT);
			for (int y = 0; y < HEIGHT; y += 8)
				finish_band(done + y * (WIDTH / 2), noisy, y, 8, HEIGHT);
			CHECK(abs(hdr.part[1].across - 23) < 2 && abs(hdr.part[1].down + 9) < 2 && abs(hdr.part[0].across + 15) < 2 && abs(hdr.part[0].down - 12) < 2, "moved by %d %d and %d %d\n", hdr.part[1].across, hdr.part[1].down, hdr.part[0].across, hdr.part[0].down);
			if (object) {
				for (int i = 0; i < WIDTH * HEIGHT; i++) {
					int x = i % WIDTH, y = i / WIDTH, d = abs(((unsigned char *)done)[i * 2 + 1] - ((unsigned char *)first)[i * 2 + 1]);

					ghost += x > 220 && x < 280 && y > 320 && y < 380 ? d / 3481. : 0;
				}
				printf("  something in only two of the photos is left with %.1f\n", ghost);
				CHECK(ghost < 10, "a ghost of %f\n", ghost);
			} else {
				before = squares(noisy, 1160, 1560, &noise0);
				after = squares(done, 1160, 1560, &noise1);
				printf("HDR %d stops: squares beyond white differ by %.1f, not %.1f;", range, after, before);
				CHECK(after > 3 * before + 1, "HDR %d shows nothing in white\n", range);
				before = mean(noisy, 40, 460, 40, 760);
				after = mean(done, 40, 460, 40, 760);
				squares(noisy, 40, 460, &noise0);
				squares(done, 40, 460, &noise1);
				middle = mean(done, 560, 1040, 40, 760) - mean(noisy, 560, 1040, 40, 760);
				printf(" dark %.1f became %.1f, its noise %.2f %.2f (more light alone: %.2f); middle %+.1f\n", before, after, noise0, noise1, noise0 * after / before, middle);
				{	/* the small copy: one point is 25 of the photo */
					static unsigned int small[WIDTH / 50 * (HEIGHT / 25)];
					double dark = 0;

					for (int i = 0; i < WIDTH / 50 * (HEIGHT / 25); i++)
						small[i] = noisy[i / (WIDTH / 50) * 25 * (WIDTH / 2) + i % (WIDTH / 50) * 25];
					small_finish((unsigned char *)small, WIDTH / 25, HEIGHT / 25);
					for (int i = 0; i < WIDTH / 50 * (HEIGHT / 25); i++)
						dark += i % (WIDTH / 50) < 8 ? (small[i] >> 24) / (8. * (HEIGHT / 25)) : 0;
					CHECK(fabs(dark - after) < 3 + after * .1, "HDR %d: the small copy has %f in the dark, not %f\n", range, dark, after);
				}
				CHECK(after > before * 1.3 && noise1 < noise0 * after / before * .75, "HDR %d: dark %f to %f\n", range, before, after);
				memcpy(first, done, sizeof(first));
				if (range == 4) {	/* 16:9 leaves lines out, above and below */
					const unsigned int *from = noisy + 40 * (WIDTH / 2);
					double differ = 0;

					munmap(finish_colours, 3 * DOWN * sizeof(*finish_colours));
					finish_picture(from, HEIGHT - 80);
					for (int y = 0; y < HEIGHT - 80; y += 8)
						finish_band(memcpy(done, from + y * (WIDTH / 2), WIDTH * 16), from, y, 8, HEIGHT - 80);	/* the last lines stay in "done" */
					for (int i = 0; i < WIDTH * 8; i++)
						differ += abs(((unsigned char *)done)[i * 2 + 1] - ((unsigned char *)first)[(i + WIDTH * (HEIGHT - 48)) * 2 + 1]) / (WIDTH * 8.);
					printf("  16:9 differs by %.2f\n", differ);
					CHECK(differ < 2, "HDR with 16:9 differs by %f\n", differ);
				}
			}
			munmap(finish_colours, 3 * DOWN * sizeof(*finish_colours));
		}
	/* The curve never falls: a point that gets more light than another is not darker, if the others show the same. */
	for (int range = 1; range <= 6; range++)
		for (int i = 0; i < 2; i++) {
			struct hdr_part *part = &hdr.part[i];
			double last = 0;

			hdr_begin(RANGE_HDR + range, bars);
			tone_make(&finish_tone, 0, 4 * STOP);
			part->steps = i ? -hdr.steps : hdr.steps;
			hdr_part_make(part, i);
			for (int light = 517; light < 6000; light += 20) {
				double own = exact(1, light - 517), other = exact(1, light - 517 + part->steps), much = part->much[(int)own] / 256., now = own * (1 - much) + other * much;

				CHECK(now > last - 1, "HDR %d, part %d: %f after %f\n", range, i, now, last);
				last = now;
			}
		}
	hdr_end();
}

/* All that picture_jpeg() does with a photo, or with three. photos: the normal one, the brighter, the darker */
static void finish_photo(unsigned int *to, unsigned int (*photos)[WIDTH / 2 * HEIGHT], struct finish how, int range)
{
	const unsigned int bars[LIVE_BARS] = { 0 };

	hdr_begin(range, bars);
	for (hdr.left = hdr.steps ? 2 : 0; hdr.left >= 0; hdr.left--) {
		hdr_exposure((struct exposure){ stops(20000), 2 * STOP, 4 * STOP }, stops(250));
		finish_set(hdr_finish(how));
		if (hdr.left)
			hdr_keep(photos[hdr.left]);
	}
	hdr.left = 0;
	finish_picture(photos[0], HEIGHT);
	for (int y = 0; y < HEIGHT; y += 8) {
		unbend_lines(to + y * (WIDTH / 2), photos[0], y, 8, HEIGHT);
		finish_band(to + y * (WIDTH / 2), photos[0], y, 8, HEIGHT);
	}
	if (how.grain || how.lift || hdr.steps)
		munmap(finish_colours, 3 * DOWN * sizeof(*finish_colours));
	hdr_end();
}

/* A bent picture that gets straight on the way (unbend.h) is the same as one that was straight before. */
static void bent(void)
{
	static unsigned int photos[3][WIDTH / 2 * HEIGHT], straight[3][WIDTH / 2 * HEIGHT], one[WIDTH / 2 * HEIGHT], two[WIDTH / 2 * HEIGHT];
	static const struct { const char *name; struct finish how; int range; } ways[] = { { "nothing", { 0 }, 0 }, { "light", { .light = STOP }, 0 }, { "grain 1", { .grain = 1 }, 0 }, { "grain 3", { .grain = 3 }, 0 }, { "DRO", { .lift = 800 }, 0 },
		{ "DRO and grain", { .grain = 2, .lift = 500 }, 0 }, { "HDR", { 0 }, RANGE_HDR + 4 } };

	for (int i = 0; i < 3; i++) {
		take(i == 1 ? 2 * STOP : i ? -2 * STOP : 0, 0, 0, 2, 0);
		for (int k = 0; k < WIDTH / 2 * HEIGHT; k++)	/* colours, too, with borders that have to stay where they are */
			if ((k % (WIDTH / 2) / 40 + k / (WIDTH / 2) / 40) & 1)
				noisy[k] = (noisy[k] & 0xff00ff00) | 0x00b0005a;
		memcpy(photos[i], noisy, sizeof(noisy));
		unbend = BEND_ALL;
		for (int y = 0; y < HEIGHT; y += 8)
			unbend_lines(straight[i] + y * (WIDTH / 2), photos[i], y, 8, HEIGHT);
	}
	CHECK(memcmp(photos, straight, sizeof(photos)), "nothing was bent\n");
	for (unsigned int k = 0; k < sizeof(ways) / sizeof(*ways); k++) {
		double differ = 0;
		int most = 0, far = 0;

		unbend = BEND_ALL;
		finish_photo(one, photos, ways[k].how, ways[k].range);
		unbend = 0;
		finish_photo(two, straight, ways[k].how, ways[k].range);
		for (int i = 0; i < WIDTH * HEIGHT * 2; i++) {
			int d = abs(((unsigned char *)one)[i] - ((unsigned char *)two)[i]);

			differ += d / (WIDTH * HEIGHT * 2.);
			most = d > most ? d : most;
			far += d > 8;
		}
		printf("bent, %s: differs by %.3f, at most %d, %d points by more than 8\n", ways[k].name, differ, most, far);
		CHECK(k < 2 ? !most : ways[k].range ? differ < .3 && far < WIDTH * HEIGHT / 1000 : most < 9, "bent, %s: differs by %f, %d points by more than 8\n", ways[k].name, differ, far);
	}
}

int main(void)
{
	tones();
	noises();
	ranges();
	hdrs();
	bent();
	printf("%s: %d errors\n", bad ? "BAD" : "good", bad);
	return !!bad;
}
