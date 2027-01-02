#pragma once
/*
 * A full-size photo, 6000x4000, with the picture units of the camera. It plays lists of register writes that tools/still_replay.py makes from a recording of Sony's software:
 * capture.ops takes the raw picture, develop.ops makes a picture with colours from it, back.ops gives the units live view's settings again. The includer has rd() and wr(), and picture.h for the front end.
 */
#include "jpeg.h"
#include "white.h"
#include "bend.h"

#ifdef SIMULATE
#include <sys/ioctl.h>
#endif

#define PICTURE		0xa9800000	/* UYVY, where develop.ops puts it if nobody wants another place (ring.h) */
#define WIDTH		6000
#define HEIGHT		4000
#define PICTURE_SIZE	(WIDTH * HEIGHT * 2)
#include "small.h"
#define JPEG_ROOM	(24 << 20)
#define LINUX_FROM	0x80000000u
#define LINUX_TO	0x90000000u	/* memory that this kernel uses */
#define RAM_TO		0xc0000000u
#define WAIT		8
#define CLEAR		9
#define MARK		10
#define PATIENCE	300000		/* us */
#define RAW_AT		0x97800000u	/* where capture.ops puts the raw picture if nobody wants another place */
#define TABLE		0x952d3f00	/* develop.ops reads it, tools/still_replay.py gets it from the recording */
#define CORES		MAKERS
#ifdef PRETEND			/* a test on a PC: no wait fails, and there is no 2 MHz counter */
#define ticks()		(now_us() * 2)
#else
#define PRETEND		0
#endif

static unsigned int picture_at = PICTURE;	/* the developed picture that this process works with */

struct op { unsigned int kind, us, at, value; };
struct list { const struct op *op; unsigned int count, last_wait; };

static void *room(unsigned int size)
{
	void *p = mmap(0, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	if (p == MAP_FAILED)
		stop("no memory", size, 0);
	return p;
}

static volatile unsigned int *picture_memory(unsigned int addr, unsigned int size)
{
	void *p;

	if (addr & 4095 || addr < LINUX_TO || addr >= RAM_TO || size > RAM_TO - addr)
		stop("not memory of the picture units", addr, size);
	p = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, open(MEM, O_RDWR | O_SYNC, 0), addr);
	if (p == MAP_FAILED)
		stop("cannot map", addr, size);
	return p;
}

/* The same memory through the processor's cache, for reading, if the kernel has a driver for it (mach/pictures.c). "fresh" has to follow every new picture. */
static int pictures = -1;

static const volatile unsigned int *picture_cached(unsigned int addr, unsigned int size)
{
	void *p;

	if (pictures < 0)
		pictures = open("/dev/pictures", O_RDONLY | O_CLOEXEC, 0);
	p = pictures < 0 ? MAP_FAILED : mmap(0, (size + 4095) & ~4095u, PROT_READ, MAP_SHARED, pictures, addr);
	return p == MAP_FAILED ? 0 : p;
}

static int picture_fresh(unsigned int addr, unsigned int size)
{
	unsigned int range[2] = { addr, size };

	return pictures < 0 ? -1 : ioctl(pictures, 0x40085051, range);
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
#ifndef SIMULATE
		at(op[i].at);	/* map it now, that takes time */
#endif
	}
	return l;
}

/* Marks in capture.ops and shutter.ops: the value after it is one that the light changes. */
enum { GAIN_LOW = 100, GAIN_HIGH, CURTAIN_LINE, LATER };
enum { SHUTTER_LOW = 104, SHUTTER_HIGH };	/* in back.ops: how long live view's first picture gets light, as the gain above */
/* Marks in shutter.ops and develop.ops: the list waits there for a function, play_call, and its own times go on after it. Those of a strip can do without. */
enum { CALLS = 200, STRIP_BEGINS = CALLS + 6, STRIP_ENDS };
static int (*play_call)(unsigned int what);	/* 0: go on, 1: ask again, -1: it did not work */
#define PHOTO_LONG	80000	/* us of light if the front curtain starts at its first line */
#define PHOTO_LINE	16	/* us */
#define PHOTO_LEAST	(PHOTO_LONG - 4140 * PHOTO_LINE)	/* a curtain that has not begun when its frame ends does not run at all */
#define PHOTO_MOST	30000000

/* Give the next photo this much light (light.h). capture.ops, from PHOTO_LEAST us on: the front curtain starts later for less time, and for more the picture is read later. shutter.ops: only the gain, the power chip has the time. */
static void photo_light(const struct list *capture, struct light s)
{
	unsigned int later = s.time < PHOTO_LONG ? (PHOTO_LONG - s.time) / PHOTO_LINE : 0, wait = s.time > PHOTO_LONG ? s.time - PHOTO_LONG : 0, gain = SENSOR_GAIN(s.gain), found = 0;
	struct op *op = (struct op *)capture->op;

	for (unsigned int i = 0; i + 1 < capture->count; i++) {
		if (op[i].kind != MARK || op[i].value < GAIN_LOW || op[i].value > LATER)
			continue;
		found |= 1u << (op[i].value - GAIN_LOW);
		if (op[i].value == GAIN_LOW)
			op[i + 1].value = gain & 255;
		else if (op[i].value == GAIN_HIGH)
			op[i + 1].value = gain >> 8;
		else if (op[i].value == CURTAIN_LINE)
			op[i + 1].value = (op[i + 1].value & 0xffff0000) | (op[i].at + later);	/* the mark has Sony's line */
		else if (op[i].value == LATER) {
			for (unsigned int k = i + 1; k < capture->count; k++)
				op[k].us += wait - op[i].at;
			op[i].at = wait;
		}
	}
	if (found != 15 && found != 3)
		stop("the photo's list is too old", found, capture->count);
}

/* Live view's first picture after the photo gets the light that live view has. Its time is set two frames before, and Sony's messages have their own. */
static void photo_back_light(const struct list *back, unsigned int shutter, unsigned int gain)
{
	struct op *op = (struct op *)back->op;
	const unsigned int value[] = { gain & 255, gain >> 8, 0, 0, shutter & 255, shutter >> 8 };
	unsigned int found = 0;

	for (unsigned int i = 0; i + 1 < back->count; i++)
		if (op[i].kind == MARK && op[i].value >= GAIN_LOW && op[i].value <= SHUTTER_HIGH) {
			op[i + 1].value = value[op[i].value - GAIN_LOW];
			found |= 1u << (op[i].value - GAIN_LOW);
		}
	if (found != 0x33)
		stop("the list back to live view is too old", found, back->count);
}

/* The registers with the address of a picture in the lists. Both of Sony's photos in a row have other ones there, and nothing else of the lists is different for it. */
enum { RAW_OUT = 0xf30023a0, RAW_IN = 0xf3102220, DEVELOPED_OUT = 0xf38912a0 };

/* The entries of "l" that write to the register "at" lead to the picture at "now". The first of them has its begin, the others keep how far behind it they are. */
static void photo_place(const struct list *l, unsigned int at, unsigned int now)
{
	struct op *op = (struct op *)l->op;
	unsigned int before = 0;

	for (unsigned int i = 0; i < l->count; i++)
		if (op[i].kind == 4 && op[i].at == at) {
			before = before ? before : op[i].value;
			op[i].value += now - before;
		}
	if (!before)
		stop("the photo's list has no place for the picture", at, now);
}

/* What a development does */
struct development {
	unsigned int photo;		/* its number, for ring.h */
	unsigned int raw, picture;	/* where it reads, and where it writes. picture 0: there is nothing to do */
	struct white white;
	int bends;			/* bend_tables for it */
	int last;			/* it is for the photo that was just taken, not for one before */
	volatile int *done;		/* of photo_file, for its photo. 0: nobody waits for it */
};
enum { PHOTO_FAILED = 2 };		/* in "done", instead of the address of the picture */

/* Give the colours of the next photo these gains, in all three lists. */
static void photo_white(const struct list *l, struct white w)
{
	struct op *op = (struct op *)l->op;

	for (unsigned int i = 0; i < l->count; i++)
		if (op[i].kind == 4 && white_value(op[i].at, w))
			op[i].value = white_value(op[i].at, w);
}

/* The develop list has the table for the shift across three times, once for each strip. */
static void photo_bend(const struct list *l)
{
	static int kept[3 * BEND_VALUES], was = BEND_ALL;
	struct op *op = (struct op *)l->op;
	int n = 0;

	if (was == bend_tables)
		return;
	for (unsigned int i = 0; i < l->count && n < 3 * BEND_VALUES; i++)
		if (op[i].kind == 4 && op[i].at - 0xf3894010 < 4 * BEND_VALUES) {
			if (was == BEND_ALL)
				kept[n] = op[i].value;
			op[i].value = bend_value(op[i].at, kept[n++], 0xf3894010);
		}
	was = bend_tables;
}

static int play_talks;	/* print how long each wait took */

#ifdef SIMULATE
static void op_write(const struct list *l, const struct op *o) { sim_op_write(l->op[0].value, o->kind, o->at, o->value, l->count - (o - l->op)); }
static int op_true(const struct list *l, const struct op *o) { return sim_op_true(l->op[0].value, o->at, o->value, o->kind == WAIT); }
#else
static void op_write(const struct list *l, const struct op *o)
{
	volatile unsigned int *reg = at(o->at);

	if (o->kind == 4)
		*reg = o->value;
	else if (o->kind == 2)
		*(volatile unsigned short *)((volatile char *)reg + (o->at & 2)) = o->value;
	else
		*((volatile unsigned char *)reg + (o->at & 3)) = o->value;
}

static int op_true(const struct list *l, const struct op *o)
{
	return ((*at(o->at) & o->value) != 0) == (o->kind == WAIT) || PRETEND;
}
#endif

/* Plays a list in small steps, so that live view, the talk with the power chip or another list can go on meanwhile. */
struct player {
	const struct list *list;	/* 0: there is nothing to play */
	unsigned int next, mark;	/* mark: the last one */
	unsigned int begin, base, from;	/* the list's time "from" was at "base", in ticks */
	unsigned int waits, since;	/* waits: it is in the middle of one */
	unsigned int patience;		/* us. A wait that takes longer has failed */
	unsigned int failed;		/* the number of the wait that never ended, or of the call that did not work */
	struct { unsigned int entry, took; } wait[64];
	unsigned int count;
};

static void player_begin(struct player *p, const struct list *l)
{
	memset(p, 0, sizeof(*p));
	p->list = l;
	p->patience = PATIENCE;
	p->from = l->op[0].us;
	p->begin = p->base = ticks();
}

/* After a failure only the entries behind the last wait are played, they switch the units off. */
static void player_fails(struct player *p)
{
	p->failed = p->next ? p->next : 1;
	p->next = p->next > p->list->last_wait ? p->next : p->list->last_wait;
	p->from = p->list->op[p->next++].us;
	p->base = ticks();
	p->waits = 0;
}

/* How many us from now the next entry comes, at the earliest */
static unsigned int player_rest(const struct player *p)
{
	unsigned int us = p->list->op[p->next].us, gone = (ticks() - p->base) / 2;

	return us > p->from + gone ? us - p->from - gone : 0;
}

/* Plays what is due, for at most so many us, and never waits. Returns 1 as long as there is more, 0 at the end. */
static int player_step(struct player *p, unsigned int most)
{
	unsigned int began = ticks();

	while (p->next < p->list->count) {
		const struct op *o = &p->list->op[p->next];
		unsigned int now = ticks();

		if ((now - began) / 2 >= most || (o->us > p->from && (now - p->base) / 2 < o->us - p->from))
			return 1;
		if (o->kind == MARK) {
			int more = 0;

			if (o->value >= CALLS && !p->failed) {
				more = play_call ? play_call(o->value) : o->value < STRIP_BEGINS ? -1 : 0;
				if (more > 0)
					return 1;
				if (more < 0) {
					player_fails(p);
					continue;
				}
				p->base = ticks();
				p->from = o->us;
			}
			p->mark = o->value;
		} else if (o->kind == WAIT || o->kind == CLEAR) {
			if (!p->waits)
				p->since = now;
			p->waits = 1;
			if (!op_true(p->list, o)) {
				if ((now - p->since) / 2 < p->patience)
					return 1;
				printf("entry %u: %08x is not %s %x\n", p->next, o->at, o->kind == WAIT ? "one of" : "without", o->value);
				player_fails(p);
				continue;
			}
			p->waits = 0;
			p->base = ticks();
			p->from = o->us;
			if (p->count < 64) {
				p->wait[p->count].entry = p->next;
				p->wait[p->count++].took = (p->base - p->since) / 2;
			}
		} else {
			op_write(p->list, o);
		}
		p->next++;
	}
	return 0;
}

static void player_tell(const struct player *p)
{
	printf("%u entries in %u us, waits:", p->list->count, (ticks() - p->begin) / 2);
	for (unsigned int i = 0; i < p->count; i++)
		printf(" %x&%x:%u", p->list->op[p->wait[i].entry].at, p->list->op[p->wait[i].entry].value, p->wait[i].took);
	printf("\n");
}

/* A whole list at once. Returns 0, or the number of the wait that never ended. */
static int play(const struct list *l)
{
	struct player p;

	player_begin(&p, l);
	while (player_step(&p, ~0u))
		;
	if (play_talks || p.failed)
		player_tell(&p);
	return p.failed;
}

/* Copy a file to memory that the picture units use. Returns its size. */
static unsigned int load_file(unsigned int to, const char *path)
{
	unsigned int *from = room(64 << 20), skip = to & 4095, size = read_all(path, from, 64 << 20);
	volatile unsigned int *p = picture_memory(to - skip, (skip + size + 4095) & ~4095u);

	for (unsigned int i = 0; i < size; i += 4)
		p[(skip + i) / 4] = from[i / 4];
	munmap(from, 64 << 20);
	return size;
}

#ifdef SIMULATE
static void request(void) { }
#else
/* Ask the front end for a picture, as live view does. It gives one for each request. */
static void request(void)
{
	int bank;

	for (int i = 0; i < 20; i++)	/* what the last picture left */
		front_end_event();
	bank = ~rd(FE_REQUEST) >> 4 & 1;
	if (!bank_ready(bank))
		stop("Sony's copy commands are not in memory", bank, 0);
	bank_load(bank);
	wr(FE_REQUEST, (rd(FE_REQUEST) & ~BANK_BITS) | bank << 4 | 1);
}
#endif

/* This memory is slow to read a word at a time. bytes: a multiple of 4. */
static void copy_lines(unsigned int *to, const volatile unsigned int *from, unsigned int bytes)
{
#ifdef __arm__
	for (; bytes >= 32; bytes -= 32)
		asm volatile("pld [%0, #128]\n\tldmia %0!, {r3-r6, r8-r10, r12}\n\tstmia %1!, {r3-r6, r8-r10, r12}" : "+r"(from), "+r"(to) : : "r3", "r4", "r5", "r6", "r8", "r9", "r10", "r12", "memory");
	for (; bytes; bytes -= 4)
		*to++ = *from++;
#else
	memcpy(to, (const void *)from, bytes);
#endif
}

#include "unbend.h"	/* before the next two, which read the picture through it */
#include "queue.h"
#include "hdr.h"

enum { HALF_ROW = (WIDTH / 2 + 15) & ~15 };

/* 16 lines of the picture as 8 with half of the points, each the mean of four. Points beyond the last one are the same as it, up to a whole number of blocks. */
static void half_lines(unsigned int *to, const unsigned int *from)
{
	for (int y = 0; y < 8; y++, from += WIDTH / 2) {
		const unsigned int *below = from + WIDTH / 2;

		for (unsigned int x = 0; x < WIDTH / 4; x++, from += 2, below += 2) {
			unsigned int colour = bytes02(from[0]) + bytes02(from[1]) + bytes02(below[0]) + bytes02(below[1]) + 0x20002, left = bytes13(from[0]) + bytes13(below[0]), right = bytes13(from[1]) + bytes13(below[1]);

			left = ((left & 0xffff) + (left >> 16) + 2) >> 2;
			right = ((right & 0xffff) + (right >> 16) + 2) >> 2;
			*to++ = (colour >> 2 & 0xff00ff) | left << 8 | right << 24;
		}
		for (unsigned int x = WIDTH / 4; x < HALF_ROW / 2; x++, to++)
			*to = (to[-1] & 0xff00ff) | (to[-1] >> 24) << 8 | (to[-1] >> 24) << 24;
	}
}

/* Eight finished lines of the file's picture, for queue.h. picture: where the hardware put it, "lines" of it are used */
static void lines_read(unsigned int *to, const volatile unsigned int *picture, unsigned int line, unsigned int lines)
{
	unbend_lines(to, picture, line, 8, lines);	/* first: all that finish_picture() found out belongs to straight lines */
	finish_band(to, picture, line, 8, lines);
}

static void lines_read_half(unsigned int *to, const volatile unsigned int *picture, unsigned int line, unsigned int lines)
{
	static unsigned int band[16 * WIDTH / 2];

	unbend_lines(band, picture, line * 2, 16, lines);
	finish_band(band, picture, line * 2, 16, lines);
	half_lines(to, band);
}

#include "medium.h"

/*
 * part_lines() with the photo's look. The look comes last: it is made for a straight picture of the right brightness and size, without noise that its contrast and sharpness would make stronger.
 * The sharpness of a line needs the ones above and below it, also at the ends of a piece. So this reads eight lines ahead, and picture_jpeg() gives the part eight more on both sides.
 */
static const unsigned int *part_styled(struct part *p, unsigned int line, unsigned int width)
{
	static unsigned int bands[2][8 * WIDTH / 2], above[WIDTH / 2], now;
	const unsigned int row = width / 2;	/* words */
	const int sharp = !!photo_style->sharp;
	unsigned int *here;

	if (!sharp || !p->styled) {
		if (sharp && line)
			memcpy(above, part_lines(p, line - 8) + 7 * row, row * 4);
		p->band = bands[now];
		part_lines(p, line);
		if (sharp && !line)
			memcpy(above, bands[now], row * 4);
		p->styled = 1;
	}
	here = bands[now];
	if (sharp) {
		now = !now;
		p->band = bands[now];
		if (line + 8 < p->high)
			part_lines(p, line + 8);
		else	/* nothing below the last one */
			memcpy(p->band, here + 7 * row, row * 4);
	}
	for (unsigned int i = 0; i < 8; i++)
		style_line(photo_style, here + i * row, here + i * row, sharp ? above : 0, i < 7 ? here + (i + 1) * row : p->band, width, line + i, p->high);
	return here;
}

/* Where the file goes: into memory, or into an open file if "file" is not 0 */
struct target { unsigned char *out; int file; unsigned int size, room; };

/* Returns 0 if there is no room for it. */
static int target_add(struct target *t, const unsigned char *from, unsigned int bytes)
{
	if (bytes > t->room - t->size)
		return 0;
	if (!t->file)
		memcpy(t->out + t->size, from, bytes);
	for (int n; t->file && bytes; bytes -= n, from += n, t->size += n) {
		n = write(t->file, from, bytes);
		if (n <= 0)
			return 0;
	}
	t->size += bytes;
	return 1;
}

/* For finish_cores(): blocks of the picture's memory */
static volatile struct making *making;
static void making_fresh(const volatile unsigned int *p, unsigned int from, unsigned int to) { part_fresh(making, from * PIECE, to * PIECE < HEIGHT ? to * PIECE : HEIGHT); }

/* One of the processes: makes pieces until there are no more. */
static void making_pieces(struct part *p, struct jpeg *j, unsigned char *rooms, unsigned int row)
{
	p->copy = p->copy == MAP_FAILED ? 0 : p->copy;
	part_begin(p);
	for (int n; (n = part_next(p)) >= 0;) {
		unsigned int end = (n + 1) * p->each < p->high ? (n + 1) * p->each : p->high;
		int last[3] = { 0 };

		j->out = rooms + n * PIECE_ROOM;
		j->room = PIECE_ROOM;
		j->size = j->bits = j->held = 0;
		for (unsigned int y = n * p->each; y < end; y += 8)
			jpeg_lines(j, (const unsigned char *)(photo_style ? part_styled(p, y, row) : part_lines(p, y)), row, 8, last);
		jpeg_end(j, n < (int)p->pieces - 1 ? 0xffd0 + (n & 7) : 0xffd9);
		__sync_synchronize();
		p->making->size[n] = j->size;
		wake(&p->making->size[n]);
	}
	part_end(p->place, p->number);
}

/*
 * The developed picture as a JPEG file. half: 1 for half of its width and height, 2 for the size M (medium.h), else all of it. place: what queue.h needs, or 0 if nobody else wants the picture's memory. Returns the size, or 0.
 * MAKERS processes make the pieces. This one meanwhile makes the small picture, which comes first in the file, and then puts each piece behind it as soon as it is there. So little is left to do when the last one is finished.
 */
static unsigned int picture_file(struct target *t, unsigned int quality, const struct exif *e, unsigned int lines, int half, volatile struct place *place)
{
	const int medium = half == 2, sharp = photo_style && photo_style->sharp;
	const unsigned int high = medium ? lines == LINES_16_9 ? MEDIUM_16_9 : MEDIUM_HEIGHT : half ? lines / 2 : lines, row = medium ? MEDIUM_WIDTH : half ? HALF_ROW : WIDTH, each = sharp ? 2 * PIECE : PIECE, pieces = (high + each - 1) / each;
	const volatile unsigned int *p = picture_cached(picture_at, PICTURE_SIZE);
	unsigned char *rooms = mmap(0, PIECES * PIECE_ROOM, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	static unsigned int band[8 * WIDTH / 2];
	static struct jpeg j;
	static unsigned char head[(64 << 10) + 1000], small[60000];
	static struct exif with;
	int child[MAKERS], status, good = 1;

	making = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (making == MAP_FAILED || rooms == MAP_FAILED)
		return 0;
	if (!p || picture_fresh(picture_at, 32)) {
		p = picture_memory(picture_at, (PICTURE_SIZE + 4095) & ~4095u);
		for (int i = 0; i < PIECES; i++)
			making->fresh[i] = 2;
	}
	p += (HEIGHT - lines) / 2 * (WIDTH / 2);
	if (finish.grain || finish.lift || finish.around)	/* these look at all of it before anything else happens */
		finish_cores(making_fresh, p, PIECES);
	finish_picture(p, lines);
	j = (struct jpeg){ .out = head, .room = sizeof(head) };
	jpeg_tables(&j, quality);
	struct part mine = { .place = place, .making = making, .read = medium ? lines_read_medium : half ? lines_read_half : lines_read, .picture = p, .lines = lines, .high = high, .pieces = pieces, .each = each, .more = sharp ? 8 : 0, .band = band };
	if (place)
		mine.copy = mmap(0, PICTURE_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	for (mine.number = 0; mine.number < MAKERS; mine.number++) {
		child[mine.number] = fork();
		if (child[mine.number])
			continue;
		making_pieces(&mine, &j, rooms, row);
		_exit(0);
	}
	if (e) {
		part_fresh(making, (HEIGHT - lines) / 2, lines < HEIGHT ? (HEIGHT + lines) / 2 + 24 : HEIGHT);
		with = *e;
		exif_small(&with, small, picture_small(p, lines, small, sizeof(small)));
	}
	part_end(place, MAKERS);
	jpeg_head(&j, medium ? MEDIUM_WIDTH : half ? WIDTH / 2 : WIDTH, high, quality, e ? &with : 0, row / 16 * (each / 8));
	good = j.size <= sizeof(head) && target_add(t, head, j.size);
	for (unsigned int n = 0; n < pieces && good; n++) {
		while (!making->size[n] && good) {
			int works = 0;

			sleep_while(&making->size[n], 0);
			for (int i = 0; i < MAKERS; i++)
				if (child[i] > 0 && waitpid(child[i], &status, WNOHANG)) {
					good &= !status;
					child[i] = 0;
				} else {
					works |= child[i] > 0;
				}
			good &= works || making->size[n];	/* the last ones can end right after the last piece */
		}
		__sync_synchronize();
		good = good && making->size[n] <= PIECE_ROOM && target_add(t, rooms + n * PIECE_ROOM, making->size[n]);
	}
	for (int i = 0; i < MAKERS; i++) {
		if (child[i] > 0 && !good)	/* they could wait for each other for ever */
			kill(child[i], 9);
		if (child[i] > 0)
			waitpid(child[i], &status, 0);
	}
	munmap(rooms, PIECES * PIECE_ROOM);
	munmap((void *)making, 4096);
	if (mine.copy && mine.copy != MAP_FAILED)
		munmap(mine.copy, PICTURE_SIZE);
	return good ? t->size : 0;
}

/* The same in memory */
static unsigned int picture_jpeg(unsigned char *out, unsigned int size, unsigned int quality, const struct exif *e, unsigned int lines, int half, volatile struct place *place)
{
	struct target t = { .out = out, .room = size };

	return picture_file(&t, quality, e, lines, half, place);
}

/* Run this process, and those that it starts later, on some of the cores only. A mask, bit 0 for the first core. */
static void use_cores(unsigned long mask)
{
	syscall(__NR_sched_setaffinity, 0, sizeof(mask), &mask);
}
