/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NEON functions that the kernel knows by their code, and does in one go with the processor's ordinary instructions: BoringSSL's ChaCha20 and Poly1305, with which Google's apps and everything else
 * that has BoringSSL inside encrypt their connections, and its SHA-1, by which Google Photos knows a photo. One trap for each instruction makes them 100 times slower. Included by neon_emulate.c.
 *
 * It begins with a function's first NEON instruction. All of the function's code is compared (known_code.h), before anything else is read. Then the work is done in pieces, with the program's memory, as that code
 * would do it, and the program goes on behind it, where the function puts back what it has saved. Memory and registers are then what its own code leaves, but for registers that a function may
 * change. If memory is missing or a signal arrives, the program goes on in the middle of the function with what is left, from a state that the code itself has at that place. Without any progress the answer is false, and
 * neon_emulate() does the instruction, and the next ones, and meets the same fault where the real function does.
 */
#include <crypto/chacha.h>
#include <crypto/sha1.h>
#include <linux/sched/signal.h>
#include "known_code.h"

static bool neon_known_on = true;
module_param_named(known, neon_known_on, bool, 0644);	/* neon.known=0: to compare */

/* What the functions keep in between: keys and text. Nothing of it stays on the kernel's stack. */
struct poly1305_two { u32 part[5][2], unused[2]; };
struct poly1305_factor { u32 x[9]; };
struct known_work {
	u32 piece[128];
	union {
		struct chacha_state chacha;
		struct { struct poly1305_two h, powers[2]; struct poly1305_factor square[2], fourth[2]; } blocks;
		struct { struct poly1305_two r, x, y, c; struct poly1305_factor factor; } multiply;
		struct sha1_ctx sha1;
	};
};

struct known {
	const u32 *code;
	u16 words, at, done;	/* done: where the program goes on */
	u16 address;		/* this instruction makes an address out of its own. It has run already, and its distance differs from library to library */
	bool thumb;
	u32 insn;		/* the one at `at` */
	bool (*run)(struct pt_regs *regs, const struct known *k, unsigned long begin, struct known_work *w);
};

static bool known_same(const struct known *k, unsigned long begin)
{
	const u32 *code = k->code, *end = code + k->words;
	unsigned int flags;
	int bad = 0;
	u32 other = 0;

	if (begin & 3 || !access_ok((void __user *)begin, k->words * 4)) return false;
	flags = uaccess_save_and_enable();
	for (; code < end && !other && !bad; code++, begin += 4) {
		u32 word = 0;

		__get_user_asm_word(word, begin, bad, TUSER());
		if (code - k->code != k->address) other = word ^ *code;
	}
	uaccess_restore(flags);
	return !other && !bad;
}

static bool known_read(void *to, unsigned long from, size_t size) { return !copy_from_user(to, (void __user *)from, size); }
/* All of it or nothing, for up to a page: where a program encrypts in place, what was written would be encrypted twice otherwise. */
static bool known_write(unsigned long to, const void *from, size_t size)
{
	unsigned long second = (to + size - 1) & PAGE_MASK;
	u8 b;

	if (second > to && (get_user(b, (u8 __user *)second) || put_user(b, (u8 __user *)second))) return false;
	return !copy_to_user((void __user *)to, from, size);
}
static void known_flags(struct pt_regs *regs, u32 flags) { regs->ARM_cpsr = (regs->ARM_cpsr & ~(PSR_N_BIT | PSR_Z_BIT | PSR_C_BIT | PSR_V_BIT)) | flags; }

/*
 * ChaCha20_ctr32_neon(out, in, length, key, counter). Its loop does 256 bytes and begins at CHACHA_ARM_OUTER with r11: length, r12: in, r14: out, q0 to q3: the state, q12: 1, and on the stack the state,
 * 1, 2 and 4 to count with, and two words of the key once more. `again` is the first NEON instruction there.
 */
#define CHACHA_FRAME 128
static bool known_chacha(struct pt_regs *regs, const struct known *k, unsigned long begin, struct known_work *w)
{
	static const u32 constants[8] = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574, 1 };
	struct vfp_hard_struct *v = &current_thread_info()->vfpstate.hard;
	bool again = k->at != CHACHA_ARM_FIRST, some = false;
	unsigned long frame, out, in, left;
	u32 *state = w->chacha.x, *piece = w->piece;

	if (again) {
		frame = regs->ARM_sp; out = regs->ARM_lr; in = regs->ARM_ip; left = regs->uregs[11];
		if (!known_read(state, frame, 64)) return false;
	} else {
		frame = regs->ARM_sp - CHACHA_FRAME; out = regs->ARM_r0; in = regs->ARM_r1; left = regs->ARM_r2;
		if (!known_read(piece, regs->ARM_lr, 32) || memcmp(piece, constants, 32)) return false;
		memcpy(state, constants, 16);
		if (!known_read(&state[4], regs->ARM_r3, 32) || !known_read(&state[12], regs->ARM_ip, 16)) return false;
	}
	while (left && !(some && signal_pending(current))) {
		unsigned long size = min(left, sizeof(w->piece));

		if (!known_read(piece, in, size)) break;
		chacha20_crypt(&w->chacha, (u8 *)piece, (u8 *)piece, size);
		if (!known_write(out, piece, size)) { state[12] -= DIV_ROUND_UP(size, 64); break; }
		out += size; in += size; left -= size; some = true;
		cond_resched();
	}
	if (!some) return false;
	regs->ARM_sp = frame;
	if (!left) {
		known_flags(regs, PSR_Z_BIT | PSR_C_BIT);
		regs->ARM_pc = begin + k->done;
		return true;
	}
	memcpy(piece, state, 64);
	memset(piece + 16, 0, 64);
	piece[16] = 1; piece[18] = 2; piece[20] = 4; piece[26] = state[10]; piece[27] = state[11];
	if (copy_to_user((void __user *)frame, piece, CHACHA_FRAME)) {
		arm_notify_die("NEON emulation", regs, SIGSEGV, SEGV_MAPERR, (void __user *)frame, 0, 0);
		return true;
	}
	vfp_sync_hwstate(current_thread_info());
	vfp_flush_hwstate(current_thread_info());
	neon_upper_load(v);
	memcpy(&v->fpregs[0], state, 64);
	v->fpregs[24] = 1; v->fpregs[25] = 0;
	neon_upper_store(v);
	regs->uregs[11] = left; regs->ARM_ip = in; regs->ARM_lr = out;
	regs->ARM_pc = begin + CHACHA_ARM_OUTER;
	return true;
}

/* Poly1305's numbers have five parts of 26 bits, and two such numbers are worked on side by side. The parts are carried where the NEON code does it, so that they come out the same and not only mean the same. */
static void poly1305_factor(struct poly1305_factor *f, const struct poly1305_two *a, int side)	/* 5 times the parts 1 to 4, then the parts 0 to 4 */
{
	for (int k = 0; k < 5; k++) f->x[k + 4] = a->part[k][side];
	for (int k = 0; k < 4; k++) f->x[k] = f->x[k + 5] * 5;
}
static __always_inline void poly1305_add(u64 sum[5], u32 a0, u32 a1, u32 a2, u32 a3, u32 a4, const struct poly1305_factor *f)
{
	for (int k = 0; k < 5; k++) {
		const u32 *x = &f->x[k];

		sum[k] += (u64)a0 * x[4] + (u64)a1 * x[3] + (u64)a2 * x[2] + (u64)a3 * x[1] + (u64)a4 * x[0];
	}
}
static __always_inline void poly1305_carry(struct poly1305_two *h, int side, u64 sum[5])
{
	const u32 mask = 0x3ffffff;
	u64 a = sum[0], b = sum[1], c = sum[2], d = sum[3], e = sum[4], more;

	b += a >> 26; a &= mask; e += d >> 26; d &= mask;
	c += b >> 26; b &= mask; more = e >> 26; e &= mask;
	a += more; a += more << 2; d += c >> 26; c &= mask;
	b += a >> 26; a &= mask; e += d >> 26; d &= mask;
	h->part[0][side] = a; h->part[1][side] = b; h->part[2][side] = c; h->part[3][side] = d; h->part[4][side] = e;
}
#define POLY1305_ABOVE (1 << 24)	/* the bit above each 16 bytes of text */

/* Two times 16 bytes: h = h * square + text. Of 64 bytes, h = h * fourth power + first half * square + second half. */
static __always_inline void poly1305_step(struct poly1305_two *h, int side, const u32 *first, const u32 *text, const struct poly1305_factor *power, const struct poly1305_factor *square)
{
	u64 sum[5] = { text[0], (u64)text[1] << 6, (u64)text[2] << 12, (u64)text[3] << 18, POLY1305_ABOVE };

	poly1305_add(sum, h->part[0][side], h->part[1][side], h->part[2][side], h->part[3][side], h->part[4][side], power);
	if (first) {
		u32 w0 = first[0], w1 = first[1], w2 = first[2], w3 = first[3], mask = 0x3ffffff;

		poly1305_add(sum, w0 & mask, (w0 >> 26 | w1 << 6) & mask, (w1 >> 20 | w2 << 12) & mask, (w2 >> 14 | w3 << 18) & mask, w3 >> 8 | POLY1305_ABOVE, square);
	}
	poly1305_carry(h, side, sum);
}

/* openssl_poly1305_neon2_blocks(h, powers, in, length) works off 32 bytes at a time while more than that are left, and returns what is left. */
static bool known_poly1305_blocks(struct pt_regs *regs, const struct known *k, unsigned long begin, struct known_work *w)
{
	struct poly1305_two *h = &w->blocks.h, *powers = w->blocks.powers;
	struct poly1305_factor *square = w->blocks.square, *fourth = w->blocks.fourth;
	unsigned long in = regs->ARM_r2, left = regs->ARM_r3;
	u32 *piece = w->piece;

	if (!known_read(h, regs->ARM_r0, sizeof(h->part)) || !known_read(powers, regs->ARM_r1, sizeof(w->blocks.powers) - sizeof(h->unused))) return false;
	for (int side = 0; side < 2; side++) {
		poly1305_factor(&square[side], &powers[0], side);
		poly1305_factor(&fourth[side], &powers[1], side);
	}
	while (left > 32 && !(in != regs->ARM_r2 && signal_pending(current))) {
		unsigned long size = left > 64 ? min((left - 1) & ~63ul, sizeof(w->piece)) : 32;

		if (!known_read(piece, in, size)) break;
		if (size == 32)
			for (int side = 0; side < 2; side++) poly1305_step(h, side, NULL, &piece[4 * side], &square[side], NULL);
		else
			for (const u32 *p = piece; p < piece + size / 4; p += 16)
				for (int side = 0; side < 2; side++) poly1305_step(h, side, &p[4 * side], &p[8 + 4 * side], &fourth[side], &square[side]);
		in += size; left -= size;
		cond_resched();
	}
	if ((left > 32 && in == regs->ARM_r2) || !known_write(regs->ARM_r0, h, sizeof(h->part))) return false;
	regs->ARM_r2 = in; regs->ARM_r3 = left;	/* with h in its place, this is how the function begins for what is left */
	if (left > 32) return true;
	known_flags(regs, left == 32 ? PSR_Z_BIT | PSR_C_BIT : PSR_N_BIT);
	regs->ARM_pc = begin + k->done;
	return true;
}

/* openssl_poly1305_neon2_addmulmod(r, x, y, c): r = (x + c) * y */
static bool known_poly1305_multiply(struct pt_regs *regs, const struct known *k, unsigned long begin, struct known_work *w)
{
	struct poly1305_two *r = &w->multiply.r, *x = &w->multiply.x, *y = &w->multiply.y, *c = &w->multiply.c;

	if (!known_read(x, regs->ARM_r1, sizeof(x->part)) || !known_read(y, regs->ARM_r2, sizeof(y->part)) || !known_read(c, regs->ARM_r3, sizeof(c->part))) return false;
	for (int side = 0; side < 2; side++) {
		struct poly1305_factor *f = &w->multiply.factor;
		u64 sum[5] = {};

		poly1305_factor(f, y, side);
		poly1305_add(sum, x->part[0][side] + c->part[0][side], x->part[1][side] + c->part[1][side], x->part[2][side] + c->part[2][side], x->part[3][side] + c->part[3][side], x->part[4][side] + c->part[4][side], f);
		poly1305_carry(r, side, sum);
	}
	if (!known_write(regs->ARM_r0, r, sizeof(r->part))) return false;
	regs->ARM_pc = begin + k->done;
	return true;
}

/* sha1_block_data_order_neon(h, in, blocks). At its first NEON instruction r2 is the end of the text, r3 to r7 are h, r8 is where the constants are, and lr keeps sp. */
static bool known_sha1(struct pt_regs *regs, const struct known *k, unsigned long begin, struct known_work *w)
{
	static const u32 constants[4] = { 0x5a827999, 0x6ed9eba1, 0x8f1bbcdc, 0xca62c1d6 };
	unsigned long in = regs->ARM_r1, left = regs->ARM_r2 - in;
	u32 *h = w->sha1.state.h;

	if (!left || left % SHA1_BLOCK_SIZE || !known_read(w->piece, regs->ARM_r8, sizeof(constants)) || memcmp(w->piece, constants, sizeof(constants)) || !known_read(h, regs->ARM_r0, SHA1_DIGEST_SIZE)) return false;
	w->sha1.bytecount = 0;
	do {
		unsigned long size = min(left, sizeof(w->piece));

		if (!known_read(w->piece, in, size)) break;
		sha1_update(&w->sha1, (u8 *)w->piece, size);
		in += size; left -= size;
		cond_resched();
	} while (left && !signal_pending(current));
	if (in == regs->ARM_r1 || !known_write(regs->ARM_r0, h, SHA1_DIGEST_SIZE)) return false;
	regs->ARM_r1 = in;
	memcpy(&regs->uregs[3], h, SHA1_DIGEST_SIZE);	/* this is how the function begins for what is left */
	if (left) return true;
	known_flags(regs, PSR_Z_BIT | (regs->ARM_cpsr & (PSR_C_BIT | PSR_V_BIT)));
	regs->ARM_sp = regs->ARM_lr;
	regs->ARM_pc = begin + k->done;
	return true;
}

static_assert((int)CHACHA_ARM_FIRST == (int)CHACHA_THUMB_FIRST && (int)CHACHA_ARM_OUTER == (int)CHACHA_THUMB_OUTER);
static const struct known known[] = {
	{ chacha_arm, ARRAY_SIZE(chacha_arm), CHACHA_ARM_FIRST, CHACHA_ARM_DONE, CHACHA_ARM_CONSTANTS / 4, false, 0xf423228f, known_chacha },	/* vld1.32 {q1, q2}, [r3] */
	{ chacha_arm, ARRAY_SIZE(chacha_arm), CHACHA_ARM_AGAIN, CHACHA_ARM_DONE, CHACHA_ARM_CONSTANTS / 4, false, 0xf2208150, known_chacha },	/* vmov q4, q0 */
	{ chacha_thumb, ARRAY_SIZE(chacha_thumb), CHACHA_THUMB_FIRST, CHACHA_THUMB_DONE, CHACHA_THUMB_CONSTANTS / 4, true, 0xf923228f, known_chacha },
	{ chacha_thumb, ARRAY_SIZE(chacha_thumb), CHACHA_THUMB_AGAIN, CHACHA_THUMB_DONE, CHACHA_THUMB_CONSTANTS / 4, true, 0xef208150, known_chacha },
	{ poly1305_blocks, ARRAY_SIZE(poly1305_blocks), POLY1305_BLOCKS_FIRST, POLY1305_BLOCKS_DONE, U16_MAX, false, 0xf421070d, known_poly1305_blocks },	/* vld1.8 {d0}, [r1]! */
	{ poly1305_multiply, ARRAY_SIZE(poly1305_multiply), POLY1305_MULTIPLY_FIRST, POLY1305_MULTIPLY_DONE, U16_MAX, false, 0xf2800e7f, known_poly1305_multiply },	/* vmov.i64 q0, #0xffffffff */
	{ sha1_arm, ARRAY_SIZE(sha1_arm), SHA1_ARM_FIRST, SHA1_ARM_DONE, SHA1_ARM_CONSTANTS / 4, false, 0xf421020d, known_sha1 },	/* vld1.8 {q0, q1}, [r1]! */
	{ sha1_thumb, ARRAY_SIZE(sha1_thumb), SHA1_THUMB_FIRST, SHA1_THUMB_DONE, SHA1_THUMB_CONSTANTS / 4, true, 0xf921020d, known_sha1 },
};

static noinline bool known_do(struct pt_regs *regs, const struct known *k)
{
	unsigned long pc = regs->ARM_pc, begin = pc - k->at;
	struct known_work w;
	bool did;

	recorder_trap(pc);
	did = k->run(regs, k, begin, &w);
	recorder_trap(0);
	memzero_explicit(&w, sizeof(w));
	if (did) this_cpu_inc(neon_counts.known);
	return did;
}

static bool neon_known(struct pt_regs *regs, u32 insn)
{
	bool thumb = thumb_mode(regs);

	if (!neon_known_on || neon_profile || (thumb && regs->ARM_cpsr & PSR_IT_MASK)) return false;
	for (const struct known *k = known; k < known + ARRAY_SIZE(known); k++)
		if (insn == k->insn && thumb == k->thumb) return known_same(k, regs->ARM_pc - k->at) && known_do(regs, k);
	return false;
}
