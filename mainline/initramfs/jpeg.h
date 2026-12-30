#pragma once
/*
 * A small baseline JPEG writer for the pictures of the camera's output unit: U Y V Y, two bytes a pixel. Keeps their 4:2:2 colour. Only whole numbers and no divisions, the camera's processor has no instruction for either.
 * The tables are the example tables of the JPEG standard (ITU T.81, annex K).
 * jpeg_write makes a whole file. For a big picture jpeg_head, jpeg_lines and jpeg_end make it in parts, so that each core can do one.
 */
#include "divide.h"
#include "exif.h"

static const unsigned char jpeg_order[64] = { 0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };
static const unsigned char jpeg_quant[2][64] = {
	{ 16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51, 87, 80, 62,
	  18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99 },
	{ 17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
	  99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99 },
};
/* Huffman tables: how many codes of each length 1 to 16, then their symbols */
static const unsigned char jpeg_dc[2][28] = {
	{ 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 },
	{ 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 },
};
static const unsigned char jpeg_ac[2][178] = {
	{ 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d,
	  0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0,
	  0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
	  0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
	  0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5,
	  0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
	  0xf9, 0xfa },
	{ 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77,
	  0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0,
	  0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
	  0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
	  0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
	  0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
	  0xf9, 0xfa },
};

struct jpeg {
	unsigned char *out;
	unsigned int size, room, bits, held;	/* bits: not written yet, held: how many */
	unsigned char quant[2][64];
	/* What jpeg_two needs for each place in the file: */
	int inverse[2][64];		/* 2^30 / quant / the factor that jpeg_eight leaves in the value */
	struct { unsigned int once, twice; } bound[2][64];	/* values from -once to once are rounded to 0. Two of them in a word */
	unsigned int dc[2][16], ac[2][256];	/* codes with room for the value's bits behind them, << 5, and how many bits that is together */
};

static void jpeg_byte(struct jpeg *j, unsigned int v)
{
	if (j->size < j->room)
		j->out[j->size] = v;
	j->size++;
}

static void jpeg_word(struct jpeg *j, unsigned int v)
{
	jpeg_byte(j, v >> 8);
	jpeg_byte(j, v & 255);
}

/* 32 bits of the picture. A byte 0xff gets a 0 behind it, or it would be the start of a mark. */
static void jpeg_flush(struct jpeg *j, unsigned int w)
{
	if (((~w - 0x01010101) & w & 0x80808080) || j->size + 4 > j->room) {
		for (int i = 24; i >= 0; i -= 8) {
			jpeg_byte(j, w >> i & 255);
			if ((w >> i & 255) == 255)
				jpeg_byte(j, 0);
		}
		return;
	}
	w = __builtin_bswap32(w);
	__builtin_memcpy(j->out + j->size, &w, 4);
	j->size += 4;
}

/* v: the next "size" bits, at most 26. bits, space: j->bits and 32 - j->held, which stay in registers while there is much to write */
static inline __attribute__((always_inline)) void jpeg_put(struct jpeg *j, unsigned int *bits, unsigned int *space, unsigned int v, unsigned int size)
{
	if (size < *space) {
		*bits = *bits << size | v;
		*space -= size;
		return;
	}
	jpeg_flush(j, *bits << *space | v >> (size - *space));
	*bits = v;	/* the bits that are written already are pushed out later */
	*space += 32 - size;
}

/* The lower four bits of a symbol are the number of bits that follow its code, "more". The others are the number of zeros before the value. code: its places are in the order of the zeros in front of a value in 32 bits, so 16 - more */
static void jpeg_codes(const unsigned char *table, unsigned int *code)
{
	const unsigned char *symbol = table + 16;
	unsigned int next = 0;

	for (int n = 1; n <= 16; n++, next <<= 1)
		for (int i = 0; i < table[n - 1]; i++, symbol++)
			code[*symbol ^ 15] = next++ << (*symbol & 15) << 5 | (n + (*symbol & 15));
}

/* The processor has instructions for two numbers of 16 bits in one word. Here they are, and what they do for the tests on a PC. */
#ifdef __arm__
#define JPEG_OP(type, name, instruction) static inline type name(unsigned int a, unsigned int b) { type r; asm(instruction " %0, %1, %2" : "=r"(r) : "r"(a), "r"(b)); return r; }
#define JPEG_TIMES(name, instruction) static inline int name(int k, unsigned int a, int c) { int r; asm(instruction " %0, %1, %2, %3" : "=r"(r) : "r"(k), "r"(a), "r"(c)); return r; }
JPEG_OP(unsigned int, add2, "sadd16") JPEG_OP(unsigned int, sub2, "ssub16") JPEG_OP(unsigned int, over2, "uqsub16")
JPEG_TIMES(low_times, "smlawb") JPEG_TIMES(high_times, "smlawt")
static inline unsigned int bytes02(unsigned int w) { unsigned int r; asm("uxtb16 %0, %1" : "=r"(r) : "r"(w)); return r; }
static inline unsigned int bytes13(unsigned int w) { unsigned int r; asm("uxtb16 %0, %1, ror #8" : "=r"(r) : "r"(w)); return r; }
#else
#define LOW(w) ((short)(w))
#define HIGH(w) ((short)((w) >> 16))
static inline unsigned int add2(unsigned int a, unsigned int b) { return ((a + b) & 0xffff) | ((a >> 16) + (b >> 16)) << 16; }
static inline unsigned int sub2(unsigned int a, unsigned int b) { return ((a - b) & 0xffff) | ((a >> 16) - (b >> 16)) << 16; }
/* a - b, or 0 if that is less */
static inline unsigned int over2(unsigned int a, unsigned int b) { return ((a & 0xffff) > (b & 0xffff) ? (a & 0xffff) - (b & 0xffff) : 0) | (a >> 16 > b >> 16 ? (a >> 16) - (b >> 16) : 0) << 16; }
/* one of the two numbers times k / 65536, and c */
static inline int low_times(int k, unsigned int a, int c) { return (int)((long long)k * LOW(a) >> 16) + c; }
static inline int high_times(int k, unsigned int a, int c) { return (int)((long long)k * HIGH(a) >> 16) + c; }
static inline unsigned int bytes02(unsigned int w) { return w & 0xff00ff; }
static inline unsigned int bytes13(unsigned int w) { return w >> 8 & 0xff00ff; }
#endif
#define PAIR(low, high) ((unsigned int)(low) | (unsigned int)(high) << 16)
#define JOIN(low, high) (((unsigned int)(low) & 0xffff) | (unsigned int)(high) << 16)

/*
 * The cosine transform of 8 values, by Arai, Agui and Nakajima: it leaves a factor in each value, and jpeg_tables() puts that into the divisor. Every word has the values of two blocks, so this makes two transforms at once.
 * No value needs more than 16 bits: the largest one, after both directions, is 64 times twice a pixel. round: 0 and 1 in turn, because the products are rounded down.
 */
static inline __attribute__((always_inline)) void jpeg_eight(unsigned int *p, int step, int round)
{
	const int c4 = 46341, c6 = 25080, c2 = 60547;	/* cos(k pi / 16) * 65536 */
	unsigned int s0 = add2(p[0], p[7 * step]), d0 = sub2(p[0], p[7 * step]), s1 = add2(p[step], p[6 * step]), d1 = sub2(p[step], p[6 * step]);
	unsigned int s2 = add2(p[2 * step], p[5 * step]), d2 = sub2(p[2 * step], p[5 * step]), s3 = add2(p[3 * step], p[4 * step]), d3 = sub2(p[3 * step], p[4 * step]);
	unsigned int outer = add2(s0, s3), inner = add2(s1, s2), a, b, c, z;

	p[0] = add2(outer, inner);
	p[4 * step] = sub2(outer, inner);
	outer = sub2(s0, s3);
	inner = add2(sub2(s1, s2), outer);
	z = JOIN(low_times(c4, inner, round), high_times(c4, inner, round));
	p[2 * step] = add2(outer, z);
	p[6 * step] = sub2(outer, z);
	a = add2(d3, d2);
	b = add2(d2, d1);
	c = add2(d1, d0);
	z = JOIN(low_times(c4, b, round), high_times(c4, b, round));
	outer = add2(d0, z);
	inner = sub2(d0, z);
	z = JOIN(low_times(c2, c, low_times(c6, a, 1)), high_times(c2, c, high_times(c6, a, 1)));
	p[step] = add2(outer, z);
	p[7 * step] = sub2(outer, z);
	z = JOIN(low_times(c2, a, low_times(-c6, c, 1)), high_times(c2, a, high_times(-c6, c, 1)));
	p[5 * step] = add2(inner, z);
	p[3 * step] = sub2(inner, z);
}

/* One block. list: its values that are not 0, each with its place << 16, and then a 0 */
static void jpeg_block(struct jpeg *j, const int *list, int colour, int *last)
{
	const unsigned int *codes = j->ac[colour];
	unsigned int bits = j->bits, space = 32 - j->held;
	int one = *list, at = 1, n = 0;

/* The lower five bits of a code in the tables: how many bits it and what it has room for are */
#define PUT(code) jpeg_put(j, &bits, &space, (code) >> 5, (code) & 31)
/* A value n that is not 0. The bits of a negative one are those of n - 1. */
#define PUT_VALUE(table) do {									\
		unsigned int empty = __builtin_clz(n < 0 ? -n : n), code = (table)[(int)empty - 17];	\
		jpeg_put(j, &bits, &space, (unsigned int)(n + (n >> 31)) << empty >> empty | code >> 5, code & 31);	\
	} while (0)
	if (one && one < 1 << 16) {	/* the first place */
		n = (short)one;
		one = *++list;
	}
	n -= *last;
	*last += n;
	if (n)
		PUT_VALUE(j->dc[colour]);
	else
		PUT(j->dc[colour][15]);
	for (; one; one = *++list) {
		int zeros = (one >> 16) - at;

		at = (one >> 16) + 1;
		n = (short)one;
		for (; zeros > 15; zeros -= 16)
			PUT(codes[0xff]);
		PUT_VALUE(codes + zeros * 16);
	}
	if (at < 64)
		PUT(codes[15]);
	j->bits = bits;
	j->held = 32 - space;
#undef PUT
#undef PUT_VALUE
}

/* t: two blocks of twice the pixels, line by line. The lower half of each word belongs to the first one. last, other: what jpeg_block keeps for each of them */
static void jpeg_two(struct jpeg *j, unsigned int *t, int colour, int *last, int *other)
{
	const int *inverse = j->inverse[colour];
	int first[65], second[65], *one = first, *two = second, n;

	for (int i = 0; i < 8; i++)
		jpeg_eight(t + i, 8, i & 1);
	for (int i = 0; i < 8; i++)
		jpeg_eight(t + i * 8, 1, i & 1);
	t[0] = sub2(t[0], 0x40004000);	/* as if the pixels were -128 to 127 */
#define LOOK(i, k) do {									\
		unsigned int w = t[k];							\
		if (over2(add2(w, j->bound[colour][i].once), j->bound[colour][i].twice)) {	\
			n = low_times(inverse[i], w, 1 << 13) >> 14;			\
			if (n)								\
				*one++ = (i) << 16 | (n & 0xffff);			\
			n = high_times(inverse[i], w, 1 << 13) >> 14;			\
			if (n)								\
				*two++ = (i) << 16 | (n & 0xffff);			\
		}									\
	} while (0)
	/* the place in the file, and in the block: jpeg_order */
	LOOK(0, 0); LOOK(1, 1); LOOK(2, 8); LOOK(3, 16); LOOK(4, 9); LOOK(5, 2); LOOK(6, 3); LOOK(7, 10); LOOK(8, 17); LOOK(9, 24); LOOK(10, 32); LOOK(11, 25); LOOK(12, 18); LOOK(13, 11); LOOK(14, 4); LOOK(15, 5);
	LOOK(16, 12); LOOK(17, 19); LOOK(18, 26); LOOK(19, 33); LOOK(20, 40); LOOK(21, 48); LOOK(22, 41); LOOK(23, 34); LOOK(24, 27); LOOK(25, 20); LOOK(26, 13); LOOK(27, 6); LOOK(28, 7); LOOK(29, 14); LOOK(30, 21); LOOK(31, 28);
	LOOK(32, 35); LOOK(33, 42); LOOK(34, 49); LOOK(35, 56); LOOK(36, 57); LOOK(37, 50); LOOK(38, 43); LOOK(39, 36); LOOK(40, 29); LOOK(41, 22); LOOK(42, 15); LOOK(43, 23); LOOK(44, 30); LOOK(45, 37); LOOK(46, 44); LOOK(47, 51);
	LOOK(48, 58); LOOK(49, 59); LOOK(50, 52); LOOK(51, 45); LOOK(52, 38); LOOK(53, 31); LOOK(54, 39); LOOK(55, 46); LOOK(56, 53); LOOK(57, 60); LOOK(58, 61); LOOK(59, 54); LOOK(60, 47); LOOK(61, 55); LOOK(62, 62); LOOK(63, 63);
#undef LOOK
	*one = *two = 0;
	jpeg_block(j, first, colour, last);
	jpeg_block(j, second, colour, other);
}

/* What jpeg_lines needs. quality: 1 to 100 */
static void jpeg_tables(struct jpeg *j, unsigned int quality)
{
	static const unsigned int factor[8] = { 65536, 47249, 50159, 55734, 65536, 83412, 121095, 237536 };	/* 65536 / what jpeg_eight leaves: cos(k pi / 16) * sqrt(2), and 1 */
	unsigned int scale = quality < 50 ? divide(5000, quality) : 200 - 2 * quality;

	for (int t = 0; t < 2; t++) {
		for (int i = 0; i < 64; i++) {
			unsigned int v = divide(jpeg_quant[t][i] * scale + 50, 100);

			j->quant[t][i] = v < 1 ? 1 : v > 255 ? 255 : v;
		}
		for (int i = 0; i < 64; i++) {
			unsigned int k = jpeg_order[i], n = divide((unsigned long long)factor[k >> 3] * factor[k & 7] >> 6, j->quant[t][k]);

			j->inverse[t][i] = n;
			j->bound[t][i].once = divide((1u << 29) - 1, n) * 0x10001;
			j->bound[t][i].twice = j->bound[t][i].once * 2;
		}
		jpeg_codes(jpeg_dc[t], j->dc[t]);
		jpeg_codes(jpeg_ac[t], j->ac[t]);
	}
}

/* Everything before the picture. e: what the file says about the photo, or 0. interval: how many blocks of 16x8 pixels a part has, 0 if the picture is not in parts. */
static void jpeg_head(struct jpeg *j, unsigned int width, unsigned int height, unsigned int quality, const struct exif *e, unsigned int interval)
{
	jpeg_tables(j, quality);
	jpeg_word(j, 0xffd8);
	jpeg_word(j, e ? 0xffe1 : 0xffe0);
	jpeg_word(j, e ? e->size + e->small_size + 8 : 16);
	for (int i = 0; e ? i < 6 : i < 14; i++)
		jpeg_byte(j, (e ? "Exif\0" : "JFIF\0\1\1\0\0\1\0\1\0\0")[i]);
	for (unsigned int i = 0; e && i < e->size; i++)
		jpeg_byte(j, e->byte[i]);
	for (unsigned int i = 0; e && i < e->small_size; i++)
		jpeg_byte(j, e->small[i]);
	for (int t = 0; t < 2; t++) {
		jpeg_word(j, 0xffdb);
		jpeg_word(j, 67);
		jpeg_byte(j, t);
		for (int i = 0; i < 64; i++)
			jpeg_byte(j, j->quant[t][jpeg_order[i]]);
	}
	jpeg_word(j, 0xffc0);
	jpeg_word(j, 17);
	jpeg_byte(j, 8);
	jpeg_word(j, height);
	jpeg_word(j, width);
	jpeg_byte(j, 3);
	for (int i = 0; i < 3; i++) {
		jpeg_byte(j, i + 1);
		jpeg_byte(j, i ? 0x11 : 0x21);
		jpeg_byte(j, !!i);
	}
	for (int t = 0; t < 4; t++) {
		const unsigned char *table = t & 1 ? jpeg_ac[t >> 1] : jpeg_dc[t >> 1];
		unsigned int n = t & 1 ? 178 : 28;

		jpeg_word(j, 0xffc4);
		jpeg_word(j, n + 3);
		jpeg_byte(j, (t & 1) << 4 | t >> 1);
		for (unsigned int i = 0; i < n; i++)
			jpeg_byte(j, table[i]);
	}
	if (interval) {
		jpeg_word(j, 0xffdd);
		jpeg_word(j, 4);
		jpeg_word(j, interval);
	}
	jpeg_word(j, 0xffda);
	jpeg_word(j, 12);
	jpeg_byte(j, 3);
	for (int i = 0; i < 3; i++) {
		jpeg_byte(j, i + 1);
		jpeg_byte(j, i ? 0x11 : 0);
	}
	jpeg_byte(j, 0);
	jpeg_byte(j, 63);
	jpeg_byte(j, 0);
}

/* A part of the picture. After each part but the last comes a mark, 0xffd0 to 0xffd7 in turn. */
static void jpeg_lines(struct jpeg *j, const unsigned char *uyvy, unsigned int width, unsigned int lines, int last[3])
{
	for (unsigned int y = 0; y < lines; y += 8)
		for (unsigned int x = 0; x < width; x += 16) {
			unsigned int light[64], tint[64];

			for (int i = 0; i < 8; i++) {
				const unsigned int *w = (const unsigned int *)(uyvy + (y + i) * width * 2 + x * 2);
				unsigned int *l = light + i * 8, *c = tint + i * 8;

				for (int k = 0; k < 4; k++) {	/* twice each pixel */
					unsigned int one = w[k] >> 7 & 0x1fe01fe, two = w[k + 4] >> 7 & 0x1fe01fe;

					l[2 * k] = PAIR(one & 0xffff, two & 0xffff);
					l[2 * k + 1] = one >> 16 | (two & 0xffff0000);
					c[k] = w[k] << 1 & 0x1fe01fe;
					c[k + 4] = w[k + 4] << 1 & 0x1fe01fe;
				}
			}
			jpeg_two(j, light, 0, &last[0], &last[0]);
			jpeg_two(j, tint, 1, &last[1], &last[2]);
		}
}

static void jpeg_end(struct jpeg *j, unsigned int mark)
{
	unsigned int fill = -j->held & 7;

	j->bits = j->bits << fill | ((1u << fill) - 1);
	for (j->held += fill; j->held; j->held -= 8) {
		unsigned int b = j->bits >> (j->held - 8) & 255;

		jpeg_byte(j, b);
		if (b == 255)
			jpeg_byte(j, 0);
	}
	jpeg_word(j, mark);
}

/* Returns the size of the file, or 0 if it does not fit in the room. The width must be a multiple of 16 and the height one of 8. Quality is 1 to 100. */
static unsigned int jpeg_write(unsigned char *out, unsigned int room, const unsigned char *uyvy, unsigned int width, unsigned int height, unsigned int quality, const struct exif *e)
{
	static struct jpeg j;
	int last[3] = { 0 };

	j = (struct jpeg){ .out = out, .room = room };
	jpeg_head(&j, width, height, quality, e, 0);
	jpeg_lines(&j, uyvy, width, height, last);
	jpeg_end(&j, 0xffd9);
	return j.size <= room ? j.size : 0;
}
