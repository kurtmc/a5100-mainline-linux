/* Checks what happens to a developed photo before it becomes a file (mainline/initramfs/tone.h, finish.h) with made up pictures. gcc -O2 -o finish_test finish_test.c -lm */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../mainline/initramfs/tone.h"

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

int main(void)
{
	tones();
	printf("%s: %d errors\n", bad ? "BAD" : "good", bad);
	return !!bad;
}
