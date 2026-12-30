/*
 * Tests mainline/initramfs/dng.h on a PC, with raw pictures that it packs itself, as the camera's hardware does it. Written from the description at the top of dng.h, not from its code.
 * dng_test             random pictures: every pixel has to come back as it was packed. Prints how often each mode and size was used.
 * dng_test OUT.dng [RAW]   a colour chart: 6 rows of 8 fields, the first row grey. Also the photo for the emulated machine. Prints the linear sRGB values of the fields. RAW: the same as it is in the camera's memory.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#define CORES		4
#ifndef RAW_ACROSS
#define RAW_ACROSS	3	/* LibRaw 0.22 reads pictures of exactly two tiles in another way */
#define RAW_LINES	1024
#define RAW_WIDE	2232
#define RAW_HIGH	1000
#define RAW_STRIDE	(3 * 376 + 16)
#endif
static void copy_lines(unsigned int *to, const volatile unsigned int *from, unsigned int bytes) { memcpy(to, (const void *)from, bytes); }
#include "../mainline/initramfs/dng.h"

enum { W = RAW_ACROSS * RAW_TILE, H = RAW_LINES };
static unsigned char raw[H * RAW_STRIDE + 64];
static short wanted[H][W], real[H][W];	/* the picture, and what is left of it after packing */
static unsigned int used[10], sizes[9];

/* Where the guess comes from: lines up, columns to the right. First red and blue, then green. */
static const struct { int n, at[4][2]; } from[9][2] = {
	{ { 1, { { 0, -2 } } }, { 2, { { 1, -1 }, { 1, 1 } } } },
	{ { 4, { { 2, -4 }, { 2, -2 }, { 2, 0 }, { 2, 2 } } }, { 4, { { 1, -3 }, { 1, -1 }, { 1, 1 }, { 1, 3 } } } },
	{ { 1, { { 2, 2 } } }, { 1, { { 1, 1 } } } },
	{ { 2, { { 2, 0 }, { 2, 2 } } }, { 1, { { 1, 1 } } } },
	{ { 1, { { 2, 0 } } }, { 2, { { 1, -1 }, { 1, 1 } } } },
	{ { 2, { { 2, -2 }, { 2, 0 } } }, { 1, { { 1, -1 } } } },
	{ { 1, { { 2, -2 } } }, { 1, { { 1, -1 } } } },
	{ { 1, { { 2, -4 } } }, { 2, { { 1, -3 }, { 1, -1 } } } },
	{ { 1, { { 0, -2 } } }, { 1, { { 0, -2 } } } },
};

static int old(int y, int x) { return y < 0 ? 512 : real[y][x]; }

/* left: the pixel two to the left, as far as the size matters */
static int guess(int mode, int y, int u, int j, const short *line)
{
	int green = (y + j) & 1, n = from[mode][green].n, sum = 0;

	if (mode == 7 && green && !(j & 2))
		return old(y - 1, u * 16 + (j ? j - 1 : 1));
	for (int i = 0; i < n; i++) {
		int up = from[mode][green].at[i][0], x = j + from[mode][green].at[i][1];

		if (!up && x >= 0)
			return line[x];
		if (!up)
			return green ? old(y - 1, u * 16 + (j ? 0 : 1)) : old(y - 2, u * 16 + j);
		x = x > 15 ? x - 4 : x < 0 ? mode == 1 ? x + 8 : x & 1 : x;
		sum += old(y - up, u * 16 + x);
	}
	return n == 4 ? (sum + 2) / 4 : sum / n;
}

static void put(unsigned long long *w, int *at, unsigned int v, int n)
{
	while (n--)
		*w |= (unsigned long long)(v >> n & 1) << (63 - (*at)++);
}

static int code_bits(int d) { int v = d > 0 ? 2 * d + 1 : -2 * d, n = 0; while (v >> (n + 1)) n++; return 2 * n + 1; }

static void unit(int y, int u, unsigned char *size, unsigned char *mode, int plain)
{
	static const int order[16] = { 0, 15, 1, 14, 2, 13, 3, 12, 4, 11, 5, 10, 6, 9, 7, 8 };
	const short *x = wanted[y] + u * 16;
	short *to = real[y] + u * 16;
	unsigned long long w = 0;
	int at = 0, best = 1000, s, m = 0, d[16], left, dither, known[16] = { 0 };

	for (s = 0; s < 9 && best == 1000 && !plain; s++)
		for (int k = 0, bits; k < 9; k++) {
			bits = 1 + (s == *size ? 1 : 4) + (k == *mode ? 1 : 4);
			for (int j = 0; j < 16; j++)
				bits += code_bits((x[j] >> s) - (guess(k, y, u, j, x) >> s));
			if (bits <= 64 && bits < best) {
				best = bits;
				m = k;
			}
		}
	if (best == 1000) {
		put(&w, &at, 0, 1);
		for (int j = 0; j < 16; j++) {
			int n = j == 8 ? 3 : 4, v = x[j] >> (10 - n);

			put(&w, &at, v, n);
			to[j] = (v << (10 - n)) + (j == 8 ? 64 : 32) - (j < 2 || v % 2);
		}
		used[9]++;
		memcpy(raw + y * RAW_STRIDE + u * 8, &w, 8);
		return;
	}
	s--;
	put(&w, &at, 1, 1);
	if (s == *size) put(&w, &at, 1, 1); else put(&w, &at, s - (s > *size), 4);
	if (m == *mode) put(&w, &at, 1, 1); else put(&w, &at, m - (m > *mode), 4);
	*size = s;
	*mode = m;
	used[m]++;
	sizes[s]++;
	for (int j = 0; j < 16; j++) {
		int bits, v;

		d[j] = (x[j] >> s) - (guess(m, y, u, j, x) >> s);
		v = d[j] > 0 ? 2 * d[j] + 1 : -2 * d[j];
		v += !d[j];
		bits = code_bits(d[j]);
		put(&w, &at, v, bits);
	}
	left = 64 - at;
	dither = left / 2 % 2;
	for (int b = s - 1; b >= 0; b--)
		for (int k = 0; k < 16 && at < 64; k++) {
			put(&w, &at, x[order[k]] >> b & 1, 1);
			known[order[k]]++;
		}
	for (int j = 0; j < 16; j++) {
		int open = s - known[j], half = open ? 1 << (open - 1) : 0;

		to[j] = (x[j] >> open << open) + half - (half && (d[j] > 0 || (!d[j] && dither)));
	}
	memcpy(raw + y * RAW_STRIDE + u * 8, &w, 8);
}

static void pack(int plain)
{
	static unsigned char size[W / 16], mode[W / 16];

	memset(size, 0, sizeof(size));
	memset(mode, 0, sizeof(mode));
	for (int y = 0; y < H; y++)
		for (int u = 0; u < W / 16; u++)
			unit(y, u, size + u, mode + u, plain && rand() % plain == 0);
}

static int check(const char *what)
{
	static struct raw_column c;
	static unsigned int line[RAW_UNITS * 2];
	int bad = 0;

	for (int n = 0; n < RAW_ACROSS; n++) {
		raw_begin(&c);
		for (int y = 0; y < H; y++) {
			memcpy(line, raw + y * RAW_STRIDE + n * RAW_UNITS * 8, sizeof(line));
			raw_line(&c, line, y);
			for (int x = 0; x < RAW_TILE; x++) {
				int got = c.line[y % 3][x / 16][4 + x % 16], want = real[y][n * RAW_TILE + x];

				if (got != want && !bad++)
					printf("line %d column %d: %d, not %d\n", y, n * RAW_TILE + x, got, want);
			}
		}
	}
	printf("%s: %d of %d pixels wrong\n", what, bad, W * H);
	return bad;
}

/* A field's colour, linear sRGB in thousandths. Fields: 8 in a row, 6 rows. */
static void field(int n, int *rgb)
{
	static const int bars[8][3] = { { 1, 1, 1 }, { 1, 1, 0 }, { 0, 1, 1 }, { 0, 1, 0 }, { 1, 0, 1 }, { 1, 0, 0 }, { 0, 0, 1 }, { 1, 1, 1 } };
	int bright = n < 8 ? (n + 1) * (n + 1) * 1000 / 64 : 900 >> (n / 8 - 1);

	for (int i = 0; i < 3; i++)
		rgb[i] = n < 8 || bars[n % 8][i] ? bright : bright / 5;
}

static int number_of(double linear)	/* the picture's number for 14 bits with 512 for black */
{
	int v = 0;

	while (v < 1023 && raw_linear(v + 1) <= linear)
		v++;
	return v;
}

/* In four parts, as picture_jpeg() in still.h makes it */
static unsigned int chart_jpeg(unsigned char *out, unsigned int room, int width, int height, const struct exif *e)
{
	unsigned char *p = malloc(width * height * 2);
	static struct jpeg j;

	for (int y = 0; y < height; y++)
		for (int x = 0; x < width; x++) {
			int c[3], v[3], light;

			field(y * 6 / height * 8 + x / 2 * 2 * 8 / width, c);
			for (int i = 0; i < 3; i++) {	/* a gamma of 2 will do */
				for (v[i] = 0; v[i] < 255 && v[i] * v[i] * 1000 < c[i] * 255 * 255; v[i]++);
			}
			light = (77 * v[0] + 150 * v[1] + 29 * v[2]) >> 8;
			p[(y * width + x) * 2 + 1] = light;
			p[(y * width + x) * 2] = x & 1 ? 128 + (v[0] - light) * 183 / 256 : 128 + (v[2] - light) * 144 / 256;
		}
	j = (struct jpeg){ .out = out, .room = room };
	jpeg_head(&j, width, height, 90, e, width / 16 * (height / 4 / 8));
	for (int n = 0; n < 4; n++) {
		int last[3] = { 0 };

		jpeg_lines(&j, p + n * (height / 4) * width * 2, width, height / 4, last);
		jpeg_end(&j, n < 3 ? 0xffd0 + n : 0xffd9);
	}
	free(p);
	return j.size > room ? 0 : j.size;
}

static int chart(const char *path, const char *as_packed)
{
	static const double xyz[3][3] = { { .4124564, .3575761, .1804375 }, { .2126729, .7151522, .0721750 }, { .0193339, .1191920, .9503041 } }, camera[3][3] = { { .5991, -.1456, -.0455 }, { -.4764, 1.2135, .2980 }, { -.0707, .1425, .6701 } };
	static unsigned char small[60000], preview[1 << 20];
	struct exif with;
	struct exif e;

	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			int n, rgb[3], colour = (y & 1) + (x & 1);	/* red, green, blue */
			double v = 0;

			n = y * 6 / H * 8 + x * 8 / W;
			field(n, rgb);
			for (int i = 0; i < 3; i++)
				for (int k = 0; k < 3; k++)
					v += camera[colour][i] * xyz[i][k] * rgb[k] / 1000;
			wanted[y][x] = number_of(512 + v * .9 * (16352 - 512) / 1.0852);	/* white has 1.0852 in green */
		}
	for (int n = 0; n < 48; n++) {
		int rgb[3];

		field(n, rgb);
		printf("%d %d %d\n", rgb[0], rgb[1], rgb[2]);
	}
	pack(0);
	if (as_packed) {
		int fd = open(as_packed, O_WRONLY | O_CREAT | O_TRUNC, 0644);

		if (write(fd, raw, H * RAW_STRIDE) != H * RAW_STRIDE || close(fd))
			return 1;
	}
	exif_make(&e, 1798500000, &(struct facts){ .us = 20000, .iso = 400, .aperture = 560, .focal = 350, .program = 3, .brighter = -2, .metering = 5, .flash = 16, .lens = "test lens" });
	with = e;
	exif_small(&with, small, chart_jpeg(small, sizeof(small), 240, 160, 0));
	return !dng_write(path, (const unsigned int *)raw, &e, (struct white){ 742, 345 }, 0, RAW_HIGH * 27 / 32, preview, chart_jpeg(preview, sizeof(preview), 960, 640, &with));
}

int main(int argc, char **argv)
{
	int bad = 0;

	if (argc > 1)
		return chart(argv[1], argc > 2 ? argv[2] : 0);
	srand(1);
	for (int kind = 0; kind < 4; kind++) {	/* noise of all strengths on ramps and edges, then with many units that are not guessed */
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				int noise = 1 << (x / 188 + kind) % 11, v = 200 + (x * (y / 128) / 4 + y * 2) % 900 + ((x / 37 + y / 23) & 1) * 60 * kind + ((x + y) & 1) * 80 + rand() % noise - noise / 2;

				wanted[y][x] = v < 0 ? 0 : v > 1023 ? 1023 : v;
			}
		pack(kind == 3 ? 50 : 0);
		bad += check(kind == 3 ? "with plain units" : "random picture");
	}
	printf("modes 0 to 8 and plain:");
	for (int i = 0; i < 10; i++)
		printf(" %u", used[i]);
	printf("\nsizes 0 to 8:");
	for (int i = 0; i < 9; i++)
		printf(" %u", sizes[i]);
	printf("\n");
	return !!bad;
}
