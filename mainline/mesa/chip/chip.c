/* SPDX-License-Identifier: MIT */
#include "chip.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BITS(v, first, last) ((uint32_t)(v) >> (first) & ((2u << ((last) - (first))) - 1))
#define F(i, n) for (int i = 0; i < (int)(n); i++)
enum { REGS = 0x600, CODE = 4096, TEMPS = 8 };

struct vec { float x[4]; };
struct vertex { struct vec v[16]; };

struct chip {
	chip_memory memory; void *data;
	int errors;
	uint32_t reg[REGS], code[CODE][2], table[128], code_at, table_at, const_at;
	bool written[REGS], code_written[CODE], table_written[128], const_written[256], half;
	struct vec constant[256];
	uint8_t *colour, *depth;
	int width, height;
};

__attribute__((format(printf, 2, 3))) static void bad(struct chip *c, const char *format, ...)
{
	va_list a;
	if (c->errors++ >= 20) return;
	fputs("chip: ", stderr); va_start(a, format); vfprintf(stderr, format, a); va_end(a); fputc('\n', stderr);
}

static float float_of(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static void *memory(struct chip *c, uint32_t at, uint32_t size, const char *what)
{
	void *p = c->memory(c->data, at, size);
	if (!p) bad(c, "no memory at %08x, %u bytes, for %s", at, size, what);
	return p;
}

/* Place of a point in a picture made of tiles, in points */
static uint32_t tiled(uint32_t x, uint32_t y, uint32_t width)
{
	uint32_t z = 0;
	F(b, 3) z |= (x >> b & 1) << 2 * b | (y >> b & 1) << (2 * b + 1);
	return (y / 8 * (width / 8) + x / 8) * 64 + z;
}

struct chip *chip_new(chip_memory memory, void *data)
{
	struct chip *c = calloc(1, sizeof *c);
	c->memory = memory; c->data = data;
	return c;
}

int chip_fill(struct chip *c, uint32_t start, uint32_t end, uint32_t value, uint32_t control)
{
	uint32_t size = 2 + BITS(control, 8, 9), mask = control >> 24; uint8_t *p;
	c->errors = 0;
	if (start % 8 || end % 8 || end <= start || size > 4) { bad(c, "fill from %08x to %08x, %u bytes", start, end, size); return c->errors; }
	if (!(p = memory(c, start, end - start, "a fill"))) return c->errors;
	for (uint32_t i = 0; i + size <= end - start; i += size) F(b, size) if (mask >> b & 1) p[i + b] = value >> 8 * b;
	return c->errors;
}

static const uint8_t size_of[5] = { 4, 3, 2, 2, 2 };

static uint32_t to_rgba(uint32_t v, uint32_t format)	/* red in the highest byte, as in a copy */
{
	uint32_t r, g, b, a = 255;
	switch (format) {
	case 0: return v;
	case 1: return v << 8 | 255;
	case 2: r = v >> 11; g = v >> 5 & 63; b = v & 31; return (r << 3 | r >> 2) << 24 | (g << 2 | g >> 4) << 16 | (b << 3 | b >> 2) << 8 | a;
	case 3: r = v >> 11; g = v >> 6 & 31; b = v >> 1 & 31; return (r << 3 | r >> 2) << 24 | (g << 3 | g >> 2) << 16 | (b << 3 | b >> 2) << 8 | (v & 1) * 255;
	default: return (v >> 12) * 17u << 24 | (v >> 8 & 15) * 17 << 16 | (v >> 4 & 15) * 17 << 8 | (v & 15) * 17;
	}
}

static uint32_t from_rgba(uint32_t v, uint32_t format)
{
	uint32_t r = v >> 24, g = v >> 16 & 255, b = v >> 8 & 255, a = v & 255;
	switch (format) {
	case 0: return v;
	case 1: return v >> 8;
	case 2: return r >> 3 << 11 | g >> 2 << 5 | b >> 3;
	case 3: return r >> 3 << 11 | g >> 3 << 6 | b >> 3 << 1 | a >> 7;
	default: return r >> 4 << 12 | g >> 4 << 8 | b >> 4 << 4 | a >> 4;
	}
}

int chip_copy(struct chip *c, uint32_t from, uint32_t to, uint32_t size_to, uint32_t size_from, uint32_t config, uint32_t length, uint32_t gap_from, uint32_t gap_to)
{
	uint32_t w_to = size_to & 0xffff, h_to = size_to >> 16, w_from = size_from & 0xffff, h_from = size_from >> 16, f = BITS(config, 8, 10), t = BITS(config, 12, 14); uint8_t *a, *b;
	c->errors = 0;
	if (config & 1 << 3) {
		/* pieces and the gaps after them, in units of 16 bytes: gap << 16 | piece */
		uint32_t pa = (gap_from & 0xffff) * 16, ga = (gap_from >> 16) * 16, pb = (gap_to & 0xffff) * 16, gb = (gap_to >> 16) * 16;
		if ((ga && !pa) || (gb && !pb)) { bad(c, "plain copy with gaps %08x and %08x", gap_from, gap_to); return c->errors; }
		a = memory(c, from, length + (ga ? length / pa * ga : 0), "a copy"); b = memory(c, to, length + (gb ? length / pb * gb : 0), "a copy");
		if (!a || !b) return c->errors;
		if (!ga && !gb) memmove(b, a, length);
		else for (uint32_t i = 0; i < length; i++) b[gb ? i + i / pb * gb : i] = a[ga ? i + i / pa * ga : i];
		return c->errors;
	}
	if (config & ~0x7703u) bad(c, "copy with config %08x", config);
	/* with two different sizes the real chip only writes the first row of tiles. Nobody needs that */
	if (f > 4 || t > 4 || w_to != w_from || h_to != h_from || w_to % 16 || h_to % 8 || !w_to || !h_to) { bad(c, "copy of %ux%u format %u to %ux%u format %u", w_from, h_from, f, w_to, h_to, t); return c->errors; }
	a = memory(c, from, w_from * h_to * size_of[f], "a copy"); b = memory(c, to, w_to * h_to * size_of[t], "a copy");
	if (a && b) F(y, h_to) F(x, w_to) {
		uint32_t line = config & 1 ? h_to - 1 - y : (uint32_t)y, s = config & 2 ? line * w_to + x : tiled(x, line, w_from), d = config & 2 ? tiled(x, y, w_to) : y * w_to + x, v = 0;
		memcpy(&v, a + s * size_of[f], size_of[f]); v = from_rgba(to_rgba(v, f), t); memcpy(b + d * size_of[t], &v, size_of[t]);
	}
	return c->errors;
}

/* --- Programs --- */

struct run {
	struct chip *c;
	struct vec r[TEMPS], v[16], a[2];
	uint8_t whole[2];	/* components of a registers that hold a whole number, good for addresses only */
	struct vec in[16], out[16];	/* vertex programs reach these relative to a0 only, which they get from v0 */
	bool flag[4], no_flags, pixel, killed;
	int ready[TEMPS][4], ready_v[16][4];	/* the step at which a component may be used */
	int slow[4];		/* the last steps with a slow operation */
	int step;
	uint32_t loading;	/* v registers that wait for a texture */
	const struct vertex *dx, *dy;
	unsigned kept, inputs;
};

static struct vec texture(struct chip *c, unsigned unit, const float *at, const float *size);

enum { OUT = 1000, IN = 2000 };	/* what v0.x and v0.y point to when a vertex program starts */

/*
 * What a number in an instruction is relative to. Constants: bit 0 is on, bits 1 and 2 are the component of a0, or of a1 with bit 3.
 * Inputs of vertex programs were only seen with 2 (a0.y), outputs with 1 (a0.x).
 */
static int base(struct run *q, uint32_t field, uint32_t known, int at)
{
	float f = (known ? field == known : field & 1) ? q->a[field >> 3].x[field >> 1 & 3] : NAN;
	if (!isfinite(f)) { bad(q->c, "%x: relative to %x, which is unknown or not set", at, field); return 0; }
	return f;
}

/* Numbers have 16 bits after the point, measured with 1 + 2^-n - 1 */
static float short_float(float f) { uint32_t u; memcpy(&u, &f, 4); if ((u >> 23 & 255) != 255) u &= ~127u; memcpy(&f, &u, 4); return f; }

/* care: the components that matter. The others may be anything. */
static struct vec operand(struct run *q, uint32_t file, uint32_t number, uint32_t selector, uint32_t built, bool negative, int at, bool sync, uint32_t care)
{
	static const float known[4] = { 0, .5f, 1, NAN }; struct chip *c = q->c; struct vec s = { { NAN, NAN, NAN, NAN } }, o; bool used = false; const int *ready = NULL;
	F(i, 4) if (care >> i & 1) used |= !(built & (i == 3 ? 2 : 1));
	if (!used) {}
	else if (file == 0) { if (number >= TEMPS) bad(c, "%x: r%u", at, number); else { s = q->r[number]; ready = q->ready[number]; } }
	else if (file == 2) { if (number > 1) bad(c, "%x: a%u", at, number); else { s = q->a[number]; F(i, 4) if (care >> i & 1 && !(built & (i == 3 ? 2 : 1)) && q->whole[number] >> (selector >> 2 * i & 3) & 1) bad(c, "%x: the whole number in a%u is used as a floating point number", at, number); } }
	else if (file == 4) {
		if (number >= IN && number < IN + q->inputs && !q->pixel) s = q->in[number - IN];
		else if (number >= q->kept || number > 15) bad(c, "%x: v%u of %u", at, number, q->kept); else { s = q->v[number]; ready = q->ready_v[number]; }
		if (q->loading >> number & 1) { if (!sync) bad(c, "%x: v%u is read without waiting for the texture", at, number); q->loading &= ~(1u << number); }
	} else if (file == 8) { if (number > 255 || !c->const_written[number]) bad(c, "%x: constant %u was never set", at, number); else s = c->constant[number]; }
	else bad(c, "%x: file %x", at, file);
	if (ready) F(i, 4) if (care >> i & 1 && !(built & (i == 3 ? 2 : 1)) && ready[selector >> 2 * i & 3] > q->step) { bad(c, "%x: register %u of file %u is not ready", at, number, file); break; }
	F(i, 4) { uint32_t k = selector >> 2 * i & 3; o.x[i] = built & (i == 3 ? 2 : 1) ? known[k] : s.x[k]; if (negative) o.x[i] = -o.x[i]; }
	return o;
}

static bool holds(struct run *q, uint32_t hi) { F(i, 4) { uint32_t w = hi >> (18 - 2 * i) & 3; if (w < 2 && q->flag[i] != w) return false; } return true; }

/* Runs a program. The pixel programs of four neighbours run together, for the texture sizes. */
static void go(struct run *q, int runs, uint32_t start)
{
	struct chip *c = q->c; uint32_t at = start, back[4]; int depth = 0, steps = 0; uint32_t past = 0;	/* 2 bits for each step: reads a v register, writes one */ bool any;
	for (;;) {
		if (++steps > 20000 || at >= CODE || !c->code_written[at]) { bad(c, "program %x is lost at %x", start, at); return; }
		F(i, runs) q[i].step = steps;
		uint32_t here = at, lo = c->code[at][0], hi = c->code[at][1], op = BITS(hi, 20, 27), n = BITS(hi, 8, 11), kind = BITS(hi, 16, 19), t = c->table[lo & 127]; at++; past <<= 2;
		if (!lo && !hi) continue;
		if (!op) {
			switch (BITS(hi, 12, 15)) {
			case 1: if (depth == 4) { bad(c, "%x: too many calls", here); return; } back[depth++] = at; at = BITS(lo, 0, 11); break;
			case 2: if (!depth) { bad(c, "%x: return from nowhere", here); return; } at = back[--depth]; break;
			case 3: at = BITS(lo, 0, 11); break;
			case 4: F(i, runs) F(k, 4) if (q[i].slow[k] && q[i].slow[k] + 3 >= steps) { bad(c, "%x: ends before a slow result is there", here); return; } return;
			case 5: case 13: break;
			default: bad(c, "%x: unknown %08x_%08x", here, lo, hi); return;
			}
			continue;
		}
		if (op == 0x24 || op == 0x3d) {
			any = holds(q, hi); F(i, runs) if (holds(q + i, hi) != any) { bad(c, "%x: neighbours part ways", here); return; }
			if (any != (op == 0x3d && hi >> 10 & 1)) at = BITS(lo, 0, 11);
			continue;
		}
		if (op == 0x2a) {	/* Leaves out the pixel if the condition holds. Only this form was seen. */
			if (lo != 2 || c->code[at][1] != 0x5000 || c->code[at + 1][1] != 0xd000) bad(c, "%x: unknown form of leaving out pixels", here);
			if (q->no_flags) bad(c, "%x: the comparison is forgotten", here);
			F(i, runs) if (holds(q + i, hi)) q[i].killed = true;
			at += 2; continue;
		}
		if (op == 0x0e) { F(i, runs) F(k, 4) if (hi >> (4 + k) & 1) q[i].a[n & 1].x[k] = lo; continue; }
		if (!c->table_written[lo & 127]) bad(c, "%x: operand entry %u was never set", here, lo & 127);
		uint32_t fa = BITS(hi, 5, 7) << 1, na = lo >> 28, fb = BITS(lo, 20, 23), nb = BITS(lo, 12, 19), relative = BITS(lo, 24, 27), mask = BITS(t, 26, 29), care = op == 2 ? 15 : op == 4 || op == 5 || op == 7 || op == 8 ? 1 : mask; bool sync = hi >> 29 & 1;
		bool two = op == 1 || op == 3 || op == 0xf || op == 0x1c || op == 0x1d || op == 0x1e;
		if (fa == 8) na |= (hi & 15) << 4;
		if (hi >> 31 && (q->pixel || kind != 8 || !relative)) bad(c, "%x: writes an output in an unknown way", here);
		if (relative && !(hi >> 31) && fa != 8 && fa != 4) bad(c, "%x: a relative operand of file %x", here, fa);
		if (two && fa == 8 && (fb & 8)) bad(c, "%x: two constants", here);
		if (two && fa == 4 && fb == 4) bad(c, "%x: two v registers", here);
		past |= (fa == 4 || (two && fb == 4)) | (op != 0x20 && op != 0x1e && kind == 8) << 1;
		if (!sync && past & 1 && past & 8 && past & (past & 4 ? 0xa0 : 0x20)) bad(c, "%x: reads a v register too soon after others were written", here);
		if (!sync && past & 1 && past & 0x20 && relative == 0 && op != 0x1e && op != 0x20 && ((fa == kind >> 1 && na == n) || (two && fb == kind >> 1 && nb == n))) bad(c, "%x: reads a v register and overwrites an operand too soon after a write", here);
		if (sync && q->pixel && kind == 8 && op != 0x1e && op != 0x20) bad(c, "%x: waits for a texture and writes a v register", here);
		if (hi >> 29 & 1 && q->pixel) {	/* other pixels run while these wait, with the same r registers */
			F(i, runs) { F(k, TEMPS) F(j, 4) q[i].r[k].x[j] = NAN; q[i].no_flags = true; if (fa == 4) q[i].loading &= ~(1u << na); if (two && fb == 4) q[i].loading &= ~(1u << nb); }
		}
		if (op == 0x20) {
			unsigned unit = BITS(lo, 18, 20); struct vec p[4]; float size[4] = { 0 };
			if (!q->pixel || BITS(hi, 14, 16) != unit) { bad(c, "%x: texture unit %u and %u", here, unit, BITS(hi, 14, 16)); return; }
			F(i, runs) p[i] = operand(q + i, fa, na, BITS(t, 13, 20), BITS(t, 21, 22), t >> 25 & 1, here, sync, 15);
			F(k, 2) { size[k] = p[1].x[k] - p[0].x[k]; size[2 + k] = p[2].x[k] - p[0].x[k]; }
			F(i, runs) { q[i].v[n] = texture(c, unit, p[i].x, size); q[i].loading |= 1u << n; }
			continue;
		}
		F(i, runs) {
			struct run *p = q + i; struct vec a, b = { { 0 } }, o; struct vec *to; unsigned na_ = na;
			if (relative && !(hi >> 31)) na_ += base(p, relative, fa == 4 ? 2 : 0, here);
			{ uint8_t w[2] = { p->whole[0], p->whole[1] }; if (op == 0x1a) p->whole[0] = p->whole[1] = 0; a = operand(p, fa, na_, BITS(t, 13, 20), BITS(t, 21, 22), t >> 25 & 1, here, sync, care); p->whole[0] = w[0]; p->whole[1] = w[1]; }
			if (two) b = operand(p, fb == 9 ? 8 : fb, fb == 9 ? nb + (int)p->a[1].x[0] : nb, BITS(t, 0, 7), BITS(t, 8, 9), t >> 12 & 1, here, sync, care);
			switch (op) {
			case 0x01: F(k, 4) o.x[k] = a.x[k] + b.x[k]; break;
			case 0x02: o.x[0] = a.x[0] + a.x[1] + a.x[2] + a.x[3]; F(k, 4) o.x[k] = o.x[0]; break;
			case 0x03: F(k, 4) o.x[k] = a.x[k] == 0 || b.x[k] == 0 ? 0 : a.x[k] * b.x[k]; break;	/* on the chip infinite * 0 is 0 (tools/gpu/explore.py numbers) */
			case 0x04: F(k, 4) o.x[k] = 1 / a.x[0]; break;
			case 0x05: F(k, 4) o.x[k] = 1 / sqrtf(a.x[0]); break;
			case 0x07: F(k, 4) o.x[k] = exp2f(a.x[0]); break;
			case 0x08: F(k, 4) o.x[k] = log2f(a.x[0]); break;
			case 0x0c: o = a; break;
			case 0x0f: if (p->no_flags) bad(c, "%x: the comparison is forgotten", here); F(k, 4) o.x[k] = p->flag[k] ? a.x[k] : b.x[k]; break;
			case 0x11: F(k, 4) o.x[k] = floorf(a.x[k]); break;
			case 0x1a: F(k, 4) o.x[k] = a.x[k] + nb; break;
			case 0x1c: F(k, 4) o.x[k] = a.x[k] > b.x[k] ? a.x[k] : b.x[k]; break;
			case 0x1d: F(k, 4) o.x[k] = a.x[k] < b.x[k] ? a.x[k] : b.x[k]; break;
			case 0x1e:
				F(k, 4) p->flag[k] = kind == 0 ? a.x[k] < b.x[k] : kind == 1 ? a.x[k] <= b.x[k] : kind == 2 ? a.x[k] > b.x[k] : kind == 3 ? a.x[k] >= b.x[k] : kind == 4 ? a.x[k] == b.x[k] : a.x[k] != b.x[k];
				if (kind > 5) bad(c, "%x: comparison %u", here, kind);
				p->no_flags = false;
				continue;
			default: bad(c, "%x: unknown operation %08x_%08x", here, lo, hi); return;
			}
			bool slow = op == 4 || op == 5 || op == 7 || op == 8;
			F(k, 4) o.x[k] = short_float(o.x[k]);
			F(k, 4) if (!slow && kind == 0 && p->slow[k] && p->slow[k] + 3 == steps) bad(c, "%x: arrives together with a slow result", here);
			if (slow) {
				F(k, 4) if (p->slow[k] && p->slow[k] + 4 > steps) bad(c, "%x: the slow unit is busy", here);
				p->slow[steps & 3] = steps; if (kind != 0) bad(c, "%x: a slow result only goes to an r register", here);
			}
			if (kind == 0) { if (n >= TEMPS) { bad(c, "%x: writes r%u", here, n); return; } to = &p->r[n]; F(k, 4) if (mask >> k & 1) p->ready[n][k] = slow ? steps + 4 : 0; }
			else if (kind == 4) to = &p->a[n & 1];
			else if (hi >> 31) {
				int o = n + base(p, relative, 1, here) - OUT;
				if (o < 0 || o >= 16) { bad(c, "%x: writes an output that is none", here); return; }
				to = &p->out[o];
			} else if (kind == 8) { if (n >= p->kept) { bad(c, "%x: writes v%u of %u", here, n, p->kept); return; } to = &p->v[n]; F(k, 4) if (mask >> k & 1) p->ready_v[n][k] = steps + 2; }
			else { bad(c, "%x: writes file %u", here, kind); return; }
			if (kind == 4) p->whole[n & 1] = (p->whole[n & 1] & ~mask) | (op == 0x11 || op == 0x1a ? mask : 0);
			F(k, 4) if (mask >> k & 1) to->x[k] = o.x[k];
		}
	}
}

/* --- Textures --- */

static uint32_t wrap(int x, int size, uint32_t how, bool *border)
{
	int m;
	switch (how) {
	case 0: return x < 0 ? 0 : x >= size ? size - 1 : x;
	case 1: if (x < 0 || x >= size) *border = true; return x < 0 || x >= size ? 0 : x;
	case 2: m = x % size; return m < 0 ? m + size : m;
	default: m = x % (2 * size); if (m < 0) m += 2 * size; return m < size ? m : 2 * size - 1 - m;
	}
}

static struct vec texel(struct chip *c, const uint8_t *p, uint32_t format, int x, int y, int w, int h, int stride, uint32_t sampler)
{
	bool border = false; uint32_t ux = wrap(x, w, BITS(sampler, 12, 15), &border), uy = wrap(y, h, BITS(sampler, 8, 11), &border), i = tiled(ux, uy, stride), v; struct vec o;
	if (border) { bad(c, "a texture border"); return (struct vec){ { 0 } }; }
	switch (format) {
	case 0x19: memcpy(&v, p + 4 * i, 4); F(k, 4) o.x[k] = (v >> 8 * k & 255) / 255.f; return o;	/* AABBGGRR */
	case 3: v = p[2 * i] | p[2 * i + 1] << 8; return (struct vec){ { (v >> 11) / 31.f, (v >> 5 & 63) / 63.f, (v & 31) / 31.f, 1 } };
	case 2: v = p[2 * i] | p[2 * i + 1] << 8; return (struct vec){ { (v >> 11) / 31.f, (v >> 6 & 31) / 31.f, (v >> 1 & 31) / 31.f, v & 1 } };
	case 4: v = p[2 * i] | p[2 * i + 1] << 8; F(k, 4) o.x[k] = (v >> (12 - 4 * k) & 15) / 15.f; return o;
	case 5: v = p[2 * i]; return (struct vec){ { v / 255.f, v / 255.f, v / 255.f, p[2 * i + 1] / 255.f } };
	case 7: return (struct vec){ { p[i] / 255.f, p[i] / 255.f, p[i] / 255.f, 1 } };
	default: return (struct vec){ { 0, 0, 0, p[i] / 255.f } };
	}
}

static struct vec texture(struct chip *c, unsigned unit, const float *at, const float *size)
{
	const uint32_t *r = c->reg + 0x581 + 11 * unit, sampler = c->reg[0x5dd + unit]; uint32_t format = r[14], levels = (r[7] >> 16) + 1, address = r[8] << 3; float lod; struct vec none = { { 0 } };
	int w = r[6] >> 16, h = r[6] & 0xffff, w0 = r[5] >> 16, h0 = r[5] & 0xffff, bytes = format == 0x19 ? 4 : format <= 5 ? 2 : 1;
	if ((c->reg[0x581] >> 4 * unit & 15) != unit || c->reg[0x582] != c->reg[0x581]) bad(c, "texture unit %u uses the settings %08x %08x", unit, c->reg[0x581], c->reg[0x582]);
	if (!(c->reg[0x580] & 1) || !(c->reg[0x583] >> unit & 1) || !(sampler & 1)) { bad(c, "texture unit %u is off", unit); return none; }
	if (w0 % 8 || w0 < w || h0 != ((h + 7) & ~7) || !w || !h || (format != 0x19 && format != 3 && format != 2 && format != 4 && format != 5 && format != 7 && format != 8)) { bad(c, "texture of %dx%d in %dx%d, format %x", w, h, w0, h0, format); return none; }
	if (levels > 1 && ((w & (w - 1)) || (h & (h - 1)))) bad(c, "smaller pictures of a %dx%d texture", w, h);
	lod = log2f(fmaxf(1e-9f, fmaxf(hypotf(size[0] * w, size[1] * h), hypotf(size[2] * w, size[3] * h))));
	bool smooth = lod > 0 ? sampler >> 2 & 1 : sampler >> 1 & 1; int first = 0; float part = 0; struct vec sum = none;
	if (levels > 1 && lod > 0) { float l = fminf(lod, levels - 1); if (sampler >> 24 & 1) { first = l; part = l - first; } else first = l + .5f; }
	F(k, part > 0 ? 2 : 1) {
		uint32_t place = address; int lw = w, lh = h; float share = k ? part : 1 - part;
		F(l, first + k) { place += lw * lh * bytes; lw /= 2; lh /= 2; }
		int stride = first + k ? (lw + 7) & ~7 : w0, high = (lh + 7) & ~7; const uint8_t *p = memory(c, place, stride * high * bytes, "a texture"); float x = at[0] * lw, y = at[1] * lh;
		if (!p) return none;
		if (!(fabsf(x) < 1e9f && fabsf(y) < 1e9f)) { bad(c, "texture place %g, %g", at[0], at[1]); return none; }
		if (!smooth) { struct vec o = texel(c, p, format, floorf(x), floorf(y), lw, lh, stride, sampler); F(j, 4) sum.x[j] += share * o.x[j]; continue; }
		float fx = floorf(x - .5f), fy = floorf(y - .5f), sx = x - .5f - fx, sy = y - .5f - fy;
		F(m, 4) { struct vec o = texel(c, p, format, (int)fx + (m & 1), (int)fy + (m >> 1), lw, lh, stride, sampler); float s = (m & 1 ? sx : 1 - sx) * (m >> 1 ? sy : 1 - sy) * share; F(j, 4) sum.x[j] += s * o.x[j]; }
	}
	return sum;
}

/* --- Pixels --- */

static bool compare(uint32_t f, uint32_t a, uint32_t b)
{
	switch (f) { case 0: return false; case 1: return true; case 2: return a == b; case 3: return a != b; case 4: return a < b; case 5: return a <= b; case 6: return a > b; default: return a >= b; }
}

static uint32_t stencil(uint32_t op, uint32_t v, uint32_t ref)
{
	switch (op) { case 0: return v; case 1: return 0; case 2: return ref; case 3: return v < 255 ? v + 1 : v; case 4: return v ? v - 1 : 0; case 5: return ~v & 255; case 6: return (v + 1) & 255; default: return (v - 1) & 255; }
}

static float factor(uint32_t f, int k, const float *s, const float *d, const float *constant)
{
	switch (f) {
	case 0: return 0; case 1: return 1; case 2: return s[k]; case 3: return 1 - s[k]; case 4: return d[k]; case 5: return 1 - d[k]; case 6: return s[3]; case 7: return 1 - s[3];
	case 8: return d[3]; case 9: return 1 - d[3]; case 10: return constant[k]; case 11: return 1 - constant[k]; case 12: return constant[3]; case 13: return 1 - constant[3];
	default: return k == 3 ? 1 : fminf(s[3], 1 - d[3]);
	}
}

static const uint8_t dither[4][4] = { { 12, 0, 12, 0 }, { 4, 8, 4, 8 }, { 12, 0, 12, 0 }, { 4, 8, 4, 8 } };	/* measured */

static void pixel(struct chip *c, int x, int y, struct vec *out)
{
	bool two = c->reg[0x110] == 0x40000;	/* RGBA4, two bytes */
	const uint32_t *r = c->reg; uint32_t i = tiled(x, y, c->width), rgba = 0, old, test = r[0x104], st = r[0x105], ds = 0, dt = r[0x107], enable = r[0x107] >> 8 & 15; float s[4], d[4], constant[4]; uint8_t p[4];
	F(k, 4) { s[k] = out[1].x[k]; if (isnan(s[k])) { bad(c, "a colour that is no number at %d, %d", x, y); return; } s[k] = fminf(1, fmaxf(0, s[k])); rgba |= (uint32_t)(s[k] * 255 + .5f) << 8 * k; }
	if ((test & 1) && !compare(BITS(test, 4, 6), rgba >> 24, BITS(test, 8, 15))) return;
	if ((st & 1) || (dt & 1)) {
		uint32_t ref = BITS(st, 16, 23), mask = st >> 24, keep = BITS(st, 8, 15), v, z = fminf(1, fmaxf(0, out[0].x[2])) * 0xffffff, op; bool pass = true, near = true;
		memcpy(&ds, c->depth + 4 * i, 4); v = ds & 255;	/* the stencil is the lowest byte */
		if (st & 1) pass = compare(BITS(st, 4, 6), ref & mask, v & mask);
		if (dt & 1) near = compare(BITS(dt, 4, 6), z, ds >> 8);
		if (st & 1) {
			if (!(r[0x10d] & 1) || !(r[0x10e] & 1)) bad(c, "stencil test without the buffer");
			op = BITS(r[0x106], pass ? near ? 8 : 4 : 0, pass ? near ? 10 : 6 : 2); v = (v & ~keep) | (stencil(op, v, ref) & keep);
		}
		if ((dt & 1) && !(r[0x10d] & 2)) bad(c, "depth test without the buffer");
		if (pass && near && (dt & 1) && (dt >> 12 & 1)) { if (!(r[0x10e] & 2)) bad(c, "depth is written without the buffer"); ds = (ds & 255) | z << 8; }
		ds = (ds & ~255u) | v; memcpy(c->depth + 4 * i, &ds, 4);
		if (!pass || !near) return;
	}
	if (!enable) return;
	if (!r[0x10c]) { bad(c, "colours are written without the buffer"); return; }
	if (two) { uint16_t v; memcpy(&v, c->colour + 2 * i, 2); old = (v >> 12) * 0x11 | (v >> 8 & 15) * 0x1100 | (v >> 4 & 15) * 0x110000 | (v & 15) * 0x11000000u; }
	else memcpy(&old, c->colour + 4 * i, 4);
	F(k, 4) { d[k] = (old >> 8 * k & 255) / 255.f; constant[k] = BITS(r[0x103], 8 * k, 8 * k + 7) / 255.f; }
	if (r[0x100] == 0x100) {
		uint32_t b = r[0x101];
		if (b != 0x01010000 && !r[0x10b]) bad(c, "blending without reading the buffer");
		F(k, 4) {
			uint32_t e = k == 3 ? BITS(b, 8, 10) : BITS(b, 0, 2); float fs = factor(k == 3 ? BITS(b, 24, 27) : BITS(b, 16, 19), k, s, d, constant), fd = factor(k == 3 ? b >> 28 : BITS(b, 20, 23), k, s, d, constant), o;
			o = e == 0 ? s[k] * fs + d[k] * fd : e == 1 ? s[k] * fs - d[k] * fd : e == 2 ? d[k] * fd - s[k] * fs : NAN;
			if (e > 2) { bad(c, "blend equation %u", e); return; }
			p[k] = fminf(1, fmaxf(0, o)) * 255 + .5f;
		}
	} else { if (r[0x102] != 3) bad(c, "logic operation %u", r[0x102]); F(k, 4) p[k] = rgba >> 8 * k; }
	if (two) {
		/* the lower half of a colour is cut off. Before that, dithering adds a number that depends on the place. */
		uint16_t v = 0; int add = r[0x115] ? dither[y & 3][x & 3] : 0;
		F(k, 4) { uint32_t q = enable >> k & 1 ? p[k] + (k < 3 ? add : 0) : old >> 8 * k & 255; v |= (q > 255 ? 15 : q >> 4) << (12 - 4 * k); }
		memcpy(c->colour + 2 * i, &v, 2);
	} else F(k, 4) if (enable >> k & 1) c->colour[4 * i + k] = p[k];
}

/* --- Triangles --- */

struct setup { int x0, y0, x1, y1, outputs, kept; };

static void triangle(struct chip *c, const struct setup *u, const struct vertex *a, const struct vertex *b, const struct vertex *d)
{
	const struct vertex *v[3] = { a, b, d }; double x[3], y[3], iw[3], area; float z[3], hw = float_of(c->reg[0x42]), hh = float_of(c->reg[0x43]), cx = (c->reg[0x49] & 0xffff) / 2.f, cy = (c->reg[0x49] >> 16) / 2.f;
	F(i, 3) { const float *p = v[i]->v[0].x; iw[i] = 1.0 / p[3]; x[i] = cx + p[0] * iw[i] * hw; y[i] = cy + p[1] * iw[i] * hh; z[i] = p[2] * iw[i] * .5f + .5f; x[i] = rint(x[i] * 16) / 16; y[i] = rint(y[i] * 16) / 16; }
	area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
	if (area == 0 || !isfinite(area) || (area > 0 && c->reg[0x41] == 1) || (area < 0 && c->reg[0x41] == 2)) return;
	int left = fmax(u->x0, floor(fmin(x[0], fmin(x[1], x[2])))), right = fmin(u->x1, ceil(fmax(x[0], fmax(x[1], x[2])))), low = fmax(u->y0, floor(fmin(y[0], fmin(y[1], y[2])))), high = fmin(u->y1, ceil(fmax(y[0], fmax(y[1], y[2]))));
	for (int qy = low & ~1; qy < high; qy += 2) for (int qx = left & ~1; qx < right; qx += 2) {
		struct run q[4]; bool in[4], any = false;
		F(i, 4) {
			double px = qx + (i & 1) + .5, py = qy + (i >> 1) + .5, w[3], sum = 0; in[i] = true;
			F(k, 3) {
				int m = (k + 1) % 3, n = (k + 2) % 3; double ex = x[n] - x[m], ey = y[n] - y[m];
				w[k] = (ex * (py - y[m]) - ey * (px - x[m])) / area;
				if (area < 0) { ex = -ex; ey = -ey; }
				if (w[k] < 0 || (w[k] == 0 && !(ey < 0 || (ey == 0 && ex < 0)))) in[i] = false;	/* a point on an edge belongs to one side only */
			}
			memset(&q[i], 0, sizeof q[i]); q[i].c = c; q[i].pixel = true; q[i].kept = u->kept; q[i].inputs = u->outputs;
			F(k, TEMPS) F(j, 4) q[i].r[k].x[j] = NAN;
			F(k, 16) F(j, 4) q[i].v[k].x[j] = NAN;
			F(k, 3) sum += w[k] * iw[k];
			q[i].v[0] = (struct vec){ { 0, 0, w[0] * z[0] + w[1] * z[1] + w[2] * z[2], sum } };
			for (int o = 1; o < u->outputs && o < u->kept; o++) F(j, 4) { double s = 0; F(k, 3) s += w[k] * iw[k] * v[k]->v[o].x[j]; q[i].v[o].x[j] = s / sum; }
			if (px < u->x0 || px > u->x1 || py < u->y0 || py > u->y1) in[i] = false;
			any |= in[i];
		}
		if (!any) continue;
		go(q, 4, c->reg[0x443]);
		F(i, 4) if (in[i] && !q[i].killed) pixel(c, qx + (i & 1), qy + (i >> 1), q[i].v);
	}
}

/* Cuts off what is in front of or behind the view, and leaves the sides to the drawn part */
static void clip(struct chip *c, const struct setup *u, const struct vertex *t[3])
{
	struct vertex p[8], n[8]; int count = 3; bool outside;
	F(i, 3) p[i] = *t[i];
	F(plane, 3) {
		int m = 0;
#define SIDE(q) (plane == 2 ? (q).v[0].x[3] - 1e-6f : plane ? (q).v[0].x[3] - (q).v[0].x[2] : (q).v[0].x[3] + (q).v[0].x[2])
		outside = false; F(i, count) outside |= SIDE(p[i]) < 0;
		if (!outside) continue;
		F(i, count) {
			const struct vertex *a = &p[i], *b = &p[(i + 1) % count]; float da = SIDE(*a), db = SIDE(*b);
			if (da >= 0) n[m++] = *a;
			if ((da >= 0) != (db >= 0)) { float s = da / (da - db); F(k, u->outputs) F(j, 4) n[m].v[k].x[j] = a->v[k].x[j] + s * (b->v[k].x[j] - a->v[k].x[j]); m++; }
		}
		memcpy(p, n, sizeof p); count = m; if (count < 3) return;
	}
	for (int i = 2; i < count; i++) triangle(c, u, &p[0], &p[i - 1], &p[i]);
}

/* --- A draw --- */

static float number(const uint8_t *p, uint32_t type, int k)
{
	int16_t s; float f;
	switch (type) {
	case 0: return (int8_t)p[k]; case 8: return fmaxf(-1, (int8_t)p[k] / 127.f);
	case 1: return p[k]; case 9: return p[k] / 255.f;
	case 2: memcpy(&s, p + 2 * k, 2); return s; case 10: memcpy(&s, p + 2 * k, 2); return fmaxf(-1, s / 32767.f);
	case 7: memcpy(&s, p + 2 * k, 2); return (uint16_t)s; case 11: memcpy(&s, p + 2 * k, 2); return (uint16_t)s / 65535.f;
	default: memcpy(&f, p + 4 * k, 4); return f;
	}
}

#define WANT(register, value) do { if (c->reg[register] != (uint32_t)(value)) bad(c, "register %03x is %08x, not %08x", register, c->reg[register], (uint32_t)(value)); } while (0)

static void draw(struct chip *c)
{
	const uint32_t *r = c->reg; uint32_t count = r[0x202] & 0xfffffff, wide = r[0x202] >> 28 & 1, numbered = r[0x202] >> 31, streams = BITS(r[0x20d], 0, 3) + 1, inputs = BITS(r[0x405], 0, 3) + 1, outputs = BITS(r[0x405], 4, 7) + 1, vkept = BITS(r[0x406], 0, 7) + 1, kept = (r[0x406] >> 24) + 1, groups, elements = 0; const uint8_t *index = NULL; struct vertex *v; struct setup u = { 0 };
	static const uint16_t needed[] = { 0x41, 0x42, 0x43, 0x47, 0x48, 0x49, 0x4a, 0x100, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107, 0x10a, 0x10b, 0x10c, 0x10d, 0x10e, 0x10f, 0x110, 0x111, 0x112, 0x113, 0x115, 0x203, 0x204, 0x205, 0x206, 0x207, 0x208, 0x209, 0x20a, 0x20b, 0x20c, 0x20d, 0x20e, 0x20f, 0x210, 0x211, 0x212, 0x213, 0x214, 0x215, 0x400, 0x401, 0x402, 0x403, 0x404, 0x405, 0x406, 0x407, 0x408, 0x409, 0x40a, 0x40b, 0x40c, 0x40d, 0x40e, 0x40f, 0x410, 0x440, 0x441, 0x442, 0x443, 0x470, 0x471, 0x472, 0x473, 0x580 };
	F(i, sizeof needed / sizeof *needed) if (!c->written[needed[i]]) bad(c, "register %03x was never set", needed[i]);
	WANT(0x4a, 0); WANT(0x10a, 0xb); WANT(0x10f, 3); if (r[0x110] != 0x40000) { WANT(0x110, 0x50000); WANT(0x115, 1); } WANT(0x400, 0x1000000); WANT(0x401, r[0x404] == 0x20 ? 0x3020 : 0x20); WANT(0x402, 0); WANT(0x403, 0xa0304); WANT(0x407, 0); WANT(0x440, 0xf0004); WANT(0x441, 0);
	WANT(0x405, 0x10000 | (outputs - 1) << 4 | (inputs - 1)); WANT(0x406, (kept - 1) << 24 | (vkept - 1)); F(i, 4) WANT(0x470 + i, 0);
	groups = 256 / (inputs + outputs + vkept + 4 * kept);
	WANT(0x408, groups << 16); WANT(0x409, groups << 16 | groups * inputs); WANT(0x40a, 0); WANT(0x40b, 0); WANT(0x40c, 0); WANT(0x40d, groups << 16 | groups * (inputs + outputs)); WANT(0x40e, 0); WANT(0x40f, 0); WANT(0x410, groups * 4 << 16 | groups * (inputs + outputs + vkept));
	if (kept > 16 || kept < 2) bad(c, "%u kept registers", kept);
	if (r[0x404] < 0x20 || r[0x404] > 0x22) bad(c, "register 404 is %08x", r[0x404]);
	if (r[0x202] & 0x60000000 || (numbered ? !r[0x203] : !wide)) bad(c, "register 202 is %08x", r[0x202]);
	if (r[0x580] > 1 || (r[0x580] && (r[0x583] & 0xffff) != r[0x583] >> 16)) bad(c, "registers 580 and 583 are %x and %08x", r[0x580], r[0x583]);
	if (c->errors) return;
	c->width = r[0x113] & 0xffff; c->height = r[0x113] >> 16;
	if (c->width % 8 || c->height % 8 || !c->width || !c->height) { bad(c, "buffers of %dx%d", c->width, c->height); return; }
	if (!(c->colour = memory(c, r[0x112] << 4, (r[0x110] == 0x40000 ? 2 : 4) * c->width * c->height, "the colours"))) return;
	if ((r[0x10d] | r[0x10e]) && !(c->depth = memory(c, r[0x111] << 4, 4 * c->width * c->height, "the depth"))) return;
	{	/* the drawn part, from half points around the middle of the view */
		int mx = r[0x49] & 0xffff, my = r[0x49] >> 16;
		u.x0 = (mx + (int16_t)r[0x47]) >> 1; u.y0 = (my + (int16_t)(r[0x47] >> 16)) >> 1; u.x1 = (mx + (int16_t)r[0x48]) >> 1; u.y1 = (my + (int16_t)(r[0x48] >> 16)) >> 1;
		if (u.x0 < 0 || u.y0 < 0 || u.x1 > c->width || u.y1 > c->height) { bad(c, "drawn part %d,%d to %d,%d of %dx%d", u.x0, u.y0, u.x1, u.y1, c->width, c->height); return; }
	}
	u.outputs = outputs; u.kept = kept;
	if (numbered && !(index = memory(c, r[0x203], count << wide, "vertex numbers"))) return;
	F(s, streams) elements += BITS(r[0x20e + s / 8], s % 8 * 4, s % 8 * 4 + 3) + 1;
	if (elements != inputs) bad(c, "%u elements for %u inputs", elements, inputs);
	v = calloc(count + 1, sizeof *v);
	F(i, count) {
		uint32_t n = index ? wide ? ((const uint16_t *)index)[i] : index[i] : (uint32_t)i; struct run q; memset(&q, 0, sizeof q); q.c = c; q.kept = vkept; q.inputs = inputs;
		F(k, TEMPS) F(j, 4) q.r[k].x[j] = NAN;
		F(k, 2) F(j, 4) q.a[k].x[j] = NAN;
		F(k, 16) F(j, 4) q.v[k].x[j] = q.in[k].x[j] = q.out[k].x[j] = NAN;
		q.v[0].x[0] = OUT; q.v[0].x[1] = IN;
		F(s, streams) {
			uint32_t first = BITS(r[0x210 + s / 8], s % 8 * 4, s % 8 * 4 + 3), many = BITS(r[0x20e + s / 8], s % 8 * 4, s % 8 * 4 + 3) + 1, stride = BITS(r[0x212 + s / 4], s % 4 * 8, s % 4 * 8 + 7) + 1; bool same = r[0x20d] >> 16 && s == (int)streams - 1;
			if (r[0x20d] >> 16 && r[0x20d] >> 16 != 1u << (streams - 1)) bad(c, "register 20d is %08x", r[0x20d]);
			F(e, many) {
				uint32_t k = first + e, to = BITS(r[0x204 + k / 8], k % 8 * 4, k % 8 * 4 + 3), type = BITS(r[0x206 + k / 8], k % 8 * 4, k % 8 * 4 + 3), comps = BITS(r[0x208], 2 * k, 2 * k + 1) + 1, offset = BITS(r[0x209 + k / 4], k % 4 * 8, k % 4 * 8 + 7), size = (type == 3 ? 4 : type == 2 || type == 7 || type >= 10 ? 2 : 1) * comps; const uint8_t *p;
				if (type > 3 && type != 7 && (type < 8 || type > 11)) bad(c, "vertex type %u", type);
				if (offset + size > stride) bad(c, "element %u at %u, %u bytes, in %u", k, offset, size, stride);
				if (!(p = memory(c, r[0x216 + s] + (same ? 0 : n) * stride + offset, size, "a vertex"))) { free(v); return; }
				F(j, 4) q.in[to].x[j] = j < (int)comps ? number(p, type, j) : j == 3;
			}
		}
		go(&q, 1, r[0x442]); F(k, 16) v[i].v[k] = q.out[k];
		F(j, 4) if (!isfinite(q.out[0].x[j])) { bad(c, "vertex %d is no place", i); free(v); return; }
		if (c->errors) { free(v); return; }
	}
	for (uint32_t i = 2; i < count && !c->errors; i += r[0x404] == 0x20 ? 3 : 1) {
		const struct vertex *t[3] = { &v[i - 2], &v[i - 1], &v[i] };
		if (r[0x404] == 0x21 && i % 2) { t[0] = &v[i - 1]; t[1] = &v[i - 2]; }
		if (r[0x404] == 0x22) { t[0] = &v[0]; t[1] = &v[i - 1]; }
		clip(c, &u, t);
	}
	free(v);
}

static void write_register(struct chip *c, uint32_t n, uint32_t v)
{
	if (n >= REGS) { bad(c, "register %03x", n); return; }
	c->reg[n] = v; c->written[n] = true;
	switch (n) {
	case 0x202: draw(c); break;
	case 0x450: c->const_at = v; if (v > 255) bad(c, "constant %u", v); break;
	case 0x451 ... 0x454: if (c->const_at > 255) break; c->constant[c->const_at].x[n - 0x451] = float_of(v); if (n == 0x454) c->const_written[c->const_at++] = true; break;
	case 0x458: c->code_at = v; c->half = false; if (v >= CODE) bad(c, "instruction %x", v); break;
	case 0x459: if (c->code_at >= CODE) break; c->code[c->code_at][c->half] = v; if (c->half) c->code_written[c->code_at++] = true; c->half = !c->half; break;
	case 0x460: c->table_at = v; if (v > 127) bad(c, "operand entry %u", v); break;
	case 0x461: if (c->table_at > 127) { bad(c, "operand entry %u", c->table_at); break; } c->table[c->table_at] = v; c->table_written[c->table_at++] = true; break;
	}
}

static void list(struct chip *c, uint32_t address, uint32_t entries, int depth)
{
	const uint32_t *w = memory(c, address, 8 * entries, "a list"); uint32_t i = 0;
	if (!w || address % 16 || depth > 2) { if (w) bad(c, "list at %08x, depth %d", address, depth); return; }
	while (i + 1 < 2 * entries && c->errors < 20) {
		uint32_t head = w[i], kind = head & 7, reg = head >> 16, n = 1 + 2 * BITS(head, 4, 11);
		if (kind == 1) { list(c, w[i + 1], head >> 3, depth + 1); i += 2; continue; }
		if (kind != 0 && kind != 6 && kind != 7) { bad(c, "entry %08x at %08x", head, address + 4 * i); return; }
		if (BITS(head, 12, 15) != 15 && reg != 0x10 && reg != 0x44) bad(c, "register %03x with bytes %x", reg, BITS(head, 12, 15));
		if (i + 1 + n > 2 * entries) { bad(c, "the list at %08x ends inside an entry", address); return; }
		if (!kind && n > 1) bad(c, "entry %08x", head);
		F(k, n) write_register(c, kind == 6 ? reg + k : kind == 7 && k ? reg + 1 : reg, w[i + 1 + k]);
		i += 1 + n;
	}
}

int chip_draw(struct chip *c, uint32_t address, uint32_t entries)
{
	c->errors = 0; memset(c->written, 0, sizeof c->written);
	list(c, address, entries, 0);
	if (c->reg[0x10] != 0x12345678 || !c->written[0x10] || !c->written[0x116] || !c->written[0x117] || !c->written[0x44]) bad(c, "the list has no end");
	return c->errors;
}

uint32_t chip_register(const struct chip *c, unsigned number) { return number < REGS ? c->reg[number] : 0; }
