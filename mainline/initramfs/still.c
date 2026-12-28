/*
 * A full-size photo, 6000x4000, with the picture units of the camera and without Sony's software. It plays lists of register writes that tools/still_replay.py makes from a recording.
 *
 * still load ADDRESS FILE               copy a file to memory
 * still dump ADDRESS SIZE               memory to standard output, both numbers in hex
 * still play FILE                       play a list, live view must rest
 * still capture LIST                    ask the front end for a picture and play a list, live view must rest
 * still jpeg FILE [QUALITY]             make a JPEG file of the developed picture
 * still small FILE                      the same at an eighth of the size, takes a second
 * still photo CAPTURE DEVELOP FILE [MS] live view for MS, then take a photo with the two lists and save it
 */
#include "liveview.h"
#include "jpeg.h"

#define PICTURE		0xa9800000	/* UYVY, where develop.ops puts it */
#define WIDTH		6000
#define HEIGHT		4000
#define PICTURE_SIZE	(WIDTH * HEIGHT * 2)
#define JPEG_ROOM	(24 << 20)
#define LINUX_FROM	0x80000000u
#define LINUX_TO	0x90000000u	/* memory that this kernel uses */
#define RAM_TO		0xc0000000u
#define WAIT		8
#define CLEAR		9
#define MARK		10
#define PATIENCE	300000		/* us */
#ifdef PRETEND			/* a test on a PC: no wait fails, and there is no 2 MHz counter */
#define ticks()		(now_us() * 2)
#else
#define PRETEND		0
#endif

struct op { unsigned int kind, us, at, value; };
struct list { const struct op *op; unsigned int count, last_wait; };

static void *room(unsigned int size)
{
	void *p = mmap(0, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	if (p == MAP_FAILED)
		stop("no memory", size, 0);
	return p;
}

static volatile unsigned int *memory(unsigned int addr, unsigned int size)
{
	void *p;

	if (addr & 4095 || addr < LINUX_TO || addr >= RAM_TO || size > RAM_TO - addr)
		stop("not memory of the picture units", addr, size);
	p = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, open(MEM, O_RDWR | O_SYNC, 0), addr);
	if (p == MAP_FAILED)
		stop("cannot map", addr, size);
	return p;
}

static unsigned int read_all(const char *path, void *to, unsigned int size)
{
	int fd = open(path, O_RDONLY, 0), n;
	unsigned int done = 0;

	if (fd < 0)
		stop("cannot open the file", errno, 0);
	while (done < size && (n = read(fd, (char *)to + done, size - done)) > 0)
		done += n;
	close(fd);
	return done;
}

static void write_all(const char *path, const unsigned char *from, unsigned int size)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_SYNC, 0644), n;
	unsigned int done = 0;

	while (fd >= 0 && done < size && (n = write(fd, from + done, size - done)) > 0)
		done += n;
	if (fd < 0 || done != size || close(fd))
		stop("the file is not saved", errno, done);
}

static struct list list_load(const char *path)
{
	enum { MOST = 20000 };
	struct op *op = room(MOST * sizeof(*op));
	struct list l = { op, read_all(path, op, MOST * sizeof(*op)) / sizeof(*op), 0 };

	for (unsigned int i = 0; i < l.count; i++) {
		if (op[i].kind == WAIT || op[i].kind == CLEAR)
			l.last_wait = i;
		else if (op[i].kind != 4 && op[i].kind != 2 && op[i].kind != 1 && op[i].kind != MARK)
			stop("unknown entry", i, op[i].kind);
		if (op[i].kind == MARK)
			continue;
		if (op[i].at < 0xf2000000)
			stop("not a register of the picture units", i, op[i].at);
		at(op[i].at);	/* map it now, that takes time */
	}
	return l;
}

/* Returns 0, or the number of the wait that never ended. After that only the entries behind the last wait are played, they switch the units off. */
static int play(const struct list *l)
{
	static struct { unsigned int entry, took; } waits[64];
	static struct { unsigned int at, value; } drive[64];	/* what the generator did */
	unsigned int base = ticks(), from = 0, n = 0, failed = 0, begin = base, changes = 0;

	for (unsigned int i = 0; i < l->count; i++) {
		const struct op *o = &l->op[i];
		volatile unsigned int *reg;

		do {
			unsigned int v = rd(DRIVE_START);

			if (changes < 64 && (!changes || drive[changes - 1].value != v)) {
				drive[changes].at = (ticks() - begin) / 2;
				drive[changes++].value = v;
			}
		} while (o->us > from && (ticks() - base) / 2 < o->us - from);
		if (o->kind == MARK)
			continue;
		reg = at(o->at);
		if (o->kind == 4) {
			*reg = o->value;
		} else if (o->kind == 2) {
			*(volatile unsigned short *)((volatile char *)reg + (o->at & 2)) = o->value;
		} else if (o->kind == 1) {
			*((volatile unsigned char *)reg + (o->at & 3)) = o->value;
		} else {
			unsigned int t = ticks();

			while (((*reg & o->value) != 0) != (o->kind == WAIT) && (ticks() - t) / 2 < PATIENCE && !PRETEND)
				;
			t = (ticks() - t) / 2;
			if (n < 64) {
				waits[n].entry = i;
				waits[n++].took = t;
			}
			if (t >= PATIENCE) {
				printf("entry %u: %08x is %x, no %s %x\n", i, o->at, *reg, o->kind == WAIT ? "bit of" : "end of", o->value);
				failed = i;
				i = l->last_wait;
				o = &l->op[i];
			}
			base = ticks();
			from = o->us;
		}
	}
	printf("%u entries in %u us, waits:", l->count, (ticks() - begin) / 2);
	for (unsigned int i = 0; i < n; i++)
		printf(" %x&%x:%u", l->op[waits[i].entry].at, l->op[waits[i].entry].value, waits[i].took);
	printf("\ngenerator:");
	for (unsigned int i = 0; i < changes; i++)
		printf(" %x at %u", drive[i].value, drive[i].at);
	printf("\n");
	return failed;
}

static void save(const char *path, unsigned int quality)
{
	unsigned int *copy = room(PICTURE_SIZE), t = now_us(), size, encoded;
	unsigned char *file = room(JPEG_ROOM);
	volatile unsigned int *p = memory(PICTURE, (PICTURE_SIZE + 4095) & ~4095u);

	for (unsigned int i = 0; i < PICTURE_SIZE / 4; i++)
		copy[i] = p[i];
	encoded = now_us();
	size = jpeg_write(file, JPEG_ROOM, (unsigned char *)copy, WIDTH, HEIGHT, quality);
	if (!size)
		stop("the JPEG file is too big", 0, 0);
	printf("picture read in %u ms, JPEG made in %u ms, %u bytes\n", (encoded - t) / 1000, (now_us() - encoded) / 1000, size);
	write_all(path, file, size);
}

/* Every eighth pixel of every eighth line, 736x496. */
static void save_small(const char *path)
{
	enum { STEP = 8, W = 736, H = 496 };
	volatile unsigned int *p = memory(PICTURE, (PICTURE_SIZE + 4095) & ~4095u);
	unsigned int *copy = room(W * H * 2), size;
	unsigned char *file = room(W * H * 2);

	for (unsigned int y = 0; y < H; y++)
		for (unsigned int x = 0; x < W / 2; x++) {
			unsigned int at = y * STEP * WIDTH / 2 + x * STEP, a = p[at], b = p[at + STEP / 2];

			copy[y * W / 2 + x] = (a & 0x00ffffff) | (b & 0xff00) << 16;
		}
	size = jpeg_write(file, W * H * 2, (unsigned char *)copy, W, H, 90);
	write_all(path, file, size);
}

/* Ask the front end for a picture, as live view does. */
static void request(void)
{
	int bank = ~rd(FE_REQUEST) >> 4 & 1;

	if (!bank_ready(bank))
		stop("Sony's copy commands are not in memory", bank, 0);
	bank_load(bank);
	wr(FE_REQUEST, (rd(FE_REQUEST) & ~BANK_BITS) | bank << 4 | 1);
}

int main(int argc, char **argv)
{
	const char *what = argc > 2 ? argv[1] : "";

	if (!strcmp(what, "load") && argc == 4) {
		unsigned int to = strtoul(argv[2], 0, 16), skip = to & 4095, size, i;
		unsigned char *from = room(64 << 20);
		volatile unsigned int *p;

		size = read_all(argv[3], from, 64 << 20);
		p = memory(to - skip, (skip + size + 4095) & ~4095u);
		for (i = 0; i < size; i += 4)
			p[(skip + i) / 4] = *(unsigned int *)(from + i);
		printf("%u bytes at %08x\n", size, to);
		return 0;
	}
	if (!strcmp(what, "dump") && argc == 4) {
		unsigned int from = strtoul(argv[2], 0, 16), size = strtoul(argv[3], 0, 16), part[1024];
		volatile unsigned int *p = memory(from, (size + 4095) & ~4095u);

		for (unsigned int done = 0; done < size; done += sizeof(part)) {
			unsigned int n = size - done < sizeof(part) ? size - done : sizeof(part);

			for (unsigned int i = 0; i < (n + 3) / 4; i++)
				part[i] = p[done / 4 + i];
			if (write(1, part, n) != (int)n)
				return 7;
		}
		return 0;
	}
	if (!strcmp(what, "play")) {
		struct list l = list_load(argv[2]);

		return play(&l) ? 4 : 0;
	}
	if (!strcmp(what, "capture")) {
		struct list l = list_load(argv[2]);

		for (int i = 0; i < 20; i++)	/* what the last picture left */
			front_end_event();
		request();
		printf("front end %x %x\n", rd(FE_REQUEST), rd(FE_STATUS));
		return play(&l) ? 5 : 0;
	}
	if (!strcmp(what, "jpeg")) {
		save(argv[2], argc > 3 ? strtoul(argv[3], 0, 10) : 90);
		return 0;
	}
	if (!strcmp(what, "small")) {
		save_small(argv[2]);
		return 0;
	}
	if (!strcmp(what, "photo") && argc >= 5) {
		struct list capture = list_load(argv[2]), develop = list_load(argv[3]);
		unsigned int ms = argc > 5 ? strtoul(argv[5], 0, 10) : 1000, begin;
		static struct live live;

		live_prepare();
		cycle_begin(&live.c);
		live.frame = rd(FRAMES);
		for (begin = now_us(); (now_us() - begin) / 1000 < ms;)
			live_step(&live);
		live_stop(&live);
		ms = cycle_rests(&live.c);
		request();
		printf("live view: %u pictures taken, %u corrected, front end %x %x %x\n", live.taken, live.corrected, rd(FE_REQUEST), rd(FE_STATUS), rd(0xfc01ff00));
		if (!live.taken || !ms)
			stop("live view does not run or does not rest", live.taken, ms);
		if (play(&capture))
			return 5;
		if (play(&develop))
			return 6;
		save(argv[4], 90);
		return 0;
	}
	return 2;
}
