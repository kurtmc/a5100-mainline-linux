/*
 * moviespeed [SECONDS]: how many pictures of 640x360 a second can this processor encode for a movie? Runs the candidates one after the other, each SECONDS long (default 4), and touches no hardware.
 * The pictures have soft and hard edges, fine patterns and noise, and move. They need about as many bytes as live view of a room. "ms" is the time that a picture takes from one core, so 40 ms at 25 pictures a second is
 * one core of the four. Android's own encoders are measured by tools/movie_speed.py, which also starts this.
 */
#include "jpeg.h"
#include "h264.h"

enum { W = 640, H = 360, PICTURES = 8, ROWS = 23, ROOM = 1 << 16 };

static struct { volatile unsigned int row, bytes, us; } *shared;
static unsigned char *pictures;

static unsigned int clock_us(int which)
{
	struct timespec t;

	clock_gettime(which, &t);
	return (unsigned int)t.tv_sec * 1000000u + (unsigned int)t.tv_nsec / 1000;
}

static void draw(unsigned char *p, int at)
{
	unsigned int r = at + 1;

	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++, p += 2) {
			int v = 60 + (x >> 2) + (y >> 3), u = 128 + (y >> 4), wave = (x + at * 3 + y / 2) & 63, big = ((x + at * 5) >> 5 ^ y >> 5) & 1;

			r ^= r << 13; r ^= r >> 17; r ^= r << 5;
			if (x > 400 && y < 180)
				v = big ? 40 : 200;	/* hard edges */
			else if (x < 200 && y > 200)
				v += (x + at ^ y) & 4 ? 24 : 0;	/* a fine pattern */
			else
				v += wave < 32 ? wave : 64 - wave;
			if (big)
				u += 12;
			v += (r & 7) - 4 + (r >> 8 & 3);
			p[0] = x & 1 ? 255 - u : u;
			p[1] = v < 0 ? 0 : v > 255 ? 255 : v;
		}
}

/* fine: of the H.264 encoder. 50 and more: the quality of JPEG */
static void work(int fine)
{
	static unsigned char out[ROOM];
	static struct jpeg j;
	struct h264 h;
	unsigned int begin = clock_us(CLOCK_PROCESS_CPUTIME_ID), bytes = 0;

	h264_start(&h, W, H, 1, H264_FINEST);
	h.fine = fine;
	j = (struct jpeg){ .out = out, .room = ROOM };
	jpeg_head(&j, W, H, fine < 50 ? 50 : fine, 0, 0);
	for (unsigned int row; (row = __sync_fetch_and_add(&shared->row, 1)) < 1 << 30;) {
		unsigned int picture = divide(row, ROWS), line = row - picture * ROWS;
		const unsigned char *p = pictures + picture % PICTURES * (W * H * 2);
		int last[3] = { 0 };

		if (fine < 50) {
			bytes += h264_row(&h, p, line, out, ROOM);
		} else {
			j.size = 0;
			jpeg_lines(&j, p + line * W * 32, W, line == ROWS - 1 ? 8 : 16, last);
			bytes += j.size;
		}
	}
	__sync_fetch_and_add(&shared->bytes, bytes >> 4);
	__sync_fetch_and_add(&shared->us, clock_us(CLOCK_PROCESS_CPUTIME_ID) - begin);
}

int main(int argc, char **argv)
{
	static const struct { int fine, processes; } tries[] = { { 75, 1 }, { 90, 1 }, { 26, 1 }, { 20, 1 }, { 20, 2 }, { 20, 3 }, { 20, 4 } };
	unsigned int seconds = argc > 1 ? atoi(argv[1]) : 4;

	shared = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	pictures = mmap(0, PICTURES * W * H * 2, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (shared == MAP_FAILED || pictures == MAP_FAILED)
		return 1;
	for (int i = 0; i < PICTURES; i++)
		draw(pictures + i * W * H * 2, i);
	for (unsigned int i = 0; i < sizeof(tries) / sizeof(*tries); i++) {
		unsigned int begin = clock_us(CLOCK_MONOTONIC), tenths, us, done;
		int fine = tries[i].fine;

		shared->row = shared->bytes = shared->us = 0;
		for (int k = 0; k < tries[i].processes; k++)
			if (!fork()) {
				work(fine);
				_exit(0);
			}
		sleep(seconds);
		done = __sync_fetch_and_add(&shared->row, 1 << 30);
		while (wait(0) > 0)
			;
		us = clock_us(CLOCK_MONOTONIC) - begin;
		done = divide(done, ROWS);
		done += !done;
		tenths = divide(done * 10000, divide(us, 1000));
		printf("%s %d, %d process%s: %u.%u pictures a second, %u ms and %u KB each\n", fine < 50 ? "H.264 (h264.h) fine" : "Motion JPEG (jpeg.h) quality", fine, tries[i].processes, tries[i].processes > 1 ? "es" : "",
		       divide(tenths, 10), tenths - divide(tenths, 10) * 10, divide(divide(shared->us, done) + 500, 1000), divide(shared->bytes, done * 64));
	}
	return 0;
}
