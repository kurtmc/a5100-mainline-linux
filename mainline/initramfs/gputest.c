// SPDX-License-Identifier: GPL-2.0
/*
 * Does the graphics chip do what mainline/drivers/sugilite believes? gputest fills and copies memory with it and compares every byte with what the processor gets. Prints GOOD or BAD for each test, and the speed.
 */
#include "divide.h"
#include "../drivers/sugilite/sugilite_drm.h"
#include <linux/sync_file.h>

#define ROOM	(8u << 20)

static unsigned int rest(unsigned int a, unsigned int b) { return a - divide(a, b) * b; }
static int fd, good, bad;
static struct drm_sugilite_gem_new memory = { .size = ROOM };
static volatile unsigned int *at;

static unsigned int us(void)
{
	long long t[2];

	syscall(__NR_clock_gettime64, 1, t);
	return (unsigned int)t[0] * 1000000u + divide((unsigned int)t[1], 1000);
}

static int may_fail;

/* Starts a job and waits for it. The time in microseconds. If one fails, there is no point in going on. */
static unsigned int run(struct drm_sugilite_submit *job, const char *what)
{
	struct sync_file_info info = { .num_fences = 0 };
	struct pollfd p = { .events = POLLIN };
	unsigned int t = us();

	job->flags = SUGILITE_FENCE_OUT;
	if (ioctl(fd, DRM_IOCTL_SUGILITE_SUBMIT, job))
		printf("BAD  %s: refused, error %d\n", what, errno), exit(1);
	p.fd = job->fence_fd;
	if (poll(&p, 1, 5000) != 1 || ioctl(p.fd, SYNC_IOC_FILE_INFO, &info) || (info.status != 1 && !may_fail))
		printf("BAD  %s: the job failed, status %d\n", what, info.status), exit(1);
	close(p.fd);
	t = us() - t;
	return t ? t : 1;
}

static void result(const char *what, unsigned int wrong, unsigned int first, unsigned int is, unsigned int expected)
{
	if (wrong)
		bad++, printf("BAD  %s: %u wrong, the first at %x is %08x instead of %08x\n", what, wrong, first, is, expected);
	else
		good++, printf("GOOD %s\n", what);
}

/* Compares words with a function of their number */
static void check(const char *what, unsigned int from, unsigned int words, unsigned int (*expected)(unsigned int))
{
	unsigned int wrong = 0, first = 0, is = 0;

	for (unsigned int i = 0; i < words; i++) {
		unsigned int v = at[from / 4 + i];

		if (v != expected(i) && !wrong++)
			first = i, is = v;
	}
	result(what, wrong, first * 4, is, expected(first));
}

/* Fills */
static unsigned int filled(unsigned int i) { return i >= 0x400 && i < 0x800 ? 0x89abcdef : 0; }
static unsigned int half(unsigned int i) { return 0xcdefcdef; }
static unsigned int three(unsigned int i) { static const unsigned int w[] = { 0xefabcdef, 0xcdefabcd, 0xabcdefab }; return w[rest(i, 3)]; }
static unsigned int masked(unsigned int i) { return 0x11ab11ef; }

static void fill(unsigned int from, unsigned int size, unsigned int value, unsigned int control, const char *what)
{
	struct drm_sugilite_submit job = { .kind = SUGILITE_FILL, .fill = { memory.address + from, memory.address + from + size, value, control } };

	run(&job, what);
}

static void fills(void)
{
	fill(0x1000, 0x1000, 0x89abcdef, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15), "fill 32");
	check("fill with 4 bytes, and nothing around it", 0, 0x1000, filled);
	fill(0x10000, 0x1000, 0x89abcdef, SUGILITE_FILL_16 | SUGILITE_FILL_BYTES(15), "fill 16");
	check("fill with 2 bytes", 0x10000, 0x400, half);
	fill(0x20000, 0xc00, 0x89abcdef, SUGILITE_FILL_24 | SUGILITE_FILL_BYTES(15), "fill 24");
	check("fill with 3 bytes", 0x20000, 0x300, three);
	fill(0x30000, 0x1000, 0x11111111, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15), "fill before the mask");
	fill(0x30000, 0x1000, 0x89abcdef, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(5), "fill mask");
	check("fill of bytes 0 and 2 only", 0x30000, 0x400, masked);
	fill(0x30000, 0x1000, 0xffffffff, SUGILITE_FILL_32, "fill nothing");	/* the driver relies on this */
	check("fill of no bytes changes nothing", 0x30000, 0x400, masked);
}

/* Copies between lines and tiles: 8x8 pixels, in it Z order */
enum { LINES = 0x100000, TILES = 0x200000, BACK = 0x300000 };
static unsigned int pixel(unsigned int x, unsigned int y) { return (x * 4 & 255) | (y * 4 & 255) << 8 | ((x ^ y) & 15) << 20 | 0xf0000000; }
static unsigned int width, height, flip;

static unsigned int z(unsigned int x, unsigned int y)
{
	unsigned int n = 0;

	for (int b = 0; b < 3; b++)
		n |= (x >> b & 1) << 2 * b | (y >> b & 1) << (2 * b + 1);
	return n;
}
static unsigned int tiled(unsigned int i)
{
	unsigned int tile = i >> 6, across = width / 8, tx = rest(tile, across), ty = divide(tile, across), x = 0, y = 0;

	for (int b = 0; b < 3; b++)
		x |= (i >> 2 * b & 1) << b, y |= (i >> (2 * b + 1) & 1) << b;
	x += tx * 8; y += ty * 8;
	return pixel(x, flip ? height - 1 - y : y);
}
static unsigned int lined(unsigned int i) { return pixel(rest(i, width), divide(i, width)); }
/* Red is the highest byte for this */
static unsigned int to_565(unsigned int p) { return (p >> 16 & 0xf800) | (p >> 13 & 0x7e0) | (p >> 11 & 0x1f); }
static unsigned int to_4444(unsigned int p) { return (p >> 16 & 0xf000) | (p >> 12 & 0xf00) | (p >> 8 & 0xf0) | (p >> 4 & 0xf); }
static unsigned int lined_565(unsigned int i) { return to_565(lined(2 * i)) | to_565(lined(2 * i + 1)) << 16; }
static unsigned int lined_4444(unsigned int i) { return to_4444(lined(2 * i)) | to_4444(lined(2 * i + 1)) << 16; }

static unsigned int copy(unsigned int from, unsigned int to, unsigned int size_to, unsigned int size_from, unsigned int config, const char *what)
{
	struct drm_sugilite_submit job = { .kind = SUGILITE_COPY, .copy = { memory.address + from, memory.address + to, size_to, size_from, config } };

	return run(&job, what);
}

static void show(const char *what, unsigned int from)
{
	printf("     %s:", what);
	for (int i = 0; i < 16; i++)
		printf(" %08x", at[from / 4 + i]);
	printf("\n");
}

static void copies(unsigned int w, unsigned int h)
{
	unsigned int size = h << 16 | w;
	int before;

	width = w; height = h;
	for (unsigned int i = 0; i < w * h; i++)
		at[LINES / 4 + i] = lined(i);
	for (flip = 0; flip < 2; flip++) {
		printf("     %ux%u%s\n", w, h, flip ? ", upside down" : "");
		before = bad;
		fill(TILES, 0x100000, 0, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15), "clear");
		copy(LINES, TILES, size, size, SUGILITE_COPY_TO_TILES | flip, "to tiles");
		check("lines to tiles", TILES, w * h, tiled);
		if (bad > before)
			show("lines", LINES), show("tiles", TILES), show("tile 2", TILES + 256);
		copy(TILES, BACK, size, size, flip, "to lines");
		check("and back", BACK, w * h, lined);
		copy(TILES, BACK, size, size, flip | SUGILITE_COPY_TO(SUGILITE_RGB565), "to 565");
		check("and back as RGB565", BACK, w * h / 2, lined_565);
		copy(TILES, BACK, size, size, flip | SUGILITE_COPY_TO(SUGILITE_RGBA4), "to 4444");
		check("and back as RGBA4", BACK, w * h / 2, lined_4444);
		if (bad > before)
			show("back", BACK);
	}
	flip = 0;
}

/* A smaller size for the result does not cut a part out of a wider picture: the lines of the source are as long as those of the result */
static unsigned int part(unsigned int i)
{
	unsigned int x = (i >> 6 & 3) * 8, y = (i >> 8) * 8;

	for (int b = 0; b < 3; b++)
		x += (i >> 2 * b & 1) << b, y += (i >> (2 * b + 1) & 1) << b;
	return lined(y * 32 + x);
}
static void window(void)
{
	width = 64; height = 32; flip = 0;
	for (unsigned int i = 0; i < width * height; i++)
		at[LINES / 4 + i] = lined(i);
	fill(TILES, 0x100000, 0, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15), "clear");
	copy(LINES, TILES, 32 << 16 | 32, 32 << 16 | 64, SUGILITE_COPY_TO_TILES | 4, "window");
	check("lines to tiles with a smaller size for the result", TILES, 32 * 32, part);
	show("window", TILES); show("tile 4", TILES + 4 * 256);
}

/* Plain copy: 4 pieces of 256 bytes with gaps of 256 bytes in the source */
static unsigned int number(unsigned int i) { return i * 0x01000193; }
static unsigned int pieces(unsigned int i) { return number(i + (i >> 6) * 64); }
static void plain(void)
{
	struct drm_sugilite_submit job = { .kind = SUGILITE_COPY, .copy = { .from = memory.address + LINES, .to = memory.address + BACK, .config = SUGILITE_COPY_PLAIN } };

	for (unsigned int i = 0; i < 0x4000; i++)
		at[LINES / 4 + i] = number(i);
	fill(BACK, 0x100000, 0, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15), "clear");
	job.copy.length = 0x10000;
	run(&job, "plain copy");
	check("plain copy", BACK, 0x4000, number);
	fill(BACK, 0x100000, 0, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15), "clear");
	job.copy.length = 1024;
	job.copy.gap_from = 16 << 16 | 16; job.copy.gap_to = 16;	/* in units of 16 bytes: gap << 16 | piece */
	run(&job, "plain copy with gaps");
	check("plain copy with gaps", BACK, 256, pieces);
	show("gaps", BACK); show("piece 2", BACK + 256);
}

static void speed(void)
{
	unsigned int t = us();
	struct drm_sugilite_submit job = { .kind = SUGILITE_COPY, .copy = { .from = memory.address, .to = memory.address + 4 * 1048576, .config = SUGILITE_COPY_PLAIN, .length = 4 * 1048576 } };

	for (int i = 0; i < 100; i++)
		fill(0, 64, 0, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15), "small fill");
	printf("time of a job with nothing to do: %u us\n", divide(us() - t, 100));
	job.copy.length = 4 * 1048576;
	t = run(&job, "large copy"); printf("4 MB copied in %u us\n", t);
	job = (struct drm_sugilite_submit){ .kind = SUGILITE_FILL, .fill = { memory.address, memory.address + ROOM, 0, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15) } };
	t = run(&job, "large fill"); printf("8 MB filled in %u us\n", t);
	t = copy(LINES, 4 * 1048576, 368 << 16 | 640, 368 << 16 | 640, SUGILITE_COPY_TO_TILES, "screen to tiles"); printf("screen, 640x368, to tiles in %u us\n", t);
	t = copy(LINES, 4 * 1048576, 368 << 16 | 640, 368 << 16 | 640, SUGILITE_COPY_TO(SUGILITE_RGBA4), "screen to RGBA4"); printf("screen, 640x368, from tiles to RGBA4 lines in %u us\n", t);
}

/* A list that never ends, for tools/fake_gpu.c only. The driver has to restart the chip and go on. */
static void hang(void)
{
	struct drm_sugilite_submit job = { .kind = SUGILITE_DRAW, .draw = { memory.address, 2 } };
	unsigned int t;

	at[0] = 0x474e4148;
	may_fail = 1;
	t = run(&job, "list that hangs");
	may_fail = 0;
	result("the driver ends a job that hangs", t < 1500000 || t > 4500000, 0, t, 2000000);
	at[0] = 0;
	job.draw.count = 8;
	for (int i = 0; i < 100; i++)
		run(&job, "empty list");
	fill(0x1000, 0x1000, 0x89abcdef, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15), "fill afterwards");
	check("and the next jobs work", 0, 0x1000, filled);
}

/* Copies that would reach out of memory. NOT ON THE CAMERA: a driver that lets them through writes to whatever is there. */
static void refused(const char *what, unsigned int to, unsigned int length, unsigned int gap_from, unsigned int gap_to, int wanted)
{
	struct drm_sugilite_submit job = { .kind = SUGILITE_COPY, .copy = { .from = memory.address, .to = to, .config = SUGILITE_COPY_PLAIN, .length = length, .gap_from = gap_from, .gap_to = gap_to } };
	int got = !!ioctl(fd, DRM_IOCTL_SUGILITE_SUBMIT, &job);

	printf("%s %s: %s\n", got == wanted ? "GOOD" : "BAD ", what, got ? "refused" : "accepted");
	got == wanted ? good++ : bad++;
}

static void refuses(void)
{
	unsigned int to = memory.address + 0x100000;

	refused("copy", to, 0x10000, 0, 0, 0);
	refused("copy with small gaps", to, 0x1000, 16 << 16 | 16, 16 << 16 | 16, 0);
	refused("copy to a place outside", 0x10000000, 0x10000, 0, 0, 1);
	refused("copy that a gap leads outside", to, 0x10000, 0, 0xffff << 16 | 1, 1);
	refused("copy from outside by a gap", to, 0x10000, 0xffff << 16 | 1, 0, 1);
	refused("copy with a gap but no piece", to, 0x10000, 0, 1 << 16, 1);
	sleep(1);
}

int main(int argc, char **argv)
{
	char name[] = "/dev/dri/renderD128";

	fd = open(name, O_RDWR);
	if (fd < 0)
		return printf("no %s, error %d\n", name, errno), 1;
	if (ioctl(fd, DRM_IOCTL_SUGILITE_GEM_NEW, &memory))
		return printf("no memory in one piece, error %d\n", errno), 1;
	at = mmap(0, ROOM, PROT_READ | PROT_WRITE, MAP_SHARED, fd, memory.offset);
	if (at == MAP_FAILED)
		return printf("no mapping, error %d\n", errno), 1;
	printf("8 MB at %08x\n", memory.address);
	fills();
	if (argc > 1 && argv[1][0] == 'f')	/* gputest fill: only the first step. gputest hang: all, and a job that hangs */
		goto end;
	if (argc > 1 && argv[1][0] == 'r') {
		refuses();
		goto end;
	}
	copies(64, 32);
	copies(640, 368);
	window();
	plain();
	speed();
	if (argc > 1)
		hang();
end:
	printf("%d good, %d bad\n", good, bad);
	return !!bad;
}
