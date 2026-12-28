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
	unsigned int inverse[2][64];	/* 2^20 / quant, rounded up */
	int least[2][64];		/* a smaller value is rounded to 0 */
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

static void jpeg_bits(struct jpeg *j, unsigned int v, unsigned int n)
{
	j->bits = j->bits << n | (v & ((1u << n) - 1));
	for (j->held += n; j->held >= 8; j->held -= 8) {
		unsigned int b = j->bits >> (j->held - 8) & 255;

		jpeg_byte(j, b);
		if (b == 255)
			jpeg_byte(j, 0);
	}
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

/* The cosine transform of 8 values that are STEP apart, times 4096. The factors are cos((2x+1)u pi/16) / 2, and 1 / sqrt(8) for u = 0. Even u need only the sums of opposite values, odd u only the differences. */
static inline __attribute__((always_inline)) void jpeg_cosine(const int *in, unsigned int step, int *out)
{
	int s0 = in[0] + in[7 * step], s1 = in[step] + in[6 * step], s2 = in[2 * step] + in[5 * step], s3 = in[3 * step] + in[4 * step];
	int d0 = in[0] - in[7 * step], d1 = in[step] - in[6 * step], d2 = in[2 * step] - in[5 * step], d3 = in[3 * step] - in[4 * step];
	int a = s0 + s3, b = s1 + s2, c = s0 - s3, d = s1 - s2;

	out[0] = 1448 * (a + b);
	out[4] = 1448 * (a - b);
	out[2] = 1892 * c + 784 * d;
	out[6] = 784 * c - 1892 * d;
	out[1] = 2009 * d0 + 1703 * d1 + 1138 * d2 + 400 * d3;
	out[3] = 1703 * d0 - 400 * d1 - 2009 * d2 - 1138 * d3;
	out[5] = 1138 * d0 - 2009 * d1 + 400 * d2 + 1703 * d3;
	out[7] = 400 * d0 - 1138 * d1 + 1703 * d2 - 2009 * d3;
}

static void jpeg_block(struct jpeg *j, const int *in, int colour, int *last)
{
	int rows[64], columns[64], line[8], v, zeros = 0;	/* columns: 8 values for each column */

	for (int y = 0; y < 8; y++) {
		jpeg_cosine(in + y * 8, 1, line);
		for (int u = 0; u < 8; u++)
			rows[y * 8 + u] = (line[u] + 128) >> 8;	/* 4 bits after the point */
	}
	for (int u = 0; u < 8; u++)
		jpeg_cosine(rows + u, 8, columns + u * 8);
	for (int i = 0; i < 64; i++) {
		int at = jpeg_order[i], n, size;
		unsigned int m;

		v = columns[(at & 7) << 3 | at >> 3];
		if (i && v < j->least[colour][at] && -v < j->least[colour][at]) {
			zeros++;
			continue;
		}
		/* rounds |v| / 65536 / quant to the nearest. Exact, because the sum is below 4096 and quant below 256 */
		m = ((unsigned int)(v < 0 ? -v : v) + (j->quant[colour][at] << 15)) >> 16;
		m = m * j->inverse[colour][at] >> 20;
		v = v < 0 ? -(int)m : (int)m;
		n = v;
		if (!i) {
			n = v - *last;
			*last = v;
		}
		for (; zeros > 15; zeros -= 16)
			jpeg_bits(j, j->ac[colour].code[0xf0], j->ac[colour].length[0xf0]);
		size = n ? 32 - __builtin_clz(n < 0 ? -n : n) : 0;
		if (i)
			jpeg_bits(j, j->ac[colour].code[zeros << 4 | size], j->ac[colour].length[zeros << 4 | size]);
		else
			jpeg_bits(j, j->dc[colour].code[size], j->dc[colour].length[size]);
		if (size)
			jpeg_bits(j, n < 0 ? n - 1 : n, size);
		zeros = 0;
	}
	if (zeros)
		jpeg_bits(j, j->ac[colour].code[0], j->ac[colour].length[0]);
}

/* Everything before the picture. e: what the file says about the photo, or 0. interval: how many blocks of 16x8 pixels a part has, 0 if the picture is not in parts. */
static void jpeg_head(struct jpeg *j, unsigned int width, unsigned int height, unsigned int quality, const struct exif *e, unsigned int interval)
{
	unsigned int scale = quality < 50 ? divide(5000, quality) : 200 - 2 * quality;

	jpeg_word(j, 0xffd8);
	jpeg_word(j, e ? 0xffe1 : 0xffe0);
	jpeg_word(j, e ? e->size + 8 : 16);
	for (int i = 0; e ? i < 6 : i < 14; i++)
		jpeg_byte(j, (e ? "Exif\0" : "JFIF\0\1\1\0\0\1\0\1\0\0")[i]);
	for (unsigned int i = 0; e && i < e->size; i++)
		jpeg_byte(j, e->byte[i]);
	for (int t = 0; t < 2; t++) {
		jpeg_word(j, 0xffdb);
		jpeg_word(j, 67);
		jpeg_byte(j, t);
		for (int i = 0; i < 64; i++) {
			unsigned int v = divide(jpeg_quant[t][i] * scale + 50, 100);

			j->quant[t][i] = v = v < 1 ? 1 : v > 255 ? 255 : v;
			j->inverse[t][i] = divide((1 << 20) + v - 1, v);
			j->least[t][i] = v << 15;
		}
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
	for (int t = 0; t < 2; t++) {
		jpeg_codes(jpeg_dc[t], j->dc[t].code, j->dc[t].length);
		jpeg_codes(jpeg_ac[t], j->ac[t].code, j->ac[t].length);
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
			int block[4][64];

			for (int i = 0; i < 64; i++) {
				const unsigned char *line = uyvy + (y + i / 8) * width * 2 + x * 2;

				block[0][i] = line[i % 8 * 2 + 1] - 128;
				block[1][i] = line[i % 8 * 2 + 17] - 128;
				block[2][i] = line[i % 8 * 4] - 128;
				block[3][i] = line[i % 8 * 4 + 2] - 128;
			}
			for (int i = 0; i < 4; i++)
				jpeg_block(j, block[i], i > 1, &last[i > 1 ? i - 1 : 0]);
		}
}

static void jpeg_end(struct jpeg *j, unsigned int mark)
{
	if (j->held)
		jpeg_bits(j, 0x7f, 8 - j->held);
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
