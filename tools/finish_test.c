/* Checks what happens to a developed photo before it becomes a file (mainline/initramfs/tone.h, finish.h) with made up pictures. gcc -O2 -o finish_test finish_test.c -lm */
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
#include "../mainline/initramfs/finish.h"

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

static void tones(void)
{
	static struct tone t;
	double worst = 0;

	for (int steps = -3 * STOP; steps <= 7 * STOP; steps += 48) {
		tone_make(&t, steps);
		for (int i = 1; i <= 4080; i++) {
			double off = fabs(t.bright[i] - exact(i / 16., steps));

			CHECK(t.bright[i] >= t.bright[i - 1], "%d steps: darker at %d\n", steps, i);
			if (!(i & 15))	/* between whole values it is a straight line */
				worst = off > worst ? off : worst;
		}
		CHECK(!t.bright[0] && (steps < 0 || t.bright[4080] == 255), "%d steps: black %d, white %d\n", steps, t.bright[0], t.bright[4080]);
	}
	CHECK(worst < 1.2, "a tone is off by %f\n", worst);
	tone_make(&t, 0);
	for (unsigned int k = 0, w = 1; k < 100000; k++, w = w * 1664525 + 1013904223) {
		unsigned int same = w;

		tone_words(&same, 1, &t);
		CHECK(same == w, "no more light, but %08x became %08x\n", w, same);
	}
	tone_make(&t, 4 * STOP);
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
		CHECK(fabs(bright - 202) < 1, "level %d changes the bright part\n", level);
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

int main(void)
{
	tones();
	noises();
	ranges();
	printf("%s: %d errors\n", bad ? "BAD" : "good", bad);
	return !!bad;
}
