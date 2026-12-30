/*
 * Tests the cosine transform and the rounding in mainline/initramfs/jpeg.h on a PC: gcc -O2 -Wall -Wno-unused -o build/jpeg_test tools/jpeg_test.c -lm && build/jpeg_test
 * Built for the camera's processor, whose instructions jpeg.h uses, it has to print the same line (tools/style_test.sh shows how to build for it).
 *
 * The blocks are noise, and for each value of the transform the two that make it as large and as small as it can be. No sum in jpeg_eight may need more than 16 bits then, or the result would be far off.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../mainline/initramfs/jpeg.h"

static double cosine[8][8], worst, sum;
static unsigned int seen, bad, hash;

static void look(const unsigned char *a, const unsigned char *b)
{
	unsigned int t[64];

	for (int i = 0; i < 64; i++)
		t[i] = 2 * a[i] | 2 * b[i] << 16;
	for (int i = 0; i < 8; i++)
		jpeg_eight(t + i, 8, i & 1);
	for (int i = 0; i < 8; i++)
		jpeg_eight(t + i * 8, 1, i & 1);
	for (int v = 0; v < 8; v++)
		for (int u = 0; u < 8; u++)
			for (int second = 0; second < 2; second++) {
				double exact = 0, factor = 16 * (v ? cos(v * M_PI / 16) * sqrt(2) : 1) * (u ? cos(u * M_PI / 16) * sqrt(2) : 1), off;

				for (int i = 0; i < 64; i++)
					exact += (second ? b : a)[i] * cosine[v][i >> 3] * cosine[u][i & 7];
				off = fabs((short)(t[v * 8 + u] >> 16 * second) / factor - exact);
				worst = off > worst ? off : worst;
				sum += off * off;
				seen++;
				bad += off > 3;
			}
	for (int i = 0; i < 64; i++)
		hash = (hash ^ t[i]) * 16777619;
}

int main(void)
{
	static struct jpeg j;
	unsigned char a[64], b[64];
	unsigned int off = 0, tried = 0;

	for (int k = 0; k < 8; k++)
		for (int x = 0; x < 8; x++)
			cosine[k][x] = cos((2 * x + 1) * k * M_PI / 16) * (k ? .5 : sqrt(.125));
	for (int k = 0; k < 64; k++) {
		for (int i = 0; i < 64; i++)
			b[i] = 255 - (a[i] = cosine[k >> 3][i >> 3] * cosine[k & 7][i & 7] > 0 ? 255 : 0);
		look(a, b);
	}
	srand(1);
	for (unsigned int n = 0, r = 1; n < 20000; n++) {
		for (int i = 0; i < 64; i++) {
			r = r * 1103515245 + 12345;
			a[i] = r >> 16;
			b[i] = n & 1 ? r >> 24 : r >> 31 ? 255 : 0;
		}
		look(a, b);
	}
	/* Every value within the bound has to be rounded to 0, the rest to the nearest or, near the middle, to the next one. */
	for (int quality = 1; quality <= 100; quality += 11) {
		jpeg_tables(&j, quality);
		for (int c = 0; c < 2; c++)
			for (int i = 0; i < 64; i++)
				for (int w = -32768; w < 32768; w += 7) {
					int k = jpeg_order[i], n = low_times(j.inverse[c][i], w & 0xffff, 1 << 13) >> 14;
					double exact = w / (16. * j.quant[c][k]) / (k >> 3 ? cos((k >> 3) * M_PI / 16) * sqrt(2) : 1) / (k & 7 ? cos((k & 7) * M_PI / 16) * sqrt(2) : 1);

					off += fabs(exact - n) > .501 + fabs(exact) / 65536 || (n && !over2(add2(PAIR(w & 0xffff, w), j.bound[c][i].once), j.bound[c][i].twice));
					tried++;
				}
	}
	printf("%s: transform: %u values, %u bad, at most %.2f off, %.3f on average, all together %08x; rounding: %u values, %u bad\n", bad || off ? "BAD" : "good", seen, bad, worst, sqrt(sum / seen), hash, tried, off);
	return bad || off;
}
