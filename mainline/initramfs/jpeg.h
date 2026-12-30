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
	/* The same tables for the order in which jpeg_block makes its values, column by column: */
	unsigned int inverse[2][64];	/* 2^20 / quant, rounded up */
	unsigned int half[2][64];	/* half of quant << 16, to round to the nearest */
	unsigned int bound[2][64];	/* values from -bound / 2 to bound / 2 are rounded to 0 */
	unsigned char place[64];	/* the place in the file */
	struct { unsigned short code[256]; unsigned char length[256]; } dc[2], ac[2];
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

/* v has N bits, at most 27 */
static inline __attribute__((always_inline)) void jpeg_bits(struct jpeg *j, unsigned int v, unsigned int n)
{
	unsigned int space = 32 - j->held;

	if (n < space) {
		j->bits = j->bits << n | v;
		j->held += n;
		return;
	}
	jpeg_flush(j, j->bits << space | v >> (n - space));
	j->bits = v;	/* the bits that are written already are pushed out later */
	j->held = n - space;
}

static void jpeg_codes(const unsigned char *table, unsigned short *code, unsigned char *length)
{
	const unsigned char *symbol = table + 16;
	unsigned int next = 0;

	for (int n = 1; n <= 16; n++, next <<= 1)
		for (int i = 0; i < table[n - 1]; i++, symbol++) {
			code[*symbol] = next++;
			length[*symbol] = n;
		}
}

/* The processor has instructions for two numbers of 16 bits in one word. Here they are, and what they do for the tests on a PC. */
#ifdef __arm__
#define JPEG_OP(type, name, instruction) static inline type name(unsigned int a, unsigned int b) { type r; asm(instruction " %0, %1, %2" : "=r"(r) : "r"(a), "r"(b)); return r; }
#define JPEG_SUM(name, instruction) static inline int name(unsigned int a, unsigned int b, int c) { int r; asm(instruction " %0, %1, %2, %3" : "=r"(r) : "r"(a), "r"(b), "r"(c)); return r; }
JPEG_OP(unsigned int, add2, "sadd16") JPEG_OP(unsigned int, sub2, "ssub16") JPEG_OP(int, cross, "smusdx")
JPEG_SUM(sum2, "smlad") JPEG_SUM(dif2, "smlsd")
static inline unsigned int bytes02(unsigned int w) { unsigned int r; asm("uxtb16 %0, %1" : "=r"(r) : "r"(w)); return r; }
static inline unsigned int bytes13(unsigned int w) { unsigned int r; asm("uxtb16 %0, %1, ror #8" : "=r"(r) : "r"(w)); return r; }
#else
#define LOW(w) ((short)(w))
#define HIGH(w) ((short)((w) >> 16))
static inline unsigned int add2(unsigned int a, unsigned int b) { return ((a + b) & 0xffff) | ((a >> 16) + (b >> 16)) << 16; }
static inline unsigned int sub2(unsigned int a, unsigned int b) { return ((a - b) & 0xffff) | ((a >> 16) - (b >> 16)) << 16; }
static inline int cross(unsigned int a, unsigned int b) { return LOW(a) * HIGH(b) - HIGH(a) * LOW(b); }
static inline int sum2(unsigned int a, unsigned int b, int c) { return LOW(a) * LOW(b) + HIGH(a) * HIGH(b) + c; }
static inline int dif2(unsigned int a, unsigned int b, int c) { return LOW(a) * LOW(b) - HIGH(a) * HIGH(b) + c; }
static inline unsigned int bytes02(unsigned int w) { return w & 0xff00ff; }
static inline unsigned int bytes13(unsigned int w) { return w >> 8 & 0xff00ff; }
#endif
#define PAIR(low, high) ((unsigned int)(low) | (unsigned int)(high) << 16)
#define TURN(w) ((w) >> 16 | (w) << 16)

/* The cosine transform of 8 values, times 4096. p has values 0 and 1, 2 and 3, 4 and 5, 6 and 7. The factors are cos((2x+1)u pi/16) / 2, and 1 / sqrt(8) for u = 0. Even u need only the sums of opposite
 * values, odd u only the differences. Every output gets ROUND added. */
#define JPEG_COSINE(p0, p1, p2, p3, round, OUT) do {									\
	unsigned int e_ = TURN(p3), f_ = TURN(p2), s01 = add2(p0, e_), d01 = sub2(p0, e_), s23 = add2(p1, f_), d23 = sub2(p1, f_), t_ = TURN(s23), ab = add2(s01, t_), cd = sub2(s01, t_);	\
	OUT(0, sum2(ab, PAIR(1448, 1448), round));									\
	OUT(4, dif2(ab, PAIR(1448, 1448), round));									\
	OUT(2, sum2(cd, PAIR(1892, 784), round));									\
	OUT(6, cross(cd, PAIR(1892, 784)) + (round));									\
	OUT(1, sum2(d23, PAIR(1138, 400), sum2(d01, PAIR(2009, 1703), round)));						\
	OUT(3, dif2(d01, PAIR(1703, 400), round) - sum2(d23, PAIR(2009, 1138), 0));					\
	OUT(5, sum2(d23, PAIR(400, 1703), dif2(d01, PAIR(1138, 2009), round)));						\
	OUT(7, dif2(d23, PAIR(1703, 2009), dif2(d01, PAIR(400, 1138), round)));						\
} while (0)

/* A line of 8 pixels, 0 to 255. The result has 4 bits after the point and goes into a column. */
static inline __attribute__((always_inline)) void jpeg_line(unsigned int p0, unsigned int p1, unsigned int p2, unsigned int p3, short *to)
{
#define OUT(u, v) to[u * 8] = (v) >> 8
	JPEG_COSINE(p0, p1, p2, p3, 128, OUT);
#undef OUT
	to[0] -= 1448 * 128 * 8 / 256;	/* as if the pixels were -128 to 127 */
}

/* t: the 8 results of jpeg_line for each u in turn */
static void jpeg_block(struct jpeg *j, const short *t, int colour, int *last)
{
	const unsigned int *bound = j->bound[colour], *p = (const unsigned int *)t;
	unsigned int some[2] = { 0 };	/* which values are not 0: the first is the highest bit */
	short value[64];
	int n, at = -1, size;

	for (int u = 0; u < 8; u++, p += 4, bound += 8) {
#define OUT(v, x) do {														\
		int x_ = x;													\
		if ((unsigned int)x_ + (bound[v] >> 1) > bound[v]) {								\
			int k = u * 8 + v, z = j->place[k];									\
			/* rounds |x| / 65536 / quant to the nearest. Exact, because the sum is below 4096 and quant below 256 */	\
			unsigned int m = (((unsigned int)(x_ < 0 ? -x_ : x_) + j->half[colour][k]) >> 16) * j->inverse[colour][k] >> 20;	\
			value[z] = x_ < 0 ? -(int)m : (int)m;									\
			some[z >> 5] |= 0x80000000u >> (z & 31);								\
		}														\
	} while (0)
		JPEG_COSINE(p[0], p[1], p[2], p[3], 0, OUT);
#undef OUT
	}
	n = (some[0] >> 31 ? value[0] : 0) - *last;
	*last += n;
	size = n ? 32 - __builtin_clz(n < 0 ? -n : n) : 0;
	jpeg_bits(j, (unsigned int)j->dc[colour].code[size] << size | (((n >> 31) + n) & ((1u << size) - 1)), j->dc[colour].length[size] + size);
	some[0] &= 0x7fffffff;
	at = 0;
	for (int half = 0; half < 2; half++)
		for (unsigned int left = some[half]; left;) {
			int bit = __builtin_clz(left), z = half * 32 + bit, zeros = z - at - 1;

			left &= ~(0x80000000u >> bit);
			at = z;
			n = value[z];
			for (; zeros > 15; zeros -= 16)
				jpeg_bits(j, j->ac[colour].code[0xf0], j->ac[colour].length[0xf0]);
			size = 32 - __builtin_clz(n < 0 ? -n : n);
			jpeg_bits(j, (unsigned int)j->ac[colour].code[zeros << 4 | size] << size | (((n >> 31) + n) & ((1u << size) - 1)), j->ac[colour].length[zeros << 4 | size] + size);
		}
	if (at < 63)
		jpeg_bits(j, j->ac[colour].code[0], j->ac[colour].length[0]);
}

/* What jpeg_lines needs. quality: 1 to 100 */
static void jpeg_tables(struct jpeg *j, unsigned int quality)
{
	unsigned int scale = quality < 50 ? divide(5000, quality) : 200 - 2 * quality;

	for (int t = 0; t < 2; t++) {
		for (int i = 0; i < 64; i++) {
			unsigned int v = divide(jpeg_quant[t][i] * scale + 50, 100), k = (i & 7) << 3 | i >> 3;

			j->quant[t][i] = v = v < 1 ? 1 : v > 255 ? 255 : v;
			j->inverse[t][k] = divide((1 << 20) + v - 1, v);
			j->half[t][k] = v << 15;
			j->bound[t][k] = (v << 16) - 2;
		}
		jpeg_codes(jpeg_dc[t], j->dc[t].code, j->dc[t].length);
		jpeg_codes(jpeg_ac[t], j->ac[t].code, j->ac[t].length);
	}
	for (int i = 0; i < 64; i++)
		j->place[(jpeg_order[i] & 7) << 3 | jpeg_order[i] >> 3] = i;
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
			short block[4][64] __attribute__((aligned(4)));

			for (int i = 0; i < 8; i++) {
				const unsigned int *w = (const unsigned int *)(uyvy + (y + i) * width * 2 + x * 2);
				unsigned int c[8];

				jpeg_line(bytes13(w[0]), bytes13(w[1]), bytes13(w[2]), bytes13(w[3]), block[0] + i);
				jpeg_line(bytes13(w[4]), bytes13(w[5]), bytes13(w[6]), bytes13(w[7]), block[1] + i);
				for (int k = 0; k < 8; k++)
					c[k] = bytes02(w[k]);
				jpeg_line((c[0] & 0xffff) | c[1] << 16, (c[2] & 0xffff) | c[3] << 16, (c[4] & 0xffff) | c[5] << 16, (c[6] & 0xffff) | c[7] << 16, block[2] + i);
				jpeg_line(c[0] >> 16 | (c[1] & 0xff0000), c[2] >> 16 | (c[3] & 0xff0000), c[4] >> 16 | (c[5] & 0xff0000), c[6] >> 16 | (c[7] & 0xff0000), block[3] + i);
			}
			for (int i = 0; i < 4; i++)
				jpeg_block(j, block[i], i > 1, &last[i > 1 ? i - 1 : 0]);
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
