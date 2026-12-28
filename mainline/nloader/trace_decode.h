/*
 * What an ARM or Thumb store instruction writes, so that trace.c can do the write itself. Plain C without divisions, tested on a PC against an emulated processor.
 * Knows the stores that compilers use for hardware registers: one byte, half word, word or two words, and store multiple. No floating point or NEON stores.
 */
struct store {
	unsigned int count, size, at;		/* number of values, bytes of each, address of the first */
	unsigned int value[16];
	unsigned int back, base;		/* register that gets a new value and that value, back = 16 if none */
	unsigned int length;			/* of the instruction */
};

static unsigned int bits_of(unsigned int list)
{
	unsigned int n = 0;

	for (; list; list &= list - 1)
		n++;
	return n;
}

static int store_one(struct store *s, unsigned int size, unsigned int at, unsigned int v)
{
	s->count = 1;
	s->size = size;
	s->at = at;
	s->value[0] = size == 4 ? v : size == 2 ? v & 0xffff : v & 0xff;
	return 1;
}

/* Registers are stored in order from the lowest address up. */
static int store_list(struct store *s, const unsigned int *r, unsigned int list, unsigned int at)
{
	if (!list || list & 0x8000)
		return 0;
	s->count = 0;
	s->size = 4;
	s->at = at;
	for (unsigned int i = 0; i < 15; i++)
		if (list >> i & 1)
			s->value[s->count++] = r[i];
	return 1;
}

/* One transfer with an offset: p = use the new address, w = keep it. Without p it is always kept. */
static unsigned int indexed(struct store *s, unsigned int rn, unsigned int base, unsigned int offset, unsigned int p, unsigned int u, unsigned int w)
{
	unsigned int moved = u ? base + offset : base - offset;

	if (!p || w) {
		s->back = rn;
		s->base = moved;
	}
	return p ? moved : base;
}

static int decode_thumb(const unsigned short *code, const unsigned int *r, struct store *s)
{
	unsigned int a = code[0], b, rn = a >> 3 & 7, rt = a & 7, size, at;

	s->length = 2;
	if (a >> 9 == 0x28)						/* str, strh, strb [rn, rm] */
		return store_one(s, 4, r[rn] + r[a >> 6 & 7], r[rt]);
	if (a >> 9 == 0x29)
		return store_one(s, 2, r[rn] + r[a >> 6 & 7], r[rt]);
	if (a >> 9 == 0x2a)
		return store_one(s, 1, r[rn] + r[a >> 6 & 7], r[rt]);
	if (a >> 11 == 0x0c)						/* [rn, #imm5] */
		return store_one(s, 4, r[rn] + (a >> 6 & 31) * 4, r[rt]);
	if (a >> 11 == 0x0e)
		return store_one(s, 1, r[rn] + (a >> 6 & 31), r[rt]);
	if (a >> 11 == 0x10)
		return store_one(s, 2, r[rn] + (a >> 6 & 31) * 2, r[rt]);
	if (a >> 11 == 0x18) {						/* stmia rn!, {list} */
		rn = a >> 8 & 7;
		s->back = rn;
		s->base = r[rn] + 4 * bits_of(a & 0xff);
		return store_list(s, r, a & 0xff, r[rn]);
	}
	if (a >> 11 < 0x1d)
		return 0;
	b = code[1];
	s->length = 4;
	rn = a & 15;
	rt = b >> 12;
	if (rn == 15)
		return 0;
	if ((a & 0xff10) == 0xf800 && (a >> 5 & 3) != 3) {
		size = 1 << (a >> 5 & 3);
		if (rt == 15)
			return 0;
		if (a & 0x80)						/* [rn, #imm12] */
			at = r[rn] + (b & 0xfff);
		else if (b & 0x800) {					/* [rn, #+-imm8] with write back */
			if (!(b & 0x500) || ((b & 0x100) && rn == rt))
				return 0;
			at = indexed(s, rn, r[rn], b & 0xff, b >> 10 & 1, b >> 9 & 1, b >> 8 & 1);
		} else if (!(b & 0xfc0) && (b & 15) != 15)		/* [rn, rm, lsl #n] */
			at = r[rn] + (r[b & 15] << (b >> 4 & 3));
		else
			return 0;
		return store_one(s, size, at, r[rt]);
	}
	if ((a & 0xfe50) == 0xe840 && a & 0x120) {			/* strd */
		if (rt == 15 || (b >> 8 & 15) == 15)
			return 0;
		s->at = indexed(s, rn, r[rn], (b & 0xff) * 4, a >> 8 & 1, a >> 7 & 1, a >> 5 & 1);
		s->count = 2;
		s->size = 4;
		s->value[0] = r[rt];
		s->value[1] = r[b >> 8 & 15];
		return 1;
	}
	if ((a & 0xffd0) == 0xe880 || (a & 0xffd0) == 0xe900) {		/* stmia, stmdb */
		unsigned int down = a >> 8 & 1, n = 4 * bits_of(b);

		if (a & 0x20) {
			if (b >> rn & 1)
				return 0;
			s->back = rn;
			s->base = down ? r[rn] - n : r[rn] + n;
		}
		return store_list(s, r, b, down ? r[rn] - n : r[rn]);
	}
	return 0;
}

static int decode_arm(unsigned int a, const unsigned int *r, struct store *s)
{
	unsigned int rn = a >> 16 & 15, rt = a >> 12 & 15, p = a >> 24 & 1, u = a >> 23 & 1, w = a >> 21 & 1, offset, n;

	s->length = 4;
	if (a >> 28 == 15 || a >> 20 & 1 || rn == 15)			/* bit 20: a load */
		if (a >> 28 == 15 || rn == 15 || (a & 0x0e000000) != 0)
			return 0;
	if ((a & 0x0e000000) == 0x04000000 || (a & 0x0e000010) == 0x06000000) {
		if (rt == 15)
			return 0;
		offset = a & 0xfff;
		if (a & 0x02000000) {					/* only the shift to the left */
			if (a & 0x60 || (a & 15) == 15)
				return 0;
			offset = r[a & 15] << (a >> 7 & 31);
		}
		return store_one(s, a >> 22 & 1 ? 1 : 4, indexed(s, rn, r[rn], offset, p, u, w), r[rt]);
	}
	if ((a & 0x0e000090) == 0x00000090 && (a & 0x60) && !(a & 0x00100000)) {
		n = a >> 5 & 3;						/* 1 strh, 2 ldrd, 3 strd */
		if (n == 2 || rt == 15 || (n == 3 && (rt & 1 || rt == 14)) || (!p && w) || (!(a >> 22 & 1) && (a & 15) == 15))
			return 0;
		offset = a >> 22 & 1 ? (a >> 4 & 0xf0) | (a & 15) : r[a & 15];
		s->at = indexed(s, rn, r[rn], offset, p, u, w);
		if (n == 1)
			return store_one(s, 2, s->at, r[rt]);
		s->count = 2;
		s->size = 4;
		s->value[0] = r[rt];
		s->value[1] = r[rt + 1];
		return 1;
	}
	if ((a & 0x0e500000) == 0x08000000) {				/* stm */
		n = 4 * bits_of(a & 0xffff);
		if (w) {
			if (a >> rn & 1)
				return 0;
			s->back = rn;
			s->base = u ? r[rn] + n : r[rn] - n;
		}
		return store_list(s, r, a & 0xffff, u ? r[rn] + (p ? 4 : 0) : r[rn] - n + (p ? 0 : 4));
	}
	return 0;
}

/* r holds r0 to r14. Returns 0 for anything else than a known store. */
static int decode(const void *code, int thumb, const unsigned int *r, struct store *s)
{
	s->back = 16;
	return thumb ? decode_thumb(code, r, s) : decode_arm(*(const unsigned int *)code, r, s);
}

/* The condition bits of the processor state after one more instruction of an if-then block. */
static unsigned int after_it(unsigned int psr)
{
	unsigned int it = (psr >> 25 & 3) | (psr >> 8 & 0xfc);

	it = it & 7 ? (it & 0xe0) | (it << 1 & 0x1f) : 0;
	return (psr & ~0x0600fc00u) | (it & 3) << 25 | (it & 0xfc) << 8;
}
