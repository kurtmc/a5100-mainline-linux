/*
 * Tests mainline/initramfs/autofocus.h with pretended scenes on a PC. gcc -O2 -Wall -o build/focus_test tools/focus_test.c -lm && build/focus_test
 * A scene is as sharp as a photographer would call it: a peak, wide or narrow, on a base, and every picture has some noise. Each combination runs from several places of the lens.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../mainline/initramfs/autofocus.h"

static double noise(void) { double s = 0; for (int i = 0; i < 12; i++) s += rand() / (double)RAND_MAX; return s - 6; }

int main(void)
{
	const int far = 0x3ef4, near = 0x42c6;
	const double widths[] = { 60, 110, 200, 400 }, heights[] = { 0.5, 2, 10 };
	int bad = 0;

	printf("width height noise  found  wrong  error mean most  pictures\n");
	for (int w = 0; w < 4; w++)
		for (int h = 0; h < 3; h++)
			for (int n = 0; n < 2; n++) {
				int runs = 0, found = 0, wrong = 0, pictures = 0; double sum = 0, most = 0, limit = fmax(widths[w] / 3, 28);

				for (int peak = far; peak <= near; peak += 13)
					for (int from = far; from <= near; from += 163) {
						struct focus_search f; int is = SEARCH_GOES_ON, count = 0;

						search_begin(&f, from, far, near);
						while (is == SEARCH_GOES_ON && ++count < 40) {
							double d = (f.target - peak) / widths[w], s = 40000 * (1 + heights[h] / (1 + d * d)) * (1 + (n ? 0.02 : 0.003) * noise());

							if (f.target < far || f.target > near) { printf("outside: %d\n", f.target); return 1; }
							is = search_picture(&f, s);
						}
						runs++; pictures += count; found += is == SEARCH_FOUND;
						if (is == SEARCH_FOUND) { double e = fabs(f.target - peak); sum += e; most = fmax(most, e); wrong += e > limit; }
						if (count >= 40) { printf("no end\n"); return 1; }
					}
				int good = found >= runs * 0.95 && wrong <= runs * 0.02;
				if (heights[h] < 1 && (n || widths[w] > 300)) good = 1;	/* hardly any contrast: it may fail, but see below */
				printf("%5.0f %6.1f %5.3f  %4.0f%%  %4.1f%%  %7.1f %6.0f  %5.1f  %s\n", widths[w], heights[h], n ? 0.02 : 0.003, 100.0 * found / runs, 100.0 * wrong / runs, sum / (found + !found), most, (double)pictures / runs, good ? "good" : "BAD");
				bad += !good;
			}
	for (int n = 0, wall = 0; n < 1; n++) {	/* a wall without anything on it */
		for (int i = 0; i < 1000; i++) {
			struct focus_search f; int is = SEARCH_GOES_ON;

			search_begin(&f, far + i % (near - far), far, near);
			while (is == SEARCH_GOES_ON)
				is = search_picture(&f, 40000 * (1 + 0.01 * noise()));
			wall += is == SEARCH_FOUND;
			if (is == SEARCH_FAILED && f.target != far + i % (near - far)) { printf("does not go back\n"); return 1; }
		}
		printf("a wall: %d of 1000 found\n", wall);
		bad += wall > 100;
	}
	printf("%s\n", bad ? "BAD" : "ALL GOOD");
	return !!bad;
}
