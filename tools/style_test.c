/*
 * Tests the looks of mainline/initramfs/style.h on a PC: gcc -O2 -Wall -Wno-unused -o build/style_test tools/style_test.c -lm && build/style_test
 * The same for the camera's processor, whose instructions style.h uses: tools/style_test.sh does both, and wants the same picture from them.
 *
 * It gives a photo's memory the same points as live view and compares what goes to the JPEG encoder of the photo (picture_file in still.h, with its processes) with what live view shows. Every point has to be equal, for every look.
 * Standard must not change a point, and must not even be started. The sharpness and the dark corners are compared with their formulas.
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SIMULATE
#define MEM file
static char file[40] = "/tmp/style_test.XXXXXX";	/* the memory of the picture units: a file with nothing but the photo in it */
static void sim_op_write(unsigned int what, unsigned int kind, unsigned int at, unsigned int value, unsigned int left) { }
static int sim_op_true(unsigned int what, unsigned int at, unsigned int value, int set) { return 1; }
static unsigned int rd(unsigned int at) { return 0; }
static void wr(unsigned int at, unsigned int v) { }
static unsigned int now_us(void) { return 0; }
static unsigned int ticks(void) { return 0; }
static void stop(const char *why, unsigned int a, unsigned int b) { printf("%s %x %x\n", why, a, b); exit(1); }

/* The photo goes here instead of into the encoder. Where the encoder would write says which lines these are: each piece has its room, and here a byte stands for eight lines. */
#include "../mainline/initramfs/jpeg.h"
static unsigned char *got, *rooms_begin;
static unsigned int got_each;
enum { ROOM = 2 << 20, ROOMS = 32 };	/* PIECE_ROOM and PIECES in queue.h */
static void take_lines(struct jpeg *j, const unsigned char *lines, unsigned int row, unsigned int n, int *last)
{
	memcpy(got + ((j->out - rooms_begin) / ROOM * got_each + j->size * 8) * row * 2, lines, n * row * 2);
	jpeg_byte(j, 1);
}
static void *look_mmap(void *at, size_t size, int how, int flags, int fd, off_t from)
{
	void *p = mmap(at, size, how, flags, fd, from);

	if (size == ROOM * ROOMS)
		rooms_begin = p;
	return p;
}
#include "../mainline/initramfs/light.h"
#include "../mainline/android/camera/decide.h"
#define jpeg_lines	take_lines
#define mmap		look_mmap
#include "../mainline/initramfs/still.h"
#undef mmap
_Static_assert((int)ROOM == (int)PIECE_ROOM && (int)ROOMS == (int)PIECES, "another size in queue.h");

static unsigned int bad, tried;
#define CHECK(ok, ...) do { tried++; if (!(ok) && bad++ < 20) printf(__VA_ARGS__); } while (0)

enum { W = 640, H = 360 };
static unsigned int random_word(void)
{
	static unsigned int seed = 1;

	return seed = seed * 1103515245 + 12345, seed ^ seed >> 15;
}

/* A scene with everything in it: all colours, soft changes, hard edges, noise */
static void scene(unsigned char *p, int w, int h)
{
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x += 2, p += 4) {
			int part = (y * 4 / h * 5 + x * 5 / w) % 5;
			unsigned int r = random_word();

			p[0] = part == 4 ? r : x * 255 / w;
			p[2] = part == 4 ? r >> 8 : y * 255 / h;
			p[1] = part == 0 ? (x + y) * 255 / (w + h) : part == 1 ? (x / 7 + y / 5) % 2 * 200 + 20 : part == 2 ? 128 + (r >> 16 & 15) : part == 3 ? 255 - x * 255 / w : r >> 16;
			p[3] = part == 4 ? r >> 24 : part == 3 ? p[1] / 2 : p[1];
		}
}

static struct live_wish wish(int style, int contrast, int saturation, int sharpness, int effect)
{
	return (struct live_wish){ .style = style, .contrast = contrast, .saturation = saturation, .sharpness = sharpness, .effect = effect };
}

/* The photo has 6000 points across, live view 640. A photo that is a repetition of live view's lines has the same neighbours everywhere but at the edges of the copies. */
static void compare_finished(volatile unsigned int *memory, const unsigned int *live, struct live_wish w, int half, int lines, struct finish how)
{
	static struct style s, *now;
	const int medium = half == 2, worked = medium || unbend || how.light || how.grain || how.lift;
	unsigned int high = medium ? lines == HEIGHT ? MEDIUM_HEIGHT : MEDIUM_16_9 : half ? lines / 2 : lines, row = medium ? MEDIUM_WIDTH : half ? HALF_ROW : WIDTH, wrong = 0, size;
	static unsigned int whole[WIDTH * HEIGHT / 2];
	static unsigned char out[1 << 20];
	const unsigned int *all = (const unsigned int *)memory + (HEIGHT - lines) / 2 * (WIDTH / 2);

	got_each = PIECE;
	if (worked) {	/* what all others make of the photo is what the look starts from */
		photo_style = 0;
		finish_set(how);
		CHECK(picture_jpeg(out, sizeof(out), 95, 0, lines, half, 0), "no photo\n");
		memcpy(whole, got, high * row * 2);
		CHECK(half || memcmp(whole, all, high * row * 2), "nothing was done\n");
	}
	finish_set(how);
	photo_style = now = style_make(&s, &w) ? &s : 0;
	got_each = now && now->sharp ? 2 * PIECE : PIECE;
	size = picture_jpeg(out, sizeof(out), 95, 0, lines, half, 0);
	CHECK(size, "no photo\n");
	if (worked)
		;
	else if (half)
		for (unsigned int y = 0; y < high; y += 8)
			half_lines(whole + y * (row / 2), all + y * WIDTH);
	else
		memcpy(whole, all, high * row * 2);
	for (unsigned int y = 0; y < high; y++) {	/* the look of live view for a picture of the photo's size, line for line */
		static unsigned int line[WIDTH / 2 + 8], above[WIDTH / 2 + 8];
		const unsigned int *here = whole + y * (row / 2);

		memcpy(above, y ? here - row / 2 : here, row * 2);
		if (now)
			style_line(now, line, here, above, y + 1 < high ? here + row / 2 : here, row, y, high);
		wrong += !!memcmp(now ? line : here, got + y * row * 2, row * 2);
	}
	CHECK(!wrong, "style %u %d %d %d effect %u, half %d, %d lines, light %d, grain %d, lift %d, bend %d: %u lines of the photo differ\n", w.style, w.contrast, w.saturation, w.sharpness, w.effect, half, lines, how.light, how.grain, how.lift, unbend, wrong);
	/* and the middle of the first copies of live view in the photo against style_live() itself, if the place does not matter */
	if (half || worked || (now && now->corners))
		return;
	wrong = 0;
	for (unsigned int y = 1; y + 1 < H; y++) {
		const unsigned int *shown = now ? style_live(now, live, W, H, y) : live + y * (W / 2), *line = (const unsigned int *)got + (y + H) * (WIDTH / 2);

		wrong += !!memcmp(shown + 1, line + 1, W * 2 - 8) + !!memcmp(shown + 1, line + W / 2 + 1, W * 2 - 8);
	}
	CHECK(lines != HEIGHT || !wrong, "style %u %d %d %d effect %u: %u lines of live view look different in the photo\n", w.style, w.contrast, w.saturation, w.sharpness, w.effect, wrong);
}

static void compare(volatile unsigned int *memory, const unsigned int *live, struct live_wish w, int half, int lines)
{
	compare_finished(memory, live, w, half, lines, (struct finish){ 0 });
}

static int point(const unsigned int *p, int x, int y) { return ((const unsigned char *)(p + (y < 0 ? 0 : y >= H ? H - 1 : y) * (W / 2)))[(x < 0 ? 0 : x >= W ? W - 1 : x) * 2 + 1]; }

int main(void)
{
	static unsigned int live[W * H / 2];
	unsigned long long sum = 5381;
	struct style s;
	struct live_wish w = { 0 };
	int fd = mkstemp(file);
	volatile unsigned int *memory;

	got = mmap(0, WIDTH * HEIGHT * 2 + 65536, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (fd < 0 || ftruncate(fd, (off_t)PICTURE + PICTURE_SIZE + 65536) || got == MAP_FAILED)
		stop("no room", errno, 0);
	unlink(file);
	sprintf(file, "/proc/self/fd/%d", fd);
	memory = picture_memory(PICTURE, (PICTURE_SIZE + 4095) & ~4095u);
	scene((unsigned char *)live, W, H);
	for (unsigned int y = 0; y < HEIGHT; y++)
		for (unsigned int x = 0; x < WIDTH / 2; x++)
			memory[y * (WIDTH / 2) + x] = live[y % H * (W / 2) + x % (W / 2)];

	/* Standard */
	CHECK(!style_make(&s, &w), "Standard does something\n");
	w.style = 77; w.effect = 1000;
	CHECK(!style_make(&s, &w), "a style that is not there does something\n");
	w = wish(0, 0, 0, 1, 0);	/* with the sharpness alone the brightness and the colours have to stay */
	CHECK(style_make(&s, &w), "no sharpness\n");
	for (unsigned int c = 0; c < 65536; c++) {	/* every U and V, and with them every Y */
		unsigned int from = (c & 255) | (c >> 8) << 16 | (c * 7 & 255) << 8 | ((c * 13 + 5) & 255) << 24, to;

		style_line(&s, &to, &from, 0, 0, 2, 0, 1);
		CHECK(to == from, "%08x becomes %08x\n", from, to);
	}

	/* Every look: nothing runs over, brighter never gets darker, grey stays grey without a tint, and black and white has no colour */
	for (int l = 0; l < STYLES + EFFECTS; l++)
		for (int k = 0; k < (l < STYLES ? 343 : 1); k++) {
			const struct look_row *row = &looks[l];
			unsigned int falls = 0, from[2] = { 0x80808080, 0x20f0d010 }, to[2];

			w = l < STYLES ? wish(l, k % 7 - 3, k / 7 % 7 - 3, k / 49 - 3, 0) : wish(3, 3, 3, 3, l - STYLES + 1);
			if (!style_make(&s, &w)) {
				CHECK(!l && k == 171, "style %d %d is nothing\n", l, k);
				continue;
			}
			for (int y = 1; y < 256; y++)
				falls += s.tone[y] < s.tone[y - 1];
			CHECK(!falls, "look %d, change %d: %u steps down\n", l, k, falls);
			for (int i = 0; i < 8; i++)
				for (int side = 0; side < 8; side++)
					CHECK(abs(row->colour[side] * (100 + 15 * (l < STYLES ? w.saturation : 0)) * STYLE_ONE / 10000) < 32768, "look %d: too much colour\n", l);
			style_line(&s, to, from, 0, 0, 4, 0, 2);
			if (!row->corners)
				CHECK((to[0] & 255) == 128u + row->tint_u && (to[0] >> 16 & 255) == 128u + row->tint_v, "look %d: grey becomes %08x\n", l, to[0]);
			if (l == 5)
				CHECK((to[1] & 0xff00ff) == 0x800080, "black and white has colour: %08x\n", to[1]);
			CHECK(!row->coarse || (!row->sharp && !row->corners), "look %d: steps in the colours are only made alone\n", l);
		}

	/* The formula of the sharpness, for all points, at the edges too */
	for (int k = -3; k <= 3; k++) {
		unsigned int wrong = 0;

		w = wish(0, 0, 0, k, 0);
		if (!style_make(&s, &w))
			continue;
		for (int y = 0; y < H; y++) {
			const unsigned int *shown = style_live(&s, live, W, H, y);

			for (int x = 0; x < W; x++) {
				int v = floor(point(live, x, y) + 3 * k * (4 * point(live, x, y) - point(live, x - 1, y) - point(live, x + 1, y) - point(live, x, y - 1) - point(live, x, y + 1)) / 64. + 0.5);

				wrong += ((const unsigned char *)shown)[x * 2 + 1] != (v < 0 ? 0 : v > 255 ? 255 : v);
			}
		}
		CHECK(!wrong, "sharpness %d: %u points are wrong\n", k, wrong);
	}

	/* The dark corners: the same place in the photo and in live view has the same darkness */
	w = wish(0, 0, 0, 0, 1);
	style_make(&s, &w);
	for (int y = 0; y < HEIGHT; y += 50) {
		static unsigned int white[WIDTH / 2], to[WIDTH / 2];

		for (int size = 0; size < 2; size++) {
			int wide = size ? WIDTH : W, high = size ? HEIGHT : H, line = size ? y : (y + .5) / HEIGHT * 4000 * 640 / 6000 - (4000 * 640 / 6000. - 360) / 2;

			if (line < 0 || line >= high)
				continue;
			memset(white, 0x80, sizeof(white));
			for (int x = 0; x < wide / 2; x++)
				white[x] |= 0xff00ff00;
			style_line(&s, to, white, 0, 0, wide, line, high);
			for (int x = 0; x < wide; x++) {
				double across = (x + .5) / wide * 2 - 1, down = (line * 2 + 1 - high) / (double)wide, want = 255 * (1 - s.corners / 256. * across * across) * (1 - s.corners / 256. * down * down);

				CHECK(fabs(((unsigned char *)to)[x * 2 + 1] - want) < 2.5, "corners, %d points across: %d at %d %d, not %.1f\n", wide, ((unsigned char *)to)[x * 2 + 1], x, line, want);
			}
		}
	}

	/* The photo against live view */
	for (int l = 0; l < STYLES + EFFECTS; l++)
		compare(memory, live, l < STYLES ? wish(l, 0, 0, 0, 0) : wish(0, 0, 0, 0, l - STYLES + 1), 0, HEIGHT);
	compare(memory, live, wish(0, 3, -3, 3, 0), 0, HEIGHT);
	compare(memory, live, wish(1, -3, 3, -3, 0), 0, LINES_16_9);
	compare(memory, live, wish(1, 1, 1, 2, 0), 1, HEIGHT);
	compare(memory, live, wish(0, 0, 0, 0, 0), 1, LINES_16_9);
	compare(memory, live, wish(0, 0, 0, 0, 1), 1, LINES_16_9);

	compare(memory, live, wish(1, 1, 1, 2, 0), 2, HEIGHT);
	compare(memory, live, wish(0, 0, 0, 0, 1), 2, LINES_16_9);

	/* The look comes after more light, less noise, lighter dark parts and straight lines, and takes none of them away */
	compare_finished(memory, live, wish(1, 1, 1, 2, 0), 0, HEIGHT, (struct finish){ .light = STOP, .grain = 3, .lift = 500 });
	compare_finished(memory, live, wish(3, 0, 0, 0, 0), 0, LINES_16_9, (struct finish){ .grain = 1 });
	compare_finished(memory, live, wish(5, 0, 0, 0, 0), 0, HEIGHT, (struct finish){ .light = STOP / 2 });
	compare_finished(memory, live, wish(0, 0, 0, 0, 1), 1, HEIGHT, (struct finish){ .grain = 2, .lift = LIFT_AUTO });
	unbend = BEND_ALL;
	compare_finished(memory, live, wish(0, 0, 0, 0, 1), 0, LINES_16_9, (struct finish){ .grain = 3, .lift = 300 });
	compare_finished(memory, live, wish(1, 0, 0, 1, 0), 2, HEIGHT, (struct finish){ .grain = 2 });
	compare_finished(memory, live, wish(4, 0, 0, 0, 0), 1, HEIGHT, (struct finish){ .light = STOP });
	unbend = 0;

	for (int l = 0; l < STYLES + EFFECTS; l++) {	/* for the comparison with the other processor */
		w = l < STYLES ? wish(l, 2, 1, l - 3, 0) : wish(0, 0, 0, 0, l - STYLES + 1);
		style_make(&s, &w);
		for (int y = 0; y < H; y++) {
			const unsigned int *shown = style_live(&s, live, W, H, y);

			for (int x = 0; x < W / 2; x++)
				sum = sum * 33 ^ shown[x];
		}
	}
	printf("%u checks, %u bad; all looks together %016llx\n", tried, bad, sum);
	return !!bad;
}
