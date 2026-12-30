/*
 * Tests the movie encoder (mainline/initramfs/h264.h) on a PC: pictures that are hard for it go through it, ffmpeg decodes them, and every one must come back and look like the original.
 * gcc -O2 -Wall -fsanitize=address,undefined -o build/h264_test tools/h264_test.c -lm && build/h264_test
 * With the names of a file and its width, height and fineness it encodes that (U Y V Y without gaps) and prints the sizes: build/h264_test IN.uyvy 640 360 22 OUT.h264
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../mainline/initramfs/h264.h"

enum { ROOM = 40 << 10 };	/* for a line of blocks, as in android/camera/film.h */
static unsigned char out[1 << 22], small[ROOM];

static unsigned int picture(struct h264 *h, const unsigned char *p, FILE *f)
{
	unsigned int size = 0;

	for (unsigned int r = 0; r < h->down; r++) {
		unsigned int n = h264_row(h, p, r, out, ROOM);

		if (!n) {
			printf("BAD  no room\n");
			exit(1);
		}
		fwrite(out, 1, n, f);
		size += n;
	}
	return size;
}

static unsigned int noise(void)
{
	static unsigned int r = 1;

	r ^= r << 13; r ^= r >> 17; r ^= r << 5;
	return r;
}

/* What is in the pictures: 0 soft, 1 noise, 2 white noise of only the darkest and brightest, 3 black, 4 white, 5 a chess board of points */
static void draw(unsigned char *p, int w, int h, int what, int at)
{
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++, p += 2) {
			unsigned int n = noise();

			p[0] = what == 0 ? 128 + (int)(90 * sin((x / 2 + at * 3) / 37. + (x & 1))) : what == 1 ? 100 + (n >> 8 & 63) : what == 2 ? (n >> 8 & 1) * 255 : what == 3 ? 0 : what == 4 ? 255 : (y >> 1 & 1) * 255;
			p[1] = what == 0 ? 128 + (int)(120 * sin((x + at * 5) / 23.) * cos(y / 17.)) : what == 1 ? 64 + (n & 127) : what == 2 ? (n & 1) * 255 : what == 3 ? 0 : what == 4 ? 255 : ((x ^ y) & 1) * 255;
		}
}

/* Encodes some pictures and decodes them. Returns the worst likeness of one, in dB (PSNR of all points and colours together), or -1 if ffmpeg complains or the number is wrong. */
static double there_and_back(int w, int h, int what, int fine, int pictures)
{
	struct h264 e;
	FILE *f = fopen("build/h264_test.h264", "wb"), *back;
	unsigned char *p = malloc(w * h * 2 * pictures), *b = malloc(w * h * 3 / 2);
	unsigned int first;
	char command[300];
	double worst = 99;
	int n = 0;

	h264_start(&e, w, h, 1, H264_FINEST);
	e.fine = fine;
	fwrite(out, 1, h264_head(&e, out, 200, 25, &first), f);
	for (int i = 0; i < pictures; i++, e.number++) {
		draw(p + w * h * 2 * i, w, h, what, i);
		picture(&e, p + w * h * 2 * i, f);
	}
	fclose(f);
	snprintf(command, sizeof(command), "ffmpeg -loglevel error -y -err_detect explode -i build/h264_test.h264 -fps_mode passthrough -f rawvideo -pix_fmt yuvj420p build/h264_test.yuv 2> build/h264_test.err");
	if (system(command))
		n = -1;
	f = fopen("build/h264_test.err", "r");
	if (!f || fgetc(f) != EOF)
		n = -1;
	fclose(f);
	back = fopen("build/h264_test.yuv", "rb");
	for (; n >= 0 && back && fread(b, w * h * 3 / 2, 1, back) == 1 && n < pictures; n++) {
		const unsigned char *o = p + w * h * 2 * n;
		double sum = 0, likeness;

		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				double d = b[y * w + x] - o[(y * w + x) * 2 + 1];

				sum += d * d;
			}
		for (int y = 0; y < h / 2; y++)
			for (int x = 0; x < w; x++) {
				const unsigned char *q = o + y * 2 * w * 2 + x * 2;
				double d = b[w * h + (x & 1) * (w * h / 4) + y * (w / 2) + x / 2] - ((q[0] + q[w * 2]) >> 1);

				sum += d * d;
			}
		likeness = sum ? 10 * log10(255. * 255 * w * h * 1.5 / sum) : 99;
		if (likeness < worst)
			worst = likeness;
	}
	if (back)
		fclose(back);
	free(p);
	free(b);
	return n == pictures ? worst : -1;
}

int main(int argc, char **argv)
{
	/* The likeness is a little below what this encoder reached when it was right. If it predicts from another picture than the decoder, the error grows along each line and it falls far below. */
	static const struct { int w, h, what, fine; double least; } cases[] = {
		{ 640, 360, 0, 14, 50 }, { 640, 360, 0, 22, 45 }, { 640, 360, 0, 30, 38.5 }, { 640, 360, 0, 44, 30 }, { 640, 360, 1, 14, 46 }, { 640, 360, 1, 22, 38.5 }, { 640, 360, 1, 31, 30 }, { 640, 360, 1, 40, 22 },
		{ 640, 360, 2, 14, 46 }, { 640, 360, 2, 44, 18 }, { 640, 360, 3, 20, 98 }, { 640, 360, 4, 20, 98 }, { 640, 360, 5, 14, 65 }, { 640, 360, 5, 36, 32 }, { 16, 16, 1, 16, 44 }, { 48, 34, 0, 18, 47 }, { 1024, 576, 1, 26, 34.5 },
	};
	int bad = 0;

	if (argc > 5) {
		int w = atoi(argv[2]), h = atoi(argv[3]), n = 0;
		unsigned char *p = malloc(w * h * 2);
		unsigned long total = 0;
		unsigned int first;
		struct h264 e;
		FILE *from = fopen(argv[1], "rb"), *to = fopen(argv[5], "wb");

		if (!from || !to)
			return 2;
		h264_start(&e, w, h, 1, H264_FINEST);
		e.fine = atoi(argv[4]);
		fwrite(out, 1, h264_head(&e, out, 200, 25, &first), to);
		for (; fread(p, w * h * 2, 1, from) == 1; n++, e.number++)
			total += picture(&e, p, to);
		fclose(from);
		fclose(to);
		free(p);
		return !printf("%d pictures, %lu bytes each\n", n, total / (n ? n : 1));
	}
	for (unsigned int i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		double got = there_and_back(cases[i].w, cases[i].h, cases[i].what, cases[i].fine, 3);

		printf("%s %dx%d picture %d fine %d: %.1f dB, wanted %.1f\n", got >= cases[i].least ? "good" : "BAD ", cases[i].w, cases[i].h, cases[i].what, cases[i].fine, got, cases[i].least);
		bad += !(got >= cases[i].least);
	}

	/* The size of a movie: soft pictures reach the finest allowed, noise stays near what was asked, and a line without room says so and writes nothing behind its end. */
	for (int what = 0; what < 2; what++) {
		static unsigned char p[640 * 360 * 2];
		struct h264 e;
		FILE *f = fopen("/dev/null", "wb");
		unsigned int size = 0;
		int good;

		h264_start(&e, 640, 360, 50000, 18);
		for (int i = 0; i < 60; i++) {
			unsigned int n;

			draw(p, 640, 360, what, i);
			h264_rate(&e, n = picture(&e, p, f));
			if (i >= 30)
				size += n;
		}
		size /= 30;
		good = what ? size > 42000 && size < 58000 : e.fine < 20 && size < 50000;
		printf("%s 50000 bytes wanted, picture %d: %u bytes, fine %d\n", good ? "good" : "BAD ", what, size, e.fine);
		bad += !good;
		fclose(f);
		if (what) {
			small[1000] = 77;
			good = !h264_row(&e, p, 3, small, 1000) && small[1000] == 77;
			printf("%s a line without room\n", good ? "good" : "BAD ");
			bad += !good;
		}
	}
	printf(bad ? "%d BAD\n" : "all good\n", bad);
	return !!bad;
}
