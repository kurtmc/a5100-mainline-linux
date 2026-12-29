#pragma once
/*
 * A small H.264 encoder for movies: Constrained Baseline, from U Y V Y (two bytes a pixel, full range, as live view has it). Only whole numbers, and divisions only when a movie starts. It needs no C library.
 *
 * Every picture stands alone and is made of 16x16 intra blocks, each predicted from the average of the column at its left. That costs about the same for every picture, whatever moves, no picture before it
 * has to stay in memory, and a movie can be wound to and cut at any picture. Measured with 44 pictures of live view: with the two other simple predictions (the line above, the column at the left) the file
 * would be 7% smaller, for a tenth more work. "As before" for blocks without a change would help when the camera stands on a tripod, but then the processor is not short of time.
 *
 * h264_start sets up a movie, h264_head makes what a decoder has to know before the first picture. h264_row makes one line of 16x16 blocks. The lines don't know of each other, so each core can make one, and
 * that costs 2% more bytes. h264_rate chooses how fine the next picture is. Everything has start codes (Annex B).
 *
 * The transform of a prediction that is one constant is simple: only the first value of each 4x4 block changes. So the picture itself is transformed, and the prediction comes off afterwards. Of what the
 * decoder makes of a block, only the last column is needed.
 */

/* The processor has instructions for two numbers of 16 bits in one word. Here they are, and what they do for the tests on a PC. */
#ifdef __arm__
#define H264_OP(name, instruction) static inline unsigned int name(unsigned int a, unsigned int b) { unsigned int r; __asm__(instruction " %0, %1, %2" : "=r"(r) : "r"(a), "r"(b)); return r; }
H264_OP(two_add, "sadd16") H264_OP(two_sub, "ssub16") H264_OP(two_turn, "sasx") H264_OP(two_over, "uqsub16") H264_OP(four_middle, "uhadd8")
static inline unsigned int two_even(unsigned int w) { unsigned int r; __asm__("uxtb16 %0, %1" : "=r"(r) : "r"(w)); return r; }
static inline unsigned int two_odd(unsigned int w) { unsigned int r; __asm__("uxtb16 %0, %1, ror #8" : "=r"(r) : "r"(w)); return r; }
static inline int h264_byte(int v) { __asm__("usat %0, #8, %0" : "+r"(v)); return v; }
#else
static inline unsigned int two_add(unsigned int a, unsigned int b) { return ((a + b) & 0xffff) | ((a >> 16) + (b >> 16)) << 16; }
static inline unsigned int two_sub(unsigned int a, unsigned int b) { return ((a - b) & 0xffff) | ((a >> 16) - (b >> 16)) << 16; }
static inline unsigned int two_turn(unsigned int a, unsigned int b) { return ((a - (b >> 16)) & 0xffff) | ((a >> 16) + (b & 0xffff)) << 16; }	/* low: a.low - b.high, high: a.high + b.low */
static inline unsigned int two_over(unsigned int a, unsigned int b)
{
	unsigned int al = a & 0xffff, bl = b & 0xffff, ah = a >> 16, bh = b >> 16;

	return (al > bl ? al - bl : 0) | (ah > bh ? ah - bh : 0) << 16;
}
static inline unsigned int four_middle(unsigned int a, unsigned int b) { return (a & b) + (((a ^ b) & 0xfefefefe) >> 1); }
static inline unsigned int two_even(unsigned int w) { return w & 0xff00ff; }
static inline unsigned int two_odd(unsigned int w) { return w >> 8 & 0xff00ff; }
static inline int h264_byte(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
#endif
static inline int two_low(unsigned int w) { return (short)w; }
static inline int two_high(unsigned int w) { return (int)w >> 16; }

/* The codes of the standard (ITU-T H.264, tables 9-5 and 9-7 to 9-10): lengths, then values. coeff_token: for 0 to 16 values, each with 0 to 3 trailing ones */
static const unsigned char h264_token[2][4][68] = { {
	{ 1,0,0,0, 6,2,0,0, 8,6,3,0, 9,8,7,5, 10,9,8,6, 11,10,9,7, 13,11,10,8, 13,13,11,9, 13,13,13,10, 14,14,13,11, 14,14,14,13, 15,15,14,14, 15,15,15,14, 16,15,15,15, 16,16,16,15, 16,16,16,16, 16,16,16,16 },
	{ 2,0,0,0, 6,2,0,0, 6,5,3,0, 7,6,6,4, 8,6,6,4, 8,7,7,5, 9,8,8,6, 11,9,9,6, 11,11,11,7, 12,11,11,9, 12,12,12,11, 12,12,12,11, 13,13,13,12, 13,13,13,13, 13,14,13,13, 14,14,14,13, 14,14,14,14 },
	{ 4,0,0,0, 6,4,0,0, 6,5,4,0, 6,5,5,4, 7,5,5,4, 7,5,5,4, 7,6,6,4, 7,6,6,4, 8,7,7,5, 8,8,7,6, 9,8,8,7, 9,9,8,8, 9,9,9,8, 10,9,9,9, 10,10,10,10, 10,10,10,10, 10,10,10,10 },
	{ 6,0,0,0, 6,6,0,0, 6,6,6,0, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6 },
}, {
	{ 1,0,0,0, 5,1,0,0, 7,4,1,0, 7,6,5,3, 7,6,5,3, 7,6,5,4, 15,6,5,4, 11,14,5,4, 8,10,13,4, 15,14,9,4, 11,10,13,12, 15,14,9,12, 11,10,13,8, 15,1,9,12, 11,14,13,8, 7,10,9,12, 4,6,5,8 },
	{ 3,0,0,0, 11,2,0,0, 7,7,3,0, 7,10,9,5, 7,6,5,4, 4,6,5,6, 7,6,5,8, 15,6,5,4, 11,14,13,4, 15,10,9,4, 11,14,13,12, 8,10,9,8, 15,14,13,12, 11,10,9,12, 7,11,6,8, 9,8,10,1, 7,6,5,4 },
	{ 15,0,0,0, 15,14,0,0, 11,15,13,0, 8,12,14,12, 15,10,11,11, 11,8,9,10, 9,14,13,9, 8,10,9,8, 15,14,13,13, 11,14,10,12, 15,10,13,12, 11,14,9,12, 8,10,13,8, 13,7,9,12, 9,12,11,10, 5,8,7,6, 1,4,3,2 },
	{ 3,0,0,0, 0,1,0,0, 4,5,6,0, 8,9,10,11, 12,13,14,15, 16,17,18,19, 20,21,22,23, 24,25,26,27, 28,29,30,31, 32,33,34,35, 36,37,38,39, 40,41,42,43, 44,45,46,47, 48,49,50,51, 52,53,54,55, 56,57,58,59, 60,61,62,63 },
} };
static const unsigned char h264_colour_token[2][20] = { { 2,0,0,0, 6,1,0,0, 6,6,3,0, 6,7,7,6, 6,8,8,7 }, { 1,0,0,0, 7,1,0,0, 4,6,1,0, 3,3,2,5, 2,3,2,0 } };
static const unsigned char h264_zeros[2][15][16] = { {	/* total_zeros, for 1 to 15 values */
	{ 1,3,3,4,4,5,5,6,6,7,7,8,8,9,9,9 }, { 3,3,3,3,3,4,4,4,4,5,5,6,6,6,6 }, { 4,3,3,3,4,4,3,3,4,5,5,6,5,6 }, { 5,3,4,4,3,3,3,4,3,4,5,5,5 }, { 4,4,4,3,3,3,3,3,4,5,4,5 }, { 6,5,3,3,3,3,3,3,4,3,6 },
	{ 6,5,3,3,3,2,3,4,3,6 }, { 6,4,5,3,2,2,3,3,6 }, { 6,6,4,2,2,3,2,5 }, { 5,5,3,2,2,2,4 }, { 4,4,3,3,1,3 }, { 4,4,2,1,3 }, { 3,3,1,2 }, { 2,2,1 }, { 1,1 },
}, {
	{ 1,3,2,3,2,3,2,3,2,3,2,3,2,3,2,1 }, { 7,6,5,4,3,5,4,3,2,3,2,3,2,1,0 }, { 5,7,6,5,4,3,4,3,2,3,2,1,1,0 }, { 3,7,5,4,6,5,4,3,3,2,2,1,0 }, { 5,4,3,7,6,5,4,3,2,1,1,0 }, { 1,1,7,6,5,4,3,2,1,1,0 },
	{ 1,1,5,4,3,3,2,1,1,0 }, { 1,1,1,3,3,2,2,1,0 }, { 1,0,1,3,2,1,1,1 }, { 1,0,1,3,2,1,1 }, { 0,1,1,2,1,3 }, { 0,1,1,1,1 }, { 0,1,1,1 }, { 0,1,1 }, { 0,1 },
} };
static const unsigned char h264_colour_zeros[2][3][4] = { { { 1,2,3,3 }, { 1,2,2 }, { 1,1 } }, { { 1,1,1,0 }, { 1,1,0 }, { 1,0 } } };
static const unsigned char h264_run[2][7][15] = { {	/* run_before, for 1 to 6 and more zeros left */
	{ 1,1 }, { 1,2,2 }, { 2,2,2,2 }, { 2,2,2,3,3 }, { 2,2,3,3,3,3 }, { 2,3,3,3,3,3,3 }, { 3,3,3,3,3,3,3,4,5,6,7,8,9,10,11 },
}, {
	{ 1,0 }, { 1,1,0 }, { 3,2,1,0 }, { 3,2,1,1,0 }, { 3,2,3,2,1,0 }, { 3,0,1,3,2,5,4 }, { 7,6,5,4,3,2,1,1,1,1,1,1,1,1,1 },
} };

/* The factors for the 4x4 values, for each remainder of the fineness by 6. First the places with both numbers even, then both odd, then the others. */
static const unsigned short h264_down[6][3] = { { 13107, 5243, 8066 }, { 11916, 4660, 7490 }, { 10082, 4194, 6554 }, { 9362, 3647, 5825 }, { 8192, 3355, 5243 }, { 7282, 2893, 4559 } };
static const unsigned char h264_up[6][3] = { { 10, 16, 13 }, { 11, 18, 14 }, { 13, 20, 16 }, { 14, 23, 18 }, { 16, 25, 20 }, { 18, 29, 23 } };
static const unsigned char h264_place[16] = { 0, 1, 5, 6, 2, 4, 7, 12, 3, 8, 11, 13, 9, 10, 14, 15 };	/* line * 4 + column: when the value comes in the file */

static const unsigned char h264_colour_fine[15] = { 29, 30, 31, 32, 32, 33, 34, 34, 35, 35, 36, 36, 37, 37, 37 };	/* of the colours, if the brightness has 30 to 44 */

enum { H264_FINEST = 14, H264_COARSEST = 44 };	/* finer than 12 would need other shifts */

struct h264 {
	unsigned int width, height, across, down;	/* the last two: 16x16 blocks */
	unsigned int bytes, finest;	/* what one picture should have, and the limit for simple ones */
	int fine;			/* of the next picture, "QP": 6 more is half as fine */
	unsigned int number;
};

struct h264_out {
	unsigned char *at, *end;
	unsigned int bits, held, zeros, full;	/* bits: not written yet, held: how many. zeros: the last bytes written */
};

static void h264_put(struct h264_out *o, unsigned int b)
{
	if (o->zeros > 1 && b < 4) {	/* or it would look like a start code */
		if (o->at < o->end)
			*o->at++ = 3;
		o->zeros = 0;
	}
	o->zeros = b ? 0 : o->zeros + 1;
	if (o->at < o->end)
		*o->at++ = b;
	else
		o->full = 1;
}

/* 32 bits */
static void h264_flush(struct h264_out *o, unsigned int w)
{
	if (((w - 0x01010101) & ~w & 0x80808080) || o->zeros > 1 || o->end - o->at < 4) {
		for (int i = 24; i >= 0; i -= 8)
			h264_put(o, w >> i & 255);
		return;
	}
	w = __builtin_bswap32(w);
	__builtin_memcpy(o->at, &w, 4);
	o->at += 4;
	o->zeros = 0;
}

/* v has n bits, at most 31 */
static inline __attribute__((always_inline)) void h264_bits(struct h264_out *o, unsigned int v, unsigned int n)
{
	unsigned int space = 32 - o->held;

	if (n < space) {
		o->bits = o->bits << n | v;
		o->held += n;
		return;
	}
	h264_flush(o, o->bits << space | v >> (n - space));
	o->bits = v;	/* the bits that are written already are pushed out later */
	o->held = n - space;
}

/* The standard's codes for numbers: small ones are short */
static void h264_number(struct h264_out *o, unsigned int v)
{
	h264_bits(o, v + 1, 63 - 2 * __builtin_clz(v + 1));
}
static void h264_signed(struct h264_out *o, int v)
{
	h264_number(o, v > 0 ? 2 * v - 1 : -2 * v);
}

static void h264_begin(struct h264_out *o, unsigned int kind)
{
	for (int i = 0; i < 5; i++)
		if (o->at < o->end)
			*o->at++ = i == 4 ? kind : i == 3;
	o->zeros = o->held = o->bits = 0;
}

static void h264_end(struct h264_out *o)
{
	h264_bits(o, 1, 1);
	h264_bits(o, 0, -o->held & 7);
	for (; o->held; o->held -= 8)
		h264_put(o, o->bits >> (o->held - 8) & 255);
}

/* bytes: for one picture, on average */
static void h264_start(struct h264 *h, unsigned int width, unsigned int height, unsigned int bytes, int finest)
{
	h->width = width;
	h->height = height;
	h->across = (width + 15) >> 4;
	h->down = (height + 15) >> 4;
	h->bytes = bytes;
	h->finest = finest;
	h->fine = 28;
	h->number = 0;
}

/* Returns the size of the file's first part. *first: of the first of its two pieces, Android wants them one by one. a second in "rate" pictures is only a hint, the file has the times. */
static unsigned int h264_head(const struct h264 *h, unsigned char *out, unsigned int room, unsigned int rate, unsigned int *first)
{
	struct h264_out o = { out, out + room, 0, 0, 0, 0 };

	h264_begin(&o, 0x67);
	h264_bits(&o, 66 << 16 | 0xc0 << 8 | 31, 24);	/* Constrained Baseline, level 3.1: up to 14 Mbit/s */
	h264_number(&o, 0);
	h264_number(&o, 0);	/* pictures are counted with 4 bits, all are number 0 */
	h264_number(&o, 2);	/* they come in the order in which they are seen */
	h264_number(&o, 1);
	h264_bits(&o, 0, 1);
	h264_number(&o, h->across - 1);
	h264_number(&o, h->down - 1);
	h264_bits(&o, 3, 2);
	h264_bits(&o, 1, 1);	/* cut off what the last blocks have too much */
	h264_number(&o, 0);
	h264_number(&o, (h->across * 16 - h->width) / 2);
	h264_number(&o, 0);
	h264_number(&o, (h->down * 16 - h->height) / 2);
	h264_bits(&o, 1, 1);
	h264_bits(&o, 0, 2);
	h264_bits(&o, 1 << 5 | 5 << 2 | 1 << 1 | 1, 6);	/* full range, and which colours: */
	h264_bits(&o, 1 << 16 | 1 << 8 | 6, 24);	/* those of BT.709 and sRGB, with the U and V of BT.601, as in JPEG files */
	h264_bits(&o, 0, 1);
	h264_bits(&o, 1, 1);
	h264_bits(&o, 0, 16);
	h264_bits(&o, 1, 16);
	h264_bits(&o, 0, 16);
	h264_bits(&o, rate * 2, 16);
	h264_bits(&o, 0, 4);	/* not always the same time between pictures */
	h264_bits(&o, 1, 1);
	h264_bits(&o, 1, 1);
	h264_number(&o, 0);
	h264_number(&o, 0);
	h264_number(&o, 16);
	h264_number(&o, 16);
	h264_number(&o, 0);	/* a decoder can show each picture at once */
	h264_number(&o, 1);
	h264_end(&o);
	*first = o.at - out;
	h264_begin(&o, 0x68);
	h264_number(&o, 0);
	h264_number(&o, 0);
	h264_bits(&o, 0, 2);
	h264_number(&o, 0);
	h264_number(&o, 0);
	h264_number(&o, 0);
	h264_bits(&o, 0, 3);
	h264_signed(&o, 0);
	h264_signed(&o, 0);
	h264_signed(&o, 0);
	h264_bits(&o, 4, 3);	/* each slice says whether the decoder smooths the edges of the blocks */
	h264_end(&o);
	return o.at - out;
}

/* The next picture is finer if this one was small, and the other way round. */
static void h264_rate(struct h264 *h, unsigned int bytes)
{
	unsigned int eighths = 0, most = h->bytes >> 3;
	int fine = h->fine;

	while (eighths < 24 && bytes > most * eighths)
		eighths++;	/* 8: as wanted */
	fine += eighths > 16 ? 4 : eighths > 11 ? 2 : eighths > 9 ? 1 : eighths > 7 ? 0 : eighths > 5 ? -1 : -2;
	h->fine = fine < (int)h->finest ? (int)h->finest : fine > H264_COARSEST ? H264_COARSEST : fine;
	h->number++;
}

/* 4 numbers, forward. In twos, for two columns or for U and V at once. */
#define H264_FORWARD(a, b, c, d) do {											\
	unsigned int s0_ = two_add(a, d), s1_ = two_add(b, c), d0_ = two_sub(a, d), d1_ = two_sub(b, c);		\
	a = two_add(s0_, s1_); c = two_sub(s0_, s1_); b = two_add(two_add(d0_, d0_), d1_); d = two_sub(d0_, two_add(d1_, d1_));	\
} while (0)

struct h264_steps {	/* for one fineness */
	unsigned int none[3], twice[3];	/* values from -none to none become 0. The same number in both halves */
	unsigned int down[3], half, shift;
	int up, ups;			/* for the first value of a block */
	int side[16];			/* what a value, by its place in the file, adds to the last column, times 2 */
};

static void h264_steps_make(struct h264_steps *s, int fine)
{
	static const signed char last[4] = { 2, -2, 2, -1 };
	int whole = 0, rest = fine;

	for (; rest >= 6; rest -= 6)
		whole++;
	s->shift = 15 + whole;
	s->half = 0x55555555u >> (32 - s->shift);	/* a third: in between, the smaller value is cheaper */
	s->up = h264_up[rest][0];
	s->ups = whole;
	for (int i = 0; i < 3; i++) {
		unsigned int f = h264_down[rest][i], most = 0;

		for (unsigned int bit = 1 << 14; bit; bit >>= 1)	/* the largest value that becomes 0 */
			if ((most + bit) * f + s->half < 1u << s->shift)
				most += bit;
		s->none[i] = most | most << 16;
		s->twice[i] = s->none[i] * 2;
		s->down[i] = f;
	}
	for (int i = 0; i < 16; i++)
		s->side[h264_place[i]] = h264_up[rest][(i >> 2 & 1) + (i & 1) == 1 ? 2 : i & 1] * last[i & 3];
}

/* Makes the 16 values coarser. w: for each line of them two words, first the columns 2 (low half) and 0 (high half), then 3 and 1. Returns which are not 0, by their place in the file, where value[] has them. */
static unsigned int h264_coarse(const struct h264_steps *s, const unsigned int *w, short *value)
{
	unsigned int some = 0;

#define COARSE(x, z, kind) do {											\
	int x_ = x, m_ = ((unsigned int)(x_ < 0 ? -x_ : x_) * s->down[kind] + s->half) >> s->shift;		\
	value[z] = x_ < 0 ? -m_ : m_;										\
	some |= 1u << (z);											\
} while (0)
#define TWO(i, kind, low, high) do {										\
	unsigned int over_ = two_over(two_add(w[i], s->none[kind]), s->twice[kind]);				\
	if (over_) {												\
		if (over_ & 0xffff)										\
			COARSE(two_low(w[i]), low, kind);							\
		if (over_ >> 16)										\
			COARSE(two_high(w[i]), high, kind);							\
	}													\
} while (0)
	TWO(0, 0, 5, 0); TWO(1, 2, 6, 1);
	TWO(2, 2, 7, 2); TWO(3, 1, 12, 4);
	TWO(4, 0, 11, 3); TWO(5, 2, 13, 8);
	TWO(6, 2, 14, 9); TWO(7, 1, 15, 10);
#undef TWO
#undef COARSE
	return some;
}

/* For h264_block: goes on to the next value, and notes how many zeros are in between if there are still some. */
static inline __attribute__((always_inline)) unsigned int h264_next(unsigned int some, int *z, int *left, unsigned int *zeros, unsigned int *bits)
{
	some ^= 1u << *z;
	if (some) {
		int next = 31 - __builtin_clz(some);

		if (*left) {
			int t = *left > 6 ? 6 : *left - 1, run = *z - next - 1;

			*zeros = *zeros << h264_run[0][t][run] | h264_run[1][t][run];
			*bits += h264_run[0][t][run];
			*left -= run;
		}
		*z = next;
	}
	return some;
}

/*
 * Writes a block of values. some: which of them are not 0. most: how many there can be. near: how many neighbours have, -1 for the first values of a colour. Returns how many there are.
 * First comes how many there are and with how many 1 and -1 they end, up to 3. Then the values, the last one first, and at the end how many zeros are between them.
 */
static int h264_block(struct h264_out *o, const short *value, unsigned int some, int most, int near)
{
	const int t = near < 2 ? 0 : near < 4 ? 1 : near < 8 ? 2 : 3;
	int n, ones = 0, z, left, size, less;
	unsigned int c, signs = 0, zeros = 0, bits = 0;	/* zeros: at most 30 bits */

	if (!some) {
		h264_bits(o, near < 0 ? 1 : h264_token[1][t][0], near < 0 ? 2 : h264_token[0][t][0]);
		return 0;
	}
	c = some - (some >> 1 & 0x5555);	/* counts the bits */
	c = (c & 0x3333) + (c >> 2 & 0x3333);
	c = (c + (c >> 4)) & 0x0f0f;
	n = (c + (c >> 8)) & 31;
	z = 31 - __builtin_clz(some);
	left = z + 1 - n;
	if (n < most) {
		zeros = near < 0 ? h264_colour_zeros[1][n - 1][left] : h264_zeros[1][n - 1][left];
		bits = near < 0 ? h264_colour_zeros[0][n - 1][left] : h264_zeros[0][n - 1][left];
	}
	while (some && ones < 3 && (unsigned int)value[z] + 1 < 3) {	/* -1 or 1, there is no 0 */
		signs = signs << 1 | (value[z] < 0);
		ones++;
		some = h264_next(some, &z, &left, &zeros, &bits);
	}
	c = n * 4 + ones;
	h264_bits(o, (near < 0 ? h264_colour_token[1][c] : h264_token[1][t][c]) << ones | signs, (near < 0 ? h264_colour_token[0][c] : h264_token[0][t][c]) + ones);
	size = n > 10 && ones < 3;
	less = ones < 3 ? 4 : 2;	/* the first value after fewer than three ones is not another one */
	while (some) {
		int x = value[z], much = x < 0 ? -x : x, code = much * 2 - less + (x < 0);

		less = 2;
		if (size ? code < 15 << size : code < 14)
			h264_bits(o, 1u << size | (code & ((1 << size) - 1)), (code >> size) + 1 + size);
		else if (!size && code < 30)
			h264_bits(o, 1 << 4 | (code - 14), 19);
		else
			h264_bits(o, 1 << 12 | (code - (size ? 15 << size : 30)), 28);
		size += !size;
		if (size < 6 && much > 3 << (size - 1))
			size++;
		some = h264_next(some, &z, &left, &zeros, &bits);
	}
	h264_bits(o, zeros, bits);
	return n;
}

/* The last column of what the decoder makes of a 4x4 block: the sum of its 4 points. first: the first value, which comes on another way. With fineness 12 and more nothing is lost when values are halved, so
 * each one can be added on its own. */
static int h264_side(const struct h264_steps *s, const short *value, unsigned int some, int first, int guess)
{
	int w[4] = { first * 2, 0, 0, 0 }, a, b, c, d;

	if (!some)
		return h264_byte(guess + ((first + 32) >> 6)) * 4;
	while (some) {
		static const unsigned char line[16] = { 0, 0, 1, 2, 1, 0, 0, 1, 2, 3, 3, 2, 1, 2, 3, 3 };
		int z = 31 - __builtin_clz(some);

		some ^= 1u << z;
		w[line[z]] += value[z] * s->side[z] * (1 << s->ups);
	}
	a = w[0] + w[2] + 64; b = w[0] - w[2] + 64; c = (w[1] >> 1) - w[3]; d = w[1] + (w[3] >> 1);
	return h264_byte(guess + ((a + d) >> 7)) + h264_byte(guess + ((b + c) >> 7)) + h264_byte(guess + ((b - c) >> 7)) + h264_byte(guess + ((a - d) >> 7));
}

/* The first values of the 16 blocks are transformed once more. By line * 4 + column. */
static void h264_square(const int *from, int *to)
{
	int t[16];

	for (int i = 0; i < 4; i++, from += 4) {
		int a = from[0] + from[3], b = from[1] + from[2], c = from[1] - from[2], d = from[0] - from[3];

		t[i] = a + b;
		t[4 + i] = d + c;
		t[8 + i] = a - b;
		t[12 + i] = d - c;
	}
	from = t;
	for (int i = 0; i < 4; i++, from += 4) {
		int a = from[0] + from[3], b = from[1] + from[2], c = from[1] - from[2], d = from[0] - from[3];

		to[i] = a + b;
		to[4 + i] = d + c;
		to[8 + i] = a - b;
		to[12 + i] = d - c;
	}
}

static inline int h264_first(const struct h264_steps *s, int x)
{
	int m = ((unsigned int)(x < 0 ? -x : x) * s->down[0] + s->half * 2) >> (s->shift + 1);

	return x < 0 ? -m : m;
}

/* What a block has to know of the one at its left */
struct h264_left {
	int middle, colour[2][2];		/* what it predicts */
	unsigned char many[4], colour_many[2][2];	/* how many values its 4x4 blocks at the right have */
};

/* One 16x16 block. from: its 16 lines. l: 0 in the first column. */
static void h264_macroblock(struct h264_out *o, const struct h264_steps *s, const struct h264_steps *colours, struct h264_left *l, const unsigned int *const *from, unsigned int column)
{
	unsigned int c[4][16], some[16], colour_some[2][4], all = 0, colour_all = 0, first_some = 0, colour_first_some[2] = { 0, 0 };
	short value[16][16], first_value[16], colour_value[2][4][16], colour_first_value[2][4];
	int first[16], square[16], colour[2][4], a;
	unsigned char many[16];

	for (int i = 0; i < 16; i++)
		__builtin_prefetch(from[i] + column * 8 + 8);	/* the next block's points come from memory meanwhile */

	/* The brightness */
	for (int k = 0; k < 16; k++) {
		const unsigned int *const *line = from + (k & 12);
		unsigned int at = column * 8 + (k & 3) * 2, t[8], a[4], b[4];	/* two columns each */

		for (int i = 0; i < 4; i++) {
			a[i] = two_odd(line[i][at]);
			b[i] = two_odd(line[i][at + 1]);
		}
		H264_FORWARD(a[0], a[1], a[2], a[3]);
		H264_FORWARD(b[0], b[1], b[2], b[3]);
		for (int i = 0; i < 4; i++) {
			unsigned int turned = b[i] >> 16 | b[i] << 16, sum = two_add(a[i], turned), dif = two_sub(a[i], turned);

			t[i * 2] = two_turn(sum, sum);
			t[i * 2 + 1] = two_turn(two_turn(dif, dif), dif);
		}
		first[k] = two_high(t[0]) - l->middle * 16;
		t[0] &= 0xffff;
		all |= some[k] = h264_coarse(s, t, value[k]);
	}
	h264_square(first, square);
	for (int i = 0; i < 16; i++) {
		int z = h264_place[i];

		if ((first_value[z] = square[i] = h264_first(s, square[i] >> 1)))
			first_some |= 1u << z;
	}

	/* The colours, U in the low half of each word and V in the high half. Two lines of the picture make one. */
	for (int k = 0; k < 4; k++) {
		unsigned int *t = c[k];

		for (int y = 0; y < 4; y++, t += 4) {
			const unsigned int *const *line = from + (k >> 1) * 8 + y * 2;

			for (int x = 0; x < 4; x++)
				t[x] = two_even(four_middle(line[0][column * 8 + (k & 1) * 4 + x], line[1][column * 8 + (k & 1) * 4 + x]));
			H264_FORWARD(t[0], t[1], t[2], t[3]);
		}
		t = c[k];
		for (int x = 0; x < 4; x++, t++)
			H264_FORWARD(t[0], t[4], t[8], t[12]);
	}
	for (int k = 0; k < 2; k++) {
		int *f = colour[k], a, b, d, e;

		for (int i = 0; i < 4; i++) {
			const unsigned int *p = c[i];
			unsigned int t[8];

			f[i] = (k ? two_high(p[0]) : two_low(p[0])) - l->colour[k][i >> 1] * 16;
			for (int y = 0; y < 8; y += 2, p += 4) {
				t[y] = k ? p[2] >> 16 | (p[0] & 0xffff0000) : (p[2] & 0xffff) | p[0] << 16;
				t[y + 1] = k ? p[3] >> 16 | (p[1] & 0xffff0000) : (p[3] & 0xffff) | p[1] << 16;
			}
			t[0] &= 0xffff;
			colour_all |= colour_some[k][i] = h264_coarse(colours, t, colour_value[k][i]);
		}
		a = f[0] + f[1]; b = f[0] - f[1]; d = f[2] + f[3]; e = f[2] - f[3];
		f[0] = a + d; f[1] = b + e; f[2] = a - d; f[3] = b - e;
		for (int i = 0; i < 4; i++)
			if ((colour_first_value[k][i] = f[i] = h264_first(colours, f[i])))
				colour_first_some[k] |= 1u << i;
	}

	/* The file */
	h264_number(o, 3 + (colour_all ? 8 : colour_first_some[0] | colour_first_some[1] ? 4 : 0) + (all ? 12 : 0));
	h264_bits(o, 3, 2);	/* the colours are predicted from averages, too, and all blocks are equally fine */
	h264_block(o, first_value, first_some, 16, l->many[0]);
	for (int i = 0; i < 16; i++) {
		int x = (i & 1) | (i >> 1 & 2), y = (i >> 1 & 1) | (i >> 2 & 2), k = y * 4 + x, left = x ? many[k - 1] : l->many[y];

		many[k] = all ? h264_block(o, value[k] + 1, some[k] >> 1, 15, !y ? left : x || column ? (left + many[k - 4] + 1) >> 1 : many[k - 4]) : 0;
	}
	for (int k = 0; k < 2 && (colour_all || colour_first_some[0] | colour_first_some[1]); k++)
		h264_block(o, colour_first_value[k], colour_first_some[k], 4, -1);
	for (int k = 0; k < 2; k++) {
		unsigned char *left = l->colour_many[k], n[4] = { 0, 0, 0, 0 };

		for (int i = 0; colour_all && i < 4; i++)
			n[i] = h264_block(o, colour_value[k][i] + 1, colour_some[k][i] >> 1, 15, i == 0 ? left[0] : i == 1 ? n[0] : i == 3 ? (n[2] + n[1] + 1) >> 1 : column ? (left[1] + n[0] + 1) >> 1 : n[0]);
		left[0] = n[1];
		left[1] = n[3];
	}

	/* What the next block predicts from this one */
	h264_square(square, first);
	a = 8;
	for (int i = 0; i < 4; i++) {
		int k = i * 4 + 3;

		l->many[i] = many[k];
		a += h264_side(s, value[k], some[k], first[k] * s->up * (1 << (s->ups - 2)), l->middle);
	}
	l->middle = a >> 4;
	for (int k = 0; k < 2; k++) {
		const int *f = colour[k];

		for (int y = 0; y < 2; y++) {
			int x = y ? f[0] - f[1] - f[2] + f[3] : f[0] - f[1] + f[2] - f[3], *guess = &l->colour[k][y];

			*guess = (h264_side(colours, colour_value[k][y * 2 + 1], colour_some[k][y * 2 + 1], x * colours->up * (1 << (colours->ups - 1)), *guess) + 2) >> 2;
		}
	}
}

/* One line of 16x16 blocks. Returns the size, or 0 if there is no room. */
static unsigned int h264_row(const struct h264 *h, const unsigned char *uyvy, unsigned int row, unsigned char *out, unsigned int room)
{
	struct h264_out o = { out, out + room, 0, 0, 0, 0 };
	struct h264_left left = { 128, { { 128, 128 }, { 128, 128 } }, { 0, 0, 0, 0 }, { { 0, 0 }, { 0, 0 } } };
	struct h264_steps s, colours;
	const unsigned int *from[16];

	h264_steps_make(&s, h->fine);
	h264_steps_make(&colours, h->fine < 30 ? h->fine : h264_colour_fine[h->fine - 30]);
	h264_begin(&o, 0x65);
	h264_number(&o, row * h->across);
	h264_number(&o, 7);
	h264_number(&o, 0);
	h264_bits(&o, 0, 4);
	h264_number(&o, h->number & 1);
	h264_bits(&o, 0, 2);
	h264_signed(&o, h->fine - 26);
	h264_number(&o, 1);	/* the edges of the blocks stay as they are, that saves the decoder time */
	for (unsigned int i = 0; i < 16; i++) {
		unsigned int y = row * 16 + i;

		from[i] = (const unsigned int *)(uyvy + (y < h->height ? y : h->height - 1) * h->width * 2);
	}
	for (unsigned int x = 0; x < h->across; x++)
		h264_macroblock(&o, &s, &colours, &left, from, x);
	h264_end(&o);
	return o.full ? 0 : o.at - out;
}
