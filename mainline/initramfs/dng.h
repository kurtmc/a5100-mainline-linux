#pragma once
/*
 * The raw picture of the last photo as a DNG file. The includer has copy_lines, picture_memory and CORES (still.h, or a test).
 *
 * What the capture leaves in memory: 4024 lines of 3024 bytes, 4 bits a pixel, packed by the hardware. Nothing is corrected yet, the lists for the lens belong to the development. How it is packed was found from
 * pictures alone. A line is made of units that know nothing of each other: 8 bytes for 16 pixels, one number with the first bit highest. A pixel has 10 bits: black is 128, white 1023. Even lines are R G R G, odd ones G B G B.
 *   1 bit    1. In a few units of a photo, where no guess is good, it is 0: then 4 bits for each pixel follow and nothing else, for pixel 8 only 3.
 *   size s   1: as in the unit above. Or 0 and three bits r: r, or r + 1 from the size above on. The lowest s bits of a pixel come later.
 *   mode m   the same way. It says which neighbours make the guess for a pixel (raw_guess).
 *   16 codes for the differences from the guesses, in units of 1 << s: n zeros, then n + 1 bits (Exp-Golomb)
 *   the rest the lowest bits, the higher ones of all pixels first, from both ends of the unit to its middle, until the 8 bytes are full. What has no room any more is taken as half: one of the two middle values, by rules that the code has.
 * Above the first line everything counts as 512.
 *
 * In the file the pixels are packed without loss in the way that DNG programs know (lossless JPEG), in tiles: each core works on some. A tile goes to the file as soon as it is ready, because the file is in memory, too.
 */
#include "jpeg.h"
#include "white.h"

#ifndef RAW_ACROSS			/* a test makes smaller ones */
#define RAW_ACROSS	8		/* tiles */
#define RAW_LINES	4024
#define RAW_WIDE	6000		/* the photo in it */
#define RAW_HIGH	4000
#define RAW_STRIDE	3024		/* bytes. The last 24 of 6048 columns are no picture, 8 more would not fill a unit */
#endif
#define RAW_AT		0x97800000u

enum { RAW_UNITS = 47, RAW_TILE = RAW_UNITS * 16, RAW_DOWN = 1008, RAW_ROWS = (RAW_LINES + RAW_DOWN - 1) / RAW_DOWN, RAW_TILES = RAW_ACROSS * RAW_ROWS, RAW_EDGE = 12, RAW_ROOM = RAW_TILE * RAW_DOWN * 2, RAW_BLACK = 512 };

/* All lines of a tile's width: what the units need from the ones above. A unit's 16 pixels have room for 4 neighbours on each side. */
struct raw_column { unsigned char size[RAW_UNITS], mode[RAW_UNITS]; short line[3][RAW_UNITS][4 + 16 + 4]; };

static void raw_begin(struct raw_column *c)
{
	memset(c, 0, sizeof(*c));
	for (short *p = (short *)c->line; p < (short *)(c->line + 3); p++)
		*p = 512;
}

/* The guesses from the line above, a, and the one above that, b. odd: the line has green pixels first. Modes 0 and 8 also take the pixel to the left, the caller knows that one. */
static inline void raw_guess(int *q, const short *a, const short *b, unsigned int mode, int odd)
{
#define GREEN(guess) for (int j = !odd; j < 16; j += 2) q[j] = (guess)
#define OTHER(guess) for (int j = odd; j < 16; j += 2) q[j] = (guess)
	switch (mode) {
	case 0: GREEN((a[j - 1] + a[j + 1]) >> 1); break;
	case 1: GREEN((a[j - 3] + a[j - 1] + a[j + 1] + a[j + 3] + 2) >> 2); OTHER((b[j - 4] + b[j - 2] + b[j] + b[j + 2] + 2) >> 2); break;
	case 2: GREEN(a[j + 1]); OTHER(b[j + 2]); break;
	case 3: GREEN(a[j + 1]); OTHER((b[j] + b[j + 2]) >> 1); break;
	case 4: GREEN((a[j - 1] + a[j + 1]) >> 1); OTHER(b[j]); break;
	case 5: GREEN(a[j - 1]); OTHER((b[j - 2] + b[j]) >> 1); break;
	case 6: GREEN(a[j - 1]); OTHER(b[j - 2]); break;
	case 7: GREEN(j & 2 ? (a[j - 3] + a[j - 1]) >> 1 : a[j - 1]); OTHER(b[j - 4]); break;
	}
#undef GREEN
#undef OTHER
}

/* A neighbour that would be left of the unit: the first pixel of its colour. In mode 1 the one 8 places further right. */
static inline void raw_left(short *x, unsigned int mode)
{
	int from = mode == 1 ? 4 : 0;

	x[-4] = x[from]; x[-3] = x[from + 1];
	from = mode == 1 ? 6 : 0;
	x[-2] = x[from]; x[-1] = x[from + 1];
}

/* One unit. high, low: its 8 bytes. to: its pixels, a and b: the ones above. */
static inline void raw_unit(unsigned int high, unsigned int low, unsigned char *size, unsigned char *mode, short *to, short *a, short *b, int odd)
{
	unsigned int s, m, n, left = 64;
	int q[16], d[16], mask, lower;
#define NEXT(n) (high = high << (n) | low >> (32 - (n)), low <<= (n), left -= (n))
#define NAME(v) do { if (high >> 31) NEXT(1); else { unsigned int r_ = high >> 28; v = r_ + (r_ >= v); NEXT(4); } } while (0)

	if (!(high >> 31)) {
		NEXT(1);
		for (int j = 0; j < 16; j++) {
			unsigned int n = j == 8 ? 3 : 4, v = high >> (32 - n);

			to[j] = (v << (10 - n)) + (512 >> n) - (j < 2 || v & 1);	/* the lower or the upper of the two middle values, here too */
			NEXT(n);
		}
		goto done;
	}
	NEXT(1);
	s = *size;
	m = *mode;
	NAME(s);
	NAME(m);
	*size = s;
	*mode = m;
	for (int j = 0; j < 16; j++) {
		unsigned int zeros = __builtin_clz(high | 0x10000), v = (high >> (31 - 2 * zeros)) - 1;	/* a real picture has 10 zeros at most */

		d[j] = (int)(v >> 1) ^ -(int)(v & 1);
		NEXT(2 * zeros + 1);
	}
	/* The bits that are known, for up to three of the s bits of each pixel, then 16 ones: a pixel's first unknown bit. So what is not known counts as half. In sixteenths, because a pixel without unknown bits has its one there, too. */
	left = left > 47 ? 0 : left;	/* above that: no real picture */
	lower = left & 2 ? 8 : 0;
	n = left > 16 * s ? 16 * s : left;
	if (n < 32) {
		low = n > 16 ? ~0u << (48 - n) : 0;
		high = (high & ~(~0u >> n)) | (~0u >> n & (n > 16 ? ~0u : ~0u << (16 - n)));
	} else {
		low = (low & ~(~0u >> (n - 32))) | (~0u >> (n - 32) & ~0u << (48 - n));
	}
#define BITS(k, j) do {												\
		unsigned int w_ = (high >> (15 - (k)) & 0x10001) << 2 | (low >> (15 - (k)) & 0x10001);		\
		int v_ = d[j];											\
														\
		/* of the two middle values the lower one if the difference is above 0 */			\
		d[j] = ((v_ << (s + 4)) + (int)(((w_ | w_ >> 15) & 15) << s) - (v_ > 0 ? 8 : v_ ? 0 : lower)) >> 4;	\
	} while (0)
	BITS(0, 0); BITS(1, 15); BITS(2, 1); BITS(3, 14); BITS(4, 2); BITS(5, 13); BITS(6, 3); BITS(7, 12);
	BITS(8, 4); BITS(9, 11); BITS(10, 5); BITS(11, 10); BITS(12, 6); BITS(13, 9); BITS(14, 7); BITS(15, 8);
#undef BITS
	raw_left(a, m);
	raw_left(b, m);
	raw_guess(q, a, b, m, odd);
	mask = -(1 << s);
#define PUT(guess) do { int v_ = ((guess) & mask) + d[j]; to[j] = (unsigned int)v_ <= 1023 ? v_ : v_ < 0 ? 0 : 1023; } while (0)
	if (m && m < 8) {
		for (int j = 0; j < 16; j++)
			PUT(q[j]);
	} else {
		if (m) {
			q[!odd] = a[odd];
			for (int j = !odd; j < 16; j += 2)
				PUT(j > 1 ? to[j - 2] : q[j]);
		} else {
			for (int j = !odd; j < 16; j += 2)
				PUT(q[j]);
		}
		for (int j = odd; j < 16; j += 2)
			PUT(j > 1 ? to[j - 2] : b[j]);
	}
#undef PUT
done:
	for (int j = 16; j < 20; j++)
		to[j] = to[j - 4];
#undef NEXT
#undef NAME
}

/* Line y of a column of tiles, from memory. Its pixels are in c->line[y % 3] then. The two lines before it have to be done. */
static void raw_line(struct raw_column *c, const unsigned int *from, unsigned int y)
{
	unsigned int now = y - y / 3 * 3;

	for (int u = 0; u < RAW_UNITS; u++, from += 2)
		raw_unit(from[1], from[0], c->size + u, c->mode + u, c->line[now][u] + 4, c->line[now ? now - 1 : 2][u] + 4, c->line[now == 2 ? 0 : now + 1][u] + 4, y & 1);
}

/* A number of the picture in 14 bits, with 512 for black. The capture has a curve with these corners: 0xf301052c to 0xf3010538 in front of 0xf311022c to 0xf3110238 of the development, whose input is 16 times this number. Lamps keep their colour from dark to bright with it. */
static unsigned int raw_linear(unsigned int v)
{
	return v < 256 ? v * 4 : v < 512 ? 1024 + (v - 256) * 8 : v < 704 ? 3072 + (v - 512) * 16 : 6144 + (v - 704) * 32;
}

/* How many codes of each length, then the sizes of a difference that they are for. The best ones for the raw pictures of three photos, at most 3% longer than with a table for each. */
static const unsigned char raw_codes[16 + 11] = { 0, 2, 3, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 4, 5, 0, 3, 6, 2, 1, 7, 8, 9, 10 };

/* For each difference from -1023 to 1023: its bits, and below them how many. */
static void raw_table(unsigned int *t)
{
	unsigned int code[16];

	jpeg_codes(raw_codes, code);
	for (int d = -1023; d < 1024; d++) {
		unsigned int n = d ? 32 - __builtin_clz(d < 0 ? -d : d) : 0;

		t[1023 + d] = code[15 - n] | (((d >> 31) + d) & ((1u << n) - 1)) << 5;
	}
}

/* Two pixels are a point with two values, each guessed from the point to its left. */
static void raw_tile_head(struct jpeg *j)
{
	static const unsigned char head[] = { 0xff, 0xd8, 0xff, 0xc3, 0, 14, 10, RAW_DOWN >> 8, RAW_DOWN & 255, RAW_TILE / 2 >> 8, RAW_TILE / 2 & 255, 2, 0, 0x11, 0, 1, 0x11, 0, 0xff, 0xc4, 0, 3 + sizeof(raw_codes), 0 },
		scan[] = { 0xff, 0xda, 0, 10, 2, 0, 0, 1, 0, 1, 0, 0 };

	j->size = j->bits = j->held = 0;
	for (unsigned int i = 0; i < sizeof(head); i++)
		jpeg_byte(j, head[i]);
	for (unsigned int i = 0; i < sizeof(raw_codes); i++)
		jpeg_byte(j, raw_codes[i]);
	for (unsigned int i = 0; i < sizeof(scan); i++)
		jpeg_byte(j, scan[i]);
}

/* first: the first two pixels of the line above */
static void raw_pack(struct jpeg *j, const unsigned int *table, const short (*line)[24], int *first)
{
	int p0 = first[0], p1 = first[1];
	const unsigned int *t = table + 1023;
	unsigned int bits = j->bits, space = 32 - j->held;

	first[0] = line[0][4];
	first[1] = line[0][5];
	for (int u = 0; u < RAW_UNITS; u++)
		for (const short *x = line[u] + 4, *end = x + 16; x < end; x += 2) {
			unsigned int v0 = t[x[0] - p0], v1 = t[x[1] - p1];

			p0 = x[0];
			p1 = x[1];
			jpeg_put(j, &bits, &space, v0 >> 5, v0 & 31);
			jpeg_put(j, &bits, &space, v1 >> 5, v1 & 31);
		}
	j->bits = bits;
	j->held = 32 - space;
}

struct dng_picture { const unsigned char *jpeg; unsigned int size, width, height; };

/* What jpeg_head() has written: the details, two tables, then the size */
static struct dng_picture dng_picture(const unsigned char *jpeg, unsigned int size)
{
	const unsigned char *frame = jpeg + 4 + (jpeg[4] << 8 | jpeg[5]) + 2 * 69;

	return size ? (struct dng_picture){ jpeg, size, frame[7] << 8 | frame[8], frame[5] << 8 | frame[6] } : (struct dng_picture){ jpeg };
}

struct dng_shared { unsigned int next, end, at[RAW_TILES], size[RAW_TILES]; };

static int dng_put(int fd, unsigned int at, const void *from, unsigned int size)
{
	int n;

	if (lseek(fd, at, SEEK_SET) != (off_t)at)
		return -1;
	for (; size && (n = write(fd, from, size)) > 0; size -= n)
		from = (const char *)from + n;
	return size ? -1 : 0;
}

/* One core's work: columns of tiles, until none is left. Returns 0 if all of them are in the file. */
static int dng_columns(const char *path, const volatile unsigned int *raw, struct dng_shared *s)
{
	static unsigned int table[2047], from[RAW_UNITS * 2 + 8];
	static struct raw_column c;
	static struct jpeg j;
	int fd = open(path, O_WRONLY), n;

	j.out = mmap(0, RAW_ROOM, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	j.room = RAW_ROOM;
	if (fd < 0 || j.out == MAP_FAILED)
		return 1;
	raw_table(table);
	while ((n = __sync_fetch_and_add(&s->next, 1)) < RAW_ACROSS) {
		raw_begin(&c);
		for (unsigned int y = 0, row = 0; row < RAW_ROWS; row++) {
			int first[2] = { 512, 512 };

			raw_tile_head(&j);
			for (unsigned int i = 0; i < RAW_DOWN; i++, y++) {
				if (y < RAW_LINES) {
					copy_lines(from, raw + (y * RAW_STRIDE + n * RAW_UNITS * 8) / 4, (RAW_UNITS * 8 + 31) & ~31);
					raw_line(&c, from, y);
					raw_pack(&j, table, c.line[y - y / 3 * 3], first);
				} else {		/* below the picture: all as the first pixels of the line above */
					static const short same[RAW_UNITS][24];

					first[0] = first[1] = 0;
					raw_pack(&j, table, same, first);
				}
			}
			jpeg_end(&j, 0xffd9);
			if (j.size > j.room)
				return 1;
			s->size[row * RAW_ACROSS + n] = j.size;
			s->at[row * RAW_ACROSS + n] = __sync_fetch_and_add(&s->end, (j.size + 1) & ~1u);
			if (dng_put(fd, s->at[row * RAW_ACROSS + n], j.out, j.size))
				return 1;
		}
	}
	return close(fd);
}

/* The first part of the file: what everything is and where. "e" keeps its place at the beginning, so the places that it names stay right, and the first list takes over its entries. */
enum { DNG_LISTS = sizeof(((struct exif *)0)->byte), DNG_RAW = DNG_LISTS + 512, DNG_PREVIEW = DNG_RAW + 512, DNG_DATA = DNG_PREVIEW + 256, DNG_HEAD = 8192 };
enum { BYTE = 1, TEXT, SHORT, LONG, RATIO, SIGNED_RATIO = 10 };
struct dng { unsigned char byte[DNG_HEAD]; unsigned int list, count, data; };

static void dng_list(struct dng *d, unsigned int at) { d->list = at; d->count = 0; }

/* The numbers of a ratio follow each other. A list has its tags in rising order. */
static void dng_add(struct dng *d, unsigned int tag, unsigned int type, unsigned int count, const unsigned int *values)
{
	unsigned int each = type == SHORT ? 2 : type == LONG || type >= RATIO ? 4 : 1, n = type >= RATIO ? 2 * count : count, to = d->list + 2 + 12 * d->count + 8;

	exif_put(d->byte + d->list, ++d->count, 2);
	exif_put(d->byte + to - 8, tag, 2);
	exif_put(d->byte + to - 6, type, 2);
	exif_put(d->byte + to - 4, count, 4);
	if (n * each > 4) {
		exif_put(d->byte + to, d->data, 4);
		to = d->data;
		d->data += (n * each + 3) & ~3u;
	}
	for (unsigned int i = 0; i < n; i++)
		exif_put(d->byte + to + i * each, values[i], each);
}
#define DNG(d, tag, type, ...) do { const unsigned int v_[] = { __VA_ARGS__ }; dng_add(d, tag, type, sizeof(v_) / sizeof(*v_) / (type >= RATIO ? 2 : 1), v_); } while (0)

static void dng_from(struct dng *d, const struct exif *e, unsigned int tag)
{
	for (unsigned int i = 0; e->size && i < e->byte[8]; i++) {
		const unsigned char *entry = e->byte + 10 + 12 * i;

		if ((entry[0] | entry[1] << 8) != tag)
			continue;
		memcpy(d->byte + d->list + 2 + 12 * d->count, entry, 12);
		exif_put(d->byte + d->list, ++d->count, 2);
	}
}

/* A JPEG file, in a list of its own or in the first one with "more" */
static void dng_jpeg(struct dng *d, const struct dng_picture *p, unsigned int at, const struct exif *more)
{
	DNG(d, 0xfe, LONG, 1);	/* a smaller copy */
	DNG(d, 0x100, LONG, p->width);
	DNG(d, 0x101, LONG, p->height);
	DNG(d, 0x102, SHORT, 8, 8, 8);
	DNG(d, 0x103, SHORT, 7);
	DNG(d, 0x106, SHORT, 6);
	if (more) {
		dng_from(d, more, 0x10f);
		dng_from(d, more, 0x110);
	}
	DNG(d, 0x111, LONG, at);
	DNG(d, 0x112, SHORT, 1);
	DNG(d, 0x115, SHORT, 3);
	DNG(d, 0x116, LONG, p->height);
	DNG(d, 0x117, LONG, p->size);
	DNG(d, 0x11c, SHORT, 1);
	if (more) {
		dng_from(d, more, 0x131);
		dng_from(d, more, 0x132);
		DNG(d, 0x14a, LONG, DNG_RAW, DNG_PREVIEW);
	}
	DNG(d, 0x212, SHORT, 2, 1);
	if (more)
		dng_from(d, more, 0x8769);
}

static void dng_head(struct dng *d, const struct exif *e, struct white w, int brighter, unsigned int lines, const struct dng_picture *small, const struct dng_picture *preview, const struct dng_shared *s)
{
	static const char name[] = "Sony ILCE-5100";
	unsigned int curve[1024], text[sizeof(name)];

	memset(d, 0, sizeof(*d));
	memcpy(d->byte, e->byte, e->size);
	memcpy(d->byte, "II*\0", 4);
	exif_put(d->byte + 4, DNG_LISTS, 4);
	d->data = DNG_DATA;
	for (unsigned int i = 0; i < sizeof(name); i++)
		text[i] = name[i];
	for (unsigned int i = 0; i < 1024; i++)
		curve[i] = raw_linear(i);

	dng_list(d, DNG_LISTS);
	dng_jpeg(d, small, DNG_HEAD, e);
	DNG(d, 0xc612, BYTE, 1, 4, 0, 0);
	DNG(d, 0xc613, BYTE, 1, 1, 0, 0);
	dng_add(d, 0xc614, TEXT, sizeof(name), text);
	/* From XYZ to the sensor's colours, times 10000: LibRaw's matrix for the ILCE-5100 and its family (src/tables/colordata.cpp) */
	DNG(d, 0xc621, SIGNED_RATIO, 5991, 10000, -1456, 10000, -455, 10000, -4764, 10000, 12135, 10000, 2980, 10000, -707, 10000, 1425, 10000, 6701, 10000);
	DNG(d, 0xc628, RATIO, WHITE_1, w.red, 1, 1, WHITE_1, w.blue);
	DNG(d, 0xc62a, SIGNED_RATIO, brighter, 384);	/* programs make the picture so many stops brighter */
	DNG(d, 0xc65a, SHORT, 21);	/* the matrix is for daylight, D65 */

	dng_list(d, DNG_RAW);
	DNG(d, 0xfe, LONG, 0);
	DNG(d, 0x100, LONG, RAW_ACROSS * RAW_TILE);
	DNG(d, 0x101, LONG, RAW_LINES);
	DNG(d, 0x102, SHORT, 10);
	DNG(d, 0x103, SHORT, 7);
	DNG(d, 0x106, SHORT, 32803);	/* one colour a pixel */
	DNG(d, 0x115, SHORT, 1);
	DNG(d, 0x11c, SHORT, 1);
	DNG(d, 0x142, LONG, RAW_TILE);
	DNG(d, 0x143, LONG, RAW_DOWN);
	dng_add(d, 0x144, LONG, RAW_TILES, s->at);
	dng_add(d, 0x145, LONG, RAW_TILES, s->size);
	DNG(d, 0x828d, SHORT, 2, 2);
	DNG(d, 0x828e, BYTE, 0, 1, 1, 2);	/* red, green, green, blue */
	dng_add(d, 0xc618, SHORT, 1024, curve);
	DNG(d, 0xc61a, LONG, RAW_BLACK);
	DNG(d, 0xc61d, LONG, raw_linear(1023));
	DNG(d, 0xc61f, LONG, RAW_EDGE, RAW_EDGE);
	DNG(d, 0xc620, LONG, RAW_WIDE, RAW_HIGH);
	if (lines < RAW_HIGH)	/* 16:9: all of the picture is there, but this is what the photographer saw */
		DNG(d, 0xc7b5, RATIO, (RAW_HIGH - lines) / 2, RAW_HIGH, 0, 1, (RAW_HIGH + lines) / 2, RAW_HIGH, 1, 1);

	dng_list(d, DNG_PREVIEW);
	dng_jpeg(d, preview, DNG_HEAD + ((small->size + 1) & ~1u), 0);
}

/* Write the file. raw: the picture in memory. brighter: what the sensor's gain could not do, in steps of light.h (384 are a stop). lines: how many of the picture the photographer wanted.
 * jpeg: the finished photo, for programs that only show it. It comes from picture_jpeg() with the same "e", so exif_small() has put the small one into its head. Returns the file's size, or 0. */
static unsigned int dng_write(const char *path, const volatile unsigned int *raw, const struct exif *e, struct white w, int brighter, unsigned int lines, const unsigned char *jpeg, unsigned int jpeg_size)
{
	const unsigned char *inside = jpeg + 12 + e->size + 42, *end = jpeg + 4 + (jpeg[4] << 8 | jpeg[5]);
	const struct dng_picture whole = dng_picture(jpeg, jpeg_size), less = dng_picture(inside, end > inside ? end - inside : 0), *small = &less, *preview = &whole;
	struct dng_shared *s = mmap(0, sizeof(*s), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	static struct dng d;
	unsigned int at = DNG_HEAD + ((small->size + 1) & ~1u), size;
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644), child[CORES], status, bad = 0;

	if (fd < 0 || s == MAP_FAILED)
		return 0;
	s->end = at + ((preview->size + 1) & ~1u);
	for (int n = 0; n < CORES; n++) {
		child[n] = fork();
		if (!child[n])
			_exit(dng_columns(path, raw, s));
	}
	for (int n = 0; n < CORES; n++)
		bad |= child[n] < 0 || waitpid(child[n], &status, 0) != child[n] || status;
	dng_head(&d, e, w, brighter, lines, small, preview, s);
	bad |= dng_put(fd, 0, d.byte, DNG_HEAD) || dng_put(fd, DNG_HEAD, small->jpeg, small->size) || dng_put(fd, at, preview->jpeg, preview->size) || close(fd);
	size = s->end;
	munmap(s, sizeof(*s));
	return bad ? 0 : size;
}
