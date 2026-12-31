/*
 * Tests the picture for Auto Review (mainline/initramfs/review.h) on a PC, with a developed picture of coloured fields. In the project's folder:
 * gcc -O2 -Wall -Wno-unused -Wno-int-to-pointer-cast -o build/review_test tools/review_test.c && build/review_test
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MEM	"memory"	/* the camera's memory from address 0 on. Only the place of the picture takes room on the disk */
#define PRETEND	1
#define SIMULATE
#define REVIEW_FOLDER "."
static int sim_play(const unsigned int *op, unsigned int count) { return 0; }
static void sim_op_write(unsigned int what, unsigned int kind, unsigned int at, unsigned int value, unsigned int left) { }
static int sim_op_true(unsigned int what, unsigned int at, unsigned int value, int set) { return 1; }
static void queue_nice(int process, int nice) { }
static unsigned int ticks(void) { return 0; }
static void stop(const char *why, unsigned int a, unsigned int b) { printf("STOP: %s %x %x\n", why, a, b); exit(1); }
static unsigned int now_us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000u + t.tv_nsec / 1000;
}
#include "../mainline/initramfs/light.h"
#include "../mainline/android/camera/decide.h"
#include "../mainline/initramfs/exif.h"
#include "../mainline/initramfs/jpeg.h"
#include "../mainline/initramfs/still.h"
#include "../mainline/initramfs/review.h"

static int failed;
static void check(int good, const char *what, int a, int b) { if (!good && failed++ < 20) printf("WRONG: %s: %d, %d\n", what, a, b); }

/* The field at this place of the picture: 12 x 8 of them, Y U V */
static void field(unsigned int x, unsigned int y, int *is)
{
	unsigned int n = y / 500 * 12 + x / 500;

	is[0] = 20 + n * 53 % 216;
	is[1] = 128 + (int)(n * 37 % 101) - 50;
	is[2] = 128 + (int)(n * 71 % 101) - 50;
}

static int within(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static unsigned int shown[REVIEW_WIDTH * REVIEW_HEIGHT];
static int look(volatile struct live_shared *s, const struct live_wish *w)
{
	unsigned int before = s->shown;
	int fd;

	s->photo_wanted++;
	review_show(s, s->photo_wanted, w);
	if (s->shown == before)
		return 0;
	fd = open("review", O_RDONLY);
	check(read(fd, shown, sizeof(shown)) == sizeof(shown), "the size of the file", 0, 0);
	close(fd);
	return 1;
}

/* All fields, with the lines from "first" to "last", each in its middle and near its edges */
static void compare(int first, int last, const struct style *look, int lighter)
{
	for (int y = 0; y < REVIEW_HEIGHT; y++)
		for (int x = 0; x < REVIEW_WIDTH; x++) {
			unsigned int is = shown[y * REVIEW_WIDTH + x], line[2];
			int at_x = x % 45, at_y = y % 45, c[3], red, green, blue;

			if (y < first || y >= last) {
				check(is == 0xff000000, "it is not black beside the photo", x, y);
				continue;
			}
			if (at_x < 1 || at_x > 43 || at_y < 1 || at_y > 43)	/* the edge itself has a bit of both */
				continue;
			field(x / 45 * 500, y / 45 * 500, c);
			line[0] = line[1] = c[1] | c[0] << 8 | c[2] << 16 | c[0] << 24;
			if (lighter)
				tone_words(line, 1, &finish_tone);
			if (look)
				style_line(look, line, line, 0, 0, 2, 0, REVIEW_HEIGHT);
			c[0] = line[0] >> 8 & 255; c[1] = line[0] & 255; c[2] = line[0] >> 16 & 255;
			red = within(c[0] + (int)(1.402 * (c[2] - 128) + 1000.5) - 1000);
			green = within(c[0] - (int)(0.344 * (c[1] - 128) + 0.714 * (c[2] - 128) + 1000.5) + 1000);
			blue = within(c[0] + (int)(1.772 * (c[1] - 128) + 1000.5) - 1000);
			check(abs((int)(is & 255) - red) < 3 && abs((int)(is >> 8 & 255) - green) < 3 && abs((int)(is >> 16 & 255) - blue) < 3 && is >> 24 == 255, "colour", x + y * 1000, is);
		}
}

int main(void)
{
	static struct live_shared shared;
	struct live_wish w = { 0 };
	struct style style;
	unsigned int *p;
	int fd;

	mkdir("build/review", 0755);
	if (chdir("build/review"))
		return 1;
	fd = open(MEM, O_RDWR | O_CREAT, 0644);
	if (ftruncate(fd, (off_t)PICTURE + PICTURE_SIZE + 4096))
		return 1;
	close(fd);
	p = (unsigned int *)picture_memory(PICTURE, (PICTURE_SIZE + 4095) & ~4095u);
	for (unsigned int y = 0; y < HEIGHT; y++)
		for (unsigned int x = 0; x < WIDTH; x += 2) {
			int c[3];

			field(x, y, c);
			p[(y * WIDTH + x) / 2] = c[1] | c[0] << 8 | c[2] << 16 | c[0] << 24;
		}

	check(!look(&shared, &w), "nobody wants to see it", 0, 0);
	shared.ready.armed = ARM_REVIEW;
	shared.by_android = 1;
	check(!look(&shared, &w), "it was switched off", 0, 0);
	shared.by_android = 0;
	check(look(&shared, &w), "no picture", 0, 0);
	compare(0, REVIEW_HEIGHT, 0, 0);
	w.lines = LINES_16_9;
	check(look(&shared, &w), "no picture with 16:9", 0, 0);
	compare(28, 332, 0, 0);
	w.lines = 0;
	w.style = 1;
	w.contrast = 2;
	check(style_make(&style, &w) && look(&shared, &w), "no picture with a style", 0, 0);
	compare(0, REVIEW_HEIGHT, &style, 0);
	w.style = w.contrast = 0;
	finish_set((struct finish){ .light = 2 * STOP, .gain = 6 * STOP });
	check(look(&shared, &w), "no picture at a high ISO", 0, 0);
	compare(0, REVIEW_HEIGHT, 0, 1);
	w.range = RANGE_HDR;
	check(!look(&shared, &w), "one of three", 0, 0);
	w.range = 0;
	shared.photo_wanted++;
	fd = shared.shown;
	review_show(&shared, shared.photo_wanted - 1, &w);
	check(shared.shown == fd, "the next photo waits already", 0, 0);
	unlink(MEM);
	unlink("review");
	printf("%s the picture for Auto Review\n", failed ? "FAIL" : "PASS");
	return failed > 0;
}
