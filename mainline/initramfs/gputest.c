// SPDX-License-Identifier: GPL-2.0
/*
 * Does the graphics chip do what mainline/drivers/sugilite believes? gputest fills and copies memory with it and compares every byte with what the processor gets. Prints GOOD or BAD for each test, and the speed. Its words are in tests[], tools/gpu/words_test.sh tries them.
 */
#include "divide.h"
#include "../drivers/sugilite/sugilite_drm.h"
#include <linux/sync_file.h>
#include <linux/dma-buf.h>
#include <linux/capability.h>
#include <sys/resource.h>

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

static int may_fail, chained;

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

/* Several steps in one job: each needs what the one before it wrote, so that they cannot run in another order or at once. Many times, because the pause between two steps is short. */
static unsigned int last_step(unsigned int i) { return i < 0x400 ? 0x11ab11ef : 0; }
static int submit_steps(struct drm_sugilite_step *steps, unsigned int count, const char *what)
{
	struct drm_sugilite_submit_steps job = { .steps = (unsigned long)steps, .count = count, .flags = SUGILITE_FENCE_OUT };

	if (ioctl(fd, DRM_IOCTL_SUGILITE_SUBMIT_STEPS, &job))
		printf("BAD  %s: refused, error %d\n", what, errno), exit(1);
	return job.fence_fd;
}
static void ended(int fence, const char *what)
{
	struct sync_file_info info = { .num_fences = 0 };
	struct pollfd p = { .fd = fence, .events = POLLIN };

	if (poll(&p, 1, 5000) != 1 || ioctl(fence, SYNC_IOC_FILE_INFO, &info) || (info.status != 1 && !may_fail))
		printf("BAD  %s: the job failed, status %d\n", what, info.status), exit(1);
	close(fence);
}
static void steps(void)
{
	unsigned int a = memory.address, size = height << 16 | width, wrong = bad, t, first, second;
	struct drm_sugilite_step fills[4] = {
		{ .kind = SUGILITE_FILL, .fill = { a, a + 0x2000, 0, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15) } },
		{ .kind = SUGILITE_FILL, .fill = { a, a + 0x1000, 0x11111111, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15) } },
		{ .kind = SUGILITE_FILL, .fill = { a, a + 0x1000, 0x89abcdef, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(5) } },
	};
	struct drm_sugilite_step mixed[4] = {
		{ .kind = SUGILITE_FILL, .fill = { a + TILES, a + BACK + 0x100000, 0, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15) } },
		{ .kind = SUGILITE_COPY, .copy = { a + LINES, a + TILES, size, size, SUGILITE_COPY_TO_TILES } },
		{ .kind = SUGILITE_COPY, .copy = { a + TILES, a + BACK, size, size, 0 } },
		{ .kind = SUGILITE_FILL, .fill = { a + TILES, a + TILES + 0x1000, 0, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15) } },
	};

	for (unsigned int i = 0; i < width * height; i++)
		at[LINES / 4 + i] = lined(i);
	for (int i = 0; i < 200 && bad == wrong; i++) {
		first = submit_steps(fills, 3, "fills"); second = submit_steps(mixed, 4, "fill, copy, copy, fill");	/* the second one waits in the chip's driver */
		ended(first, "fills"); ended(second, "fill, copy, copy, fill");
		if (i == 199 || at[0] != last_step(0) || at[0x3ff] != last_step(0x3ff) || at[0x400] || at[BACK / 4 + width * height - 1] != lined(width * height - 1)) {
			check("three fills in one job", 0, 0x800, last_step);
			check("fill, copy to tiles, copy to lines, fill in one job", BACK, width * height, lined);
		}
	}
	t = us();
	for (int i = 0; i < 100; i++)
		ended(submit_steps(fills, 3, "fills"), "fills");
	printf("time of a job with three small fills: %u us\n", divide(us() - t, 100));
	fills[2].fill.end = 0;
	struct drm_sugilite_submit_steps job = { .steps = (unsigned long)fills, .count = 3 };
	result("a job with a wrong step is refused", !ioctl(fd, DRM_IOCTL_SUGILITE_SUBMIT_STEPS, &job), 0, 0, 1);
}

/* A shared picture that holds tiles becomes lines when the processor asks for it, also in another program */
static unsigned int (*at_lines)(unsigned int);
static unsigned int untiled(unsigned int bytes, int share)
{
	struct drm_sugilite_gem_new a = { .size = 640 * 368 * 4, .flags = SUGILITE_BO_CACHED };
	struct drm_prime_handle p = { .flags = O_CLOEXEC | O_RDWR };
	struct dma_buf_sync begin = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ }, end = { DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ };
	unsigned int format = bytes == 2 ? SUGILITE_RGBA4 : SUGILITE_RGBA8, words = 640 * 368 * bytes >> 2, wrong = 0, t;
	volatile unsigned int *m;

	width = 640; height = 368; at_lines = bytes == 2 ? lined_4444 : lined;
	if (ioctl(fd, DRM_IOCTL_SUGILITE_GEM_NEW, &a) || (p.handle = a.handle, ioctl(fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &p)))
		printf("BAD  no shared picture, error %d\n", errno), exit(1);
	m = mmap(0, a.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, a.offset);
	struct drm_sugilite_gem_info blank = { .handle = a.handle }, before = blank, after = blank;
	struct drm_sugilite_gem_tiles tiles = { .handle = a.handle, .tiles = 368 << 16 | 640, .bytes = bytes };
	struct drm_sugilite_gem_sync sync = { .handle = a.handle, .to = SUGILITE_SYNC_FOR_CPU, .size = a.size };
	ioctl(fd, DRM_IOCTL_SUGILITE_GEM_INFO, &blank);
	for (unsigned int i = 0; i < words; i++)
		at[LINES / 4 + i] = at_lines(i);
	wrong += !!ioctl(fd, DRM_IOCTL_SUGILITE_GEM_TILES, &tiles);
	struct drm_sugilite_submit job = { .kind = SUGILITE_COPY, .copy = { memory.address + LINES, a.address, 368 << 16 | 640, 368 << 16 | 640, SUGILITE_COPY_FROM(format) | SUGILITE_COPY_TO(format) | SUGILITE_COPY_TO_TILES } };
	run(&job, "to a shared picture");
	ioctl(fd, DRM_IOCTL_SUGILITE_GEM_INFO, &before);
	t = us();
	wrong += !!(share ? ioctl(p.fd, DMA_BUF_IOCTL_SYNC, &begin) : ioctl(fd, DRM_IOCTL_SUGILITE_GEM_SYNC, &sync));
	t = us() - t;
	for (unsigned int i = 0; i < words; i++)
		wrong += m[i] != at_lines(i);
	if (share) wrong += !!ioctl(p.fd, DMA_BUF_IOCTL_SYNC, &end);
	ioctl(fd, DRM_IOCTL_SUGILITE_GEM_INFO, &after);
	printf("     %u bytes a point: 640x368 to lines in %u us\n", bytes, t);
	wrong += (blank.tiles != SUGILITE_BLANK) + (before.tiles != tiles.tiles) + (after.tiles != 0);
	tiles.tiles = 4000 << 16 | 640;	/* larger than its memory */
	wrong += !ioctl(fd, DRM_IOCTL_SUGILITE_GEM_TILES, &tiles);
	tiles.tiles = 368 << 16 | 640; tiles.handle = memory.handle;	/* not cached */
	wrong += !ioctl(fd, DRM_IOCTL_SUGILITE_GEM_TILES, &tiles);
	munmap((void *)m, a.size); close(p.fd);
	struct drm_gem_close c = { .handle = a.handle };
	ioctl(fd, DRM_IOCTL_GEM_CLOSE, &c);
	return wrong;
}
/* The processor asks for the lines while a job of another program still has to read the tiles. The job has to get what it began with. */
static unsigned int asked_early(int before_the_job, unsigned int *late)
{
	enum { FILLS = 30 };
	unsigned int size = 368 << 16 | 640, wrong = 0;
	struct drm_sugilite_gem_new a = { .size = 640 * 368 * 4, .flags = SUGILITE_BO_CACHED };
	struct drm_sugilite_step s[FILLS + 1];
	int mine = fd, other = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC), job, child = 0, status;
	struct drm_prime_handle p = { .flags = O_CLOEXEC | O_RDWR };
	struct drm_sugilite_gem_info look = { 0 };
	struct timespec moment = { .tv_nsec = 40000000 };
	int asks[2]; char byte; unsigned int t = us();

	width = 640; height = 368;
	if (other < 0 || ioctl(fd, DRM_IOCTL_SUGILITE_GEM_NEW, &a))
		printf("BAD  no shared picture, error %d\n", errno), exit(1);
	struct drm_sugilite_gem_tiles tiles = { .handle = a.handle, .tiles = size, .bytes = 4 };
	struct drm_sugilite_gem_sync sync = { .handle = a.handle, .to = SUGILITE_SYNC_FOR_CPU, .size = a.size };
	struct drm_sugilite_submit draw = { .kind = SUGILITE_COPY, .copy = { memory.address + LINES, a.address, size, size, SUGILITE_COPY_TO_TILES } };
	for (unsigned int i = 0; i < 640 * 368; i++)
		at[LINES / 4 + i] = lined(i);
	wrong += !!ioctl(fd, DRM_IOCTL_SUGILITE_GEM_TILES, &tiles);
	run(&draw, "to a shared picture");
	/* something that takes a while, and then the picture */
	for (int i = 0; i < FILLS; i++)
		s[i] = (struct drm_sugilite_step){ .kind = SUGILITE_FILL, .fill = { memory.address + TILES, memory.address + BACK, i, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15) } };
	s[FILLS] = (struct drm_sugilite_step){ .kind = SUGILITE_COPY, .copy = { a.address, memory.address + BACK, size, size, 0 } };
	if (before_the_job) {
		p.handle = a.handle;
		wrong += !!ioctl(fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &p) + !!ioctl(other, DRM_IOCTL_PRIME_FD_TO_HANDLE, &p);
		look.handle = p.handle;
		wrong += !!ioctl(other, DRM_IOCTL_SUGILITE_GEM_INFO, &look) + (look.tiles != size);
		if (pipe(asks))
			exit(1);
		if (!(child = fork())) {
			write(asks[1], "", 1);
			_exit(!!ioctl(fd, DRM_IOCTL_SUGILITE_GEM_SYNC, &sync));
		}
		read(asks[0], &byte, 1); t = us();
		nanosleep(&moment, NULL);	/* long enough to make the lines, if nothing holds it up */
		close(asks[0]); close(asks[1]);
	}
	fd = other; job = submit_steps(s, FILLS + 1, "fills, then the shared picture"); fd = mine;
	*late = us() - t;
	if (!before_the_job)
		wrong += !!ioctl(fd, DRM_IOCTL_SUGILITE_GEM_SYNC, &sync);
	else
		wrong += waitpid(child, &status, 0) != child || status;
	ended(job, "fills, then the shared picture");
	for (unsigned int i = 0; i < 640 * 368; i++)
		wrong += at[BACK / 4 + i] != lined(i);
	close(other);
	if (before_the_job) close(p.fd);
	struct drm_gem_close c = { .handle = a.handle };
	ioctl(fd, DRM_IOCTL_GEM_CLOSE, &c);
	return wrong;
}
/* Microseconds until the lines are there, if another program looked at the tiles 150 ms ago and has not drawn since */
static unsigned int only_looked(void)
{
	unsigned int size = 368 << 16 | 640, t;
	struct drm_sugilite_gem_new a = { .size = 640 * 368 * 4, .flags = SUGILITE_BO_CACHED };
	struct drm_prime_handle p = { .flags = O_CLOEXEC | O_RDWR };
	struct timespec moment = { .tv_nsec = 150000000 };
	int other = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC), wrong = other < 0;

	wrong += !!ioctl(fd, DRM_IOCTL_SUGILITE_GEM_NEW, &a);
	struct drm_sugilite_gem_tiles tiles = { .handle = a.handle, .tiles = size, .bytes = 4 };
	struct drm_sugilite_gem_sync sync = { .handle = a.handle, .to = SUGILITE_SYNC_FOR_CPU, .size = a.size };
	struct drm_gem_close c = { .handle = a.handle };
	wrong += !!ioctl(fd, DRM_IOCTL_SUGILITE_GEM_TILES, &tiles);
	p.handle = a.handle;
	wrong += !!ioctl(fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &p) + !!ioctl(other, DRM_IOCTL_PRIME_FD_TO_HANDLE, &p);
	struct drm_sugilite_gem_info look = { .handle = p.handle };
	wrong += !!ioctl(other, DRM_IOCTL_SUGILITE_GEM_INFO, &look) + (look.tiles != size);
	nanosleep(&moment, NULL);
	t = us(); wrong += !!ioctl(fd, DRM_IOCTL_SUGILITE_GEM_SYNC, &sync); t = us() - t;
	close(other); close(p.fd); ioctl(fd, DRM_IOCTL_GEM_CLOSE, &c);
	return wrong ? ~0u : t;
}
/* Opens the chip as an app does (may_hurry = 0), or as the program that puts the windows together */
static int opened(int may_hurry)
{
	struct __user_cap_header_struct head = { .version = _LINUX_CAPABILITY_VERSION_3 };
	struct __user_cap_data_struct all[2], less[2];
	int f;

	if (syscall(__NR_capget, &head, all))
		return -1;
	less[0] = all[0]; less[1] = all[1];
	if (!may_hurry)
		less[0].effective &= ~(1u << CAP_SYS_NICE);
	syscall(__NR_capset, &head, less);
	f = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
	syscall(__NR_capset, &head, all);
	return f;
}

/* An app has handed in 8 jobs, then the other program one. How many of the 8 are done when that one is? */
static unsigned int done_before(int may_hurry)
{
	enum { JOBS = 8, FILLS = 20 };
	struct drm_sugilite_step s[FILLS];
	int mine = fd, app = opened(0), other = opened(may_hurry), jobs[JOBS], last;
	unsigned int done = 0;

	for (int i = 0; i < FILLS; i++)
		s[i] = (struct drm_sugilite_step){ .kind = SUGILITE_FILL, .fill = { memory.address + TILES, memory.address + BACK, i, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15) } };
	fd = app;
	for (int i = 0; i < JOBS; i++)
		jobs[i] = submit_steps(s, FILLS, "an app's job");
	fd = other;
	last = submit_steps(s, 1, "a job that hurries");
	fd = mine;
	poll(&(struct pollfd){ .fd = last, .events = POLLIN }, 1, 5000);
	for (int i = 0; i < JOBS; i++)
		done += poll(&(struct pollfd){ .fd = jobs[i], .events = POLLIN }, 1, 0) == 1;
	ended(last, "a job that hurries");
	for (int i = 0; i < JOBS; i++)
		ended(jobs[i], "an app's job");
	close(app); close(other);
	return done;
}

/* Microseconds for a job of 6 small steps, the middle one of 40, while programs with the priority of Android's drawing threads want every processor */
static unsigned int while_busy(unsigned int *worst)
{
	enum { TRIES = 40, STEPS = 6, OTHERS = 12 };
	struct drm_sugilite_step s[STEPS];
	unsigned int took[TRIES];
	int others[OTHERS];
	struct timespec moment = { .tv_nsec = 5000000 };

	for (int i = 0; i < STEPS; i++)
		s[i] = (struct drm_sugilite_step){ .kind = SUGILITE_FILL, .fill = { memory.address, memory.address + 64, i, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15) } };
	for (int i = 0; i < OTHERS; i++)
		if (!(others[i] = fork())) {
			syscall(__NR_setpriority, PRIO_PROCESS, 0, -10);
			for (;;) asm volatile("");
		}
	syscall(__NR_setpriority, PRIO_PROCESS, 0, -20);	/* only the driver's waiting counts */
	for (int i = 0, k; i < TRIES; i++) {
		nanosleep(&moment, NULL);
		unsigned int t = us();
		ended(submit_steps(s, STEPS, "small steps"), "small steps");
		t = us() - t;
		for (k = i; k && took[k - 1] > t; k--) took[k] = took[k - 1];
		took[k] = t;
	}
	syscall(__NR_setpriority, PRIO_PROCESS, 0, 0);
	for (int i = 0; i < OTHERS; i++) kill(others[i], SIGKILL), waitpid(others[i], NULL, 0);
	*worst = took[TRIES - 1];
	return took[TRIES / 2];
}
/*
 * A stand-in for the program that follows the sensor: SCHED_FIFO 10 on core 3, up every millisecond. How often is it late while other programs draw all the time?
 */
static void follow(void)
{
	enum { WAKES = 1000, SPIN = 6, DRAW = 3 };
	unsigned int size = 128 << 16 | 640;
	struct drm_sugilite_step s[4] = {
		{ .kind = SUGILITE_FILL, .fill = { memory.address, memory.address + 64, 0, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15) } },
		{ .kind = SUGILITE_COPY, .copy = { memory.address + TILES, memory.address + BACK, size, size, SUGILITE_COPY_TO_TILES } },
	};
	static unsigned int late[WAKES];
	unsigned int *jobs = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);

	s[2] = s[0]; s[3] = s[0];
	for (int drawing = 0; drawing < 2; drawing++) {
		int others[SPIN + DRAW], n = 0, first = 10;
		unsigned int over[3] = { 0 }, most = 0;
		unsigned long third = 8;
		long long next[2];

		*jobs = 0;
		for (; n < SPIN; n++)
			if (!(others[n] = fork())) {
				syscall(__NR_setpriority, PRIO_PROCESS, 0, -10);
				for (;;) asm volatile("");
			}
		for (; drawing && n < SPIN + DRAW; n++)
			if (!(others[n] = fork())) {
				syscall(__NR_setpriority, PRIO_PROCESS, 0, -10);
				for (;;) { ended(submit_steps(s, 4, "small steps"), "small steps"); __atomic_add_fetch(jobs, 1, __ATOMIC_RELAXED); }
			}
		syscall(__NR_sched_setaffinity, 0, sizeof(third), &third);
		if (syscall(__NR_sched_setscheduler, 0, 1 /* SCHED_FIFO */, &first))
			printf("BAD  no priority\n");
		syscall(__NR_clock_gettime64, 1, next);
		for (int i = 0; i < WAKES; i++) {
			long long now[2];

			next[1] += 1000000;
			if (next[1] >= 1000000000) next[0]++, next[1] -= 1000000000;
			while (syscall(__NR_clock_nanosleep_time64, 1, 1 /* a time, not a pause */, next, NULL)) ;
			syscall(__NR_clock_gettime64, 1, now);
			late[i] = divide((unsigned int)((now[0] - next[0]) * 1000000000 + now[1] - next[1]), 1000);
			over[0] += late[i] > 50; over[1] += late[i] > 100; over[2] += late[i] > 500;
			if (late[i] > most) most = late[i];
		}
		first = 0; syscall(__NR_sched_setscheduler, 0, 0, &first); third = 15; syscall(__NR_sched_setaffinity, 0, sizeof(third), &third);
		while (n--) kill(others[n], SIGKILL), waitpid(others[n], NULL, 0);
		printf("     %s: of %d wake-ups %u late by 0.05 ms, %u by 0.1 ms, %u by 0.5 ms, worst %u us; %u jobs\n",
		       drawing ? "with jobs " : "no drawing", WAKES, over[0], over[1], over[2], most, *jobs);
		result(drawing ? "who follows the sensor is never late" : "who follows the sensor is never late without drawing (if not, the test says nothing)", over[0], 0, 0, 0);
	}
}
static void newer(void)
{
	struct drm_version v = { 0 };

	if (ioctl(fd, DRM_IOCTL_VERSION, &v) || v.version_minor < 1) {
		printf("     version 1.0 of the driver: no jobs with several steps, no tiles in shared pictures\n");
		return;
	}
	chained = 1;
	steps();
	result("tiles of 4 bytes become lines", untiled(4, 0), 0, 0, 0);
	result("tiles of 2 bytes become lines", untiled(2, 0), 0, 0, 0);
	result("tiles become lines for who has only the file", untiled(4, 1), 0, 0, 0);
	unsigned int late, wrong;
	result("tiles become lines after the jobs that read them", asked_early(0, &late), 0, 0, 0);
	for (int i = 0; i < 20; i++) {	/* the driver waits 100 ms for the job. A busy computer can take longer to hand it in */
		wrong = asked_early(1, &late);
		if (late < 90000) break;
	}
	printf("     the job came %u us after the question\n", late);
	result("tiles become lines after a job that is still to come", wrong, 0, 0, 0);
	unsigned int best = ~0u;
	for (int i = 0; i < 5; i++) { unsigned int t = only_looked(); if (t < best) best = t; }
	printf("     %u us for the lines, with a program that only looked\n", best);
	result("nobody waits for a program that only looked", best > 50000, 0, 0, 0);
	unsigned int app = done_before(0), hurry = done_before(1);
	printf("     of 8 waiting jobs of an app %u are done before the one of another app, and %u before the one of the program for the windows\n", app, hurry);
	result("windows are put together before other jobs that wait", hurry > 4, 0, 0, 0);
}

/*
 * What a picture on the screen costs beside the drawing: the app's jobs, then those of the program that puts the windows together, which wait for the app's. A small fill stands for each drawing.
 * First as with version 1.0 of the driver, each with an own job and with the copies between lines and tiles, then with several steps and tiles in the window.
 */
static unsigned int counter(const char *file, const char *word)
{
	static char text[65536];
	int f = open(file, O_RDONLY), n, have = 0;
	unsigned int v = 0;
	char *at;

	while (f >= 0 && (n = read(f, text + have, sizeof(text) - 1 - have)) > 0) have += n;
	if (f >= 0) close(f);
	text[have] = 0;
	at = strstr(text, word);
	if (at) for (at += strlen(word); *at == ' ' || (*at >= '0' && *at <= '9'); at++) if (*at != ' ') v = v * 10 + *at - '0';
	return v;
}
static int one(struct drm_sugilite_step *s, int wait)
{
	struct drm_sugilite_submit job = { .kind = s->kind, .flags = SUGILITE_FENCE_OUT | (wait >= 0 ? SUGILITE_FENCE_IN : 0), .fence_fd = wait, .copy = s->copy };

	if (ioctl(fd, DRM_IOCTL_SUGILITE_SUBMIT, &job)) printf("BAD  a job was refused, error %d\n", errno), exit(1);
	if (wait >= 0) close(wait);
	return job.fence_fd;
}
static void pictures(void)
{
	enum { MANY = 200 };
	unsigned int a = memory.address, size = 368 << 16 | 640, t, switches;
	struct drm_sugilite_step small = { .kind = SUGILITE_FILL, .fill = { a, a + 64, 0, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15) } },
		to_tiles = { .kind = SUGILITE_COPY, .copy = { a + LINES, a + 0x400000, size, size, SUGILITE_COPY_TO_TILES } },
		to_lines = { .kind = SUGILITE_COPY, .copy = { a + 0x400000, a + LINES, size, size, 0 } },
		to_screen = { .kind = SUGILITE_COPY, .copy = { a + 0x400000, a + 0x600000, size, size, SUGILITE_COPY_TO(SUGILITE_RGBA4) } };
	struct drm_sugilite_step app[2] = { small, small }, screen[2] = { small, to_screen };

	for (int new = 0; new < 2; new++) {
		switches = counter("/proc/stat", "ctxt"); t = us();
		for (int i = 0; i < MANY; i++) {
			int f;

			if (new) {
				struct drm_sugilite_submit_steps job = { .steps = (unsigned long)screen, .count = 2, .flags = SUGILITE_FENCE_OUT | SUGILITE_FENCE_IN };

				job.fence_fd = f = submit_steps(app, 2, "app");
				if (ioctl(fd, DRM_IOCTL_SUGILITE_SUBMIT_STEPS, &job)) printf("BAD  a job was refused, error %d\n", errno), exit(1);
				close(f); f = job.fence_fd;
			} else {
				close(one(&small, -1)); close(one(&small, -1)); f = one(&to_lines, -1);
				close(one(&to_tiles, f)); close(one(&small, -1)); f = one(&to_screen, -1);
			}
			ended(f, "picture");
		}
		t = us() - t; switches = counter("/proc/stat", "ctxt") - switches;
		printf("a picture %s: %u us, %u context switches for %u pictures\n", new ? "with 2 jobs and 1 copy" : "with 6 jobs and 3 copies", divide(t, MANY), switches, MANY);
	}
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
	if (chained) {	/* the one behind it, which the chip's driver has already, may fail but has to end */
		struct drm_sugilite_step s[2] = { { .kind = SUGILITE_FILL, .fill = { memory.address + 0x1000, memory.address + 0x2000, 1, SUGILITE_FILL_32 | SUGILITE_FILL_BYTES(15) } }, { .kind = SUGILITE_DRAW, .draw = { memory.address, 2 } } };
		int first = submit_steps(s, 2, "fill and list that hangs"), second = submit_steps(s, 1, "fill behind it");

		may_fail = 1;
		ended(first, "fill and list that hangs"); ended(second, "fill behind it");
		may_fail = 0;
		result("the job behind one that hangs ends, too", 0, 0, 0, 0);
	}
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

static void harmless(void)
{
	copies(64, 32);
	copies(640, 368);
	newer();
	window();
	plain();
	speed();
}
static void all(void)
{
	harmless();
	hang();
}
static void busy(void)
{
	unsigned int worst, usual = while_busy(&worst);

	printf("     6 steps while all processors are busy: %u us, at worst %u\n", usual, worst);
	result("the chip does not wait for busy processors", worst > 5000, 0, 0, 0);
}

/* A chip that hangs costs a battery pull on the camera. So a word counts only if it is written out in full, and whatever is not in this list ends before the chip is touched. */
static const struct { const char *word, *does; void (*test)(void); } tests[] = {
	{ "", "without a word: fills, copies and jobs of several steps. For the camera, too", harmless },
	{ "fill", "only the fills", NULL },
	{ "pictures", "how long 200 pictures take with one job each and with many", pictures },
	{ "busy", "does the chip wait for busy processors? Only where the clock counts instructions, see tools/gpu_test.sh", busy },
	{ "sensor", "does the driver keep who follows the sensor from its work? The same", follow },
	{ "refuses", "NOT ON THE CAMERA: jobs that the driver has to refuse", refuses },
	{ "hang", "NOT ON THE CAMERA: like without a word, and then jobs that hang the chip", all },
};

int main(int argc, char **argv)
{
	enum { TESTS = sizeof(tests) / sizeof(tests[0]) };
	char name[] = "/dev/dri/renderD128";
	int which = 0;

	if (argc > 1)
		for (which = 1; which < TESTS && strcmp(argv[1], tests[which].word); which++) ;
	if (argc > 2 || which == TESTS) {
		printf("gputest [WORD], and WORD is one of these:\n");
		for (int i = 0; i < TESTS; i++)
			printf("  %s%s%s\n", tests[i].word, i ? ": " : "", tests[i].does);
		return 2;
	}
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
	if (tests[which].test)
		tests[which].test();
	printf("%d good, %d bad\n", good, bad);
	return !!bad;
}
