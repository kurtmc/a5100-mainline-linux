// SPDX-License-Identifier: GPL-2.0
/*
 * Checks the functions that the kernel knows (known.h). tools/neon_known_test.py builds and runs it: test_known VECTORS SEED COUNT THREADS PESTER, and compares what it prints for a processor with NEON, for the kernel with neon.known=0 and with 1.
 * BoringSSL's own code is called with random registers, lengths and places, in place or not, over the ends of pages, and with a page missing that a signal handler then gives back. Results are compared with plain C here. Everything
 * that a function leaves (memory, r0 where it is a result, r4 to r11, sp, d8 to d15, flags) goes into a sum for each thread. With PESTER signals arrive all the time, whose handler encrypts, too (1: as fast as it goes, 200: so that neon.known=0 gets on as well), and the threads are sent from processor to processor.
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64;

/* BoringSSL's. Of the Thumb one each name begins with t_. */
extern char ChaCha20_ctr32_neon[], t_ChaCha20_ctr32_neon[], sha1_block_data_order_neon[], t_sha1_block_data_order_neon[], openssl_poly1305_neon2_blocks[], openssl_poly1305_neon2_addmulmod[];
enum { CHACHA_SIZE = 2204, CHACHA_BEFORE = 1024, CHACHA_THUMB_BEFORE = 928, PAGE = 4096, AREA = 300 * PAGE };	/* BEFORE: what stands in front of the function in its object, with the constants at the beginning */

struct call { u32 r[12], code, fifth, flags, sp; u64 d[8]; u32 after[12], flags_after, sp_after; u64 d_after[8]; };
void call_known(struct call *);
__asm__(".syntax unified\n.arm\n.fpu vfpv3-d16\n.global call_known\n.type call_known, %function\ncall_known:\n"
	"push {r4-r11, lr}\nvpush {d8-d15}\nsub sp, sp, #4\npush {r0, r1}\nldr r1, [r0, #52]\npush {r1, r2}\nstr sp, [r0, #60]\nadd r1, r0, #64\nvldmia r1, {d8-d15}\nldr lr, [r0, #56]\nmsr apsr_nzcvq, lr\nldm r0, {r0-r12}\nblx r12\n"
	"ldr r12, [sp, #8]\nadd r12, r12, #128\nstmia r12!, {r0-r11}\nmrs r1, apsr\nstr r1, [r12], #4\nstr sp, [r12], #4\nvstmia r12, {d8-d15}\nadd sp, sp, #16\nadd sp, sp, #4\nvpop {d8-d15}\npop {r4-r11, pc}\n");

static __thread struct me { u64 seed, sum; int tid, faults; u8 *missing; u8 *area; } me;
static volatile int bad, stop; static long signals, inside, runs, lent;
#define BAD(...) do { if (__sync_fetch_and_add(&bad, 1) < 20) { printf("BAD " __VA_ARGS__); printf("\n"); fflush(stdout); } } while (0)
static u32 rnd(void) { me.seed ^= me.seed << 13; me.seed ^= me.seed >> 7; me.seed ^= me.seed << 17; return me.seed >> 16; }
static void sum(const void *p, size_t n) { const u8 *b = p; for (size_t k = 0; k < n; k++) me.sum = (me.sum ^ b[k]) * 1099511628211ull; }

/* ---- plain C ---- */
static inline u32 rol(u32 a, int n) { return a << n | a >> (32 - n); }
static void chacha(u8 *out, const u8 *in, size_t n, const u32 key[8], const u32 counter[4], const u32 constants[4], int rounds)
{
	u32 s[16], x[16];

	memcpy(s, constants, 16); memcpy(s + 4, key, 32); memcpy(s + 12, counter, 16);
	for (size_t at = 0; at < n; at += 64, s[12]++) {
		memcpy(x, s, 64);
		for (int r = 0; r < rounds; r++)
			for (int k = 0; k < 4; k++) {
				int a = k, b = 4 + ((k + (r & 1)) & 3), c = 8 + ((k + 2 * (r & 1)) & 3), d = 12 + ((k + 3 * (r & 1)) & 3);

				x[a] += x[b]; x[d] = rol(x[d] ^ x[a], 16); x[c] += x[d]; x[b] = rol(x[b] ^ x[c], 12); x[a] += x[b]; x[d] = rol(x[d] ^ x[a], 8); x[c] += x[d]; x[b] = rol(x[b] ^ x[c], 7);
			}
		for (int k = 0; k < 16; k++) x[k] += s[k];
		for (size_t k = 0; k < 64 && at + k < n; k++) out[at + k] = in[at + k] ^ ((u8 *)x)[k];
	}
}
/* Byte by byte, as in D. J. Bernstein's first description */
static void poly1305(u8 mac[16], const u8 *in, size_t n, const u8 key[32])
{
	u32 h[17] = { 0 }, r[17] = { 0 }, c[17], t, minus[17] = { 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 252 }, g[17];

	for (int k = 0; k < 16; k++) r[k] = key[k] & (k % 4 == 3 ? 15 : k % 4 == 0 && k ? 252 : 255);
	while (n) {
		size_t m = n < 16 ? n : 16;

		memset(c, 0, sizeof c); for (size_t k = 0; k < m; k++) c[k] = in[k];
		c[m] = 1; in += m; n -= m;
		t = 0; for (int k = 0; k < 17; k++) { t += h[k] + c[k]; h[k] = t & 255; t >>= 8; }
		for (int k = 0; k < 17; k++) { c[k] = 0; for (int j = 0; j < 17; j++) c[k] += h[j] * (j <= k ? r[k - j] : 320 * r[k + 17 - j]); }
		t = 0; for (int k = 0; k < 16; k++) { t += c[k]; h[k] = t & 255; t >>= 8; }
		t += c[16]; h[16] = t & 3; t = 5 * (t >> 2);
		for (int k = 0; k < 16; k++) { t += h[k]; h[k] = t & 255; t >>= 8; }
		h[16] += t;
	}
	memcpy(g, h, sizeof g); t = 0; for (int k = 0; k < 17; k++) { t += h[k] + minus[k]; h[k] = t & 255; t >>= 8; }
	if (h[16] & 128) memcpy(h, g, sizeof h);
	t = 0; for (int k = 0; k < 16; k++) { t += h[k] + key[16 + k]; mac[k] = t & 255; t >>= 8; }
}

static void sha1(u32 h[5], const u8 *in, size_t blocks)
{
	for (; blocks--; in += 64) {
		u32 w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];

		for (int k = 0; k < 80; k++) {
			u32 f = k < 20 ? (b & c | ~b & d) + 0x5a827999 : k < 40 ? (b ^ c ^ d) + 0x6ed9eba1 : k < 60 ? (b & c | b & d | c & d) + 0x8f1bbcdc : (b ^ c ^ d) + 0xca62c1d6, t;

			w[k] = k < 16 ? (u32)in[4 * k] << 24 | in[4 * k + 1] << 16 | in[4 * k + 2] << 8 | in[4 * k + 3] : rol(w[k - 3] ^ w[k - 8] ^ w[k - 14] ^ w[k - 16], 1);
			t = rol(a, 5) + f + e + w[k]; e = d; d = c; c = rol(b, 30); b = a; a = t;
		}
		h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
	}
}

/* ---- one call, with everything around it checked ---- */
static struct call one(void *code, u32 a, u32 b, u32 c, u32 d, u32 fifth)
{
	struct call x = { .r = { a, b, c, d }, .code = (u32)(uintptr_t)code, .fifth = fifth, .flags = rnd() & 0xf0000000 };

	for (int k = 4; k < 12; k++) x.r[k] = rnd();
	for (int k = 0; k < 8; k++) x.d[k] = (u64)rnd() << 32 | rnd();
	call_known(&x);
	__sync_fetch_and_add(&runs, 1);
	if (memcmp(&x.r[4], &x.after[4], 32)) BAD("r4 to r11 changed");
	if (memcmp(x.d, x.d_after, 64)) BAD("d8 to d15 changed");
	if (x.sp != x.sp_after) BAD("sp changed");
	sum(&x.after[4], 32); sum(x.d_after, 64);
	x.flags_after &= 0xf0000000; sum(&x.flags_after, 4);
	return x;
}

/* BoringSSL's own C code around the two functions: crypto/poly1305/poly1305_arm.cc */
typedef u8 mac_state[512] __attribute__((aligned(64)));
typedef struct { u32 v[12]; } two;	/* two numbers of five parts */
void CRYPTO_poly1305_init_neon(void *, const u8 key[32]); void CRYPTO_poly1305_update_neon(void *, const u8 *, size_t); void CRYPTO_poly1305_finish_neon(void *, u8 mac[16]);

/* ---- what happens in between ---- */
static __thread u8 *code_begin; static __thread size_t code_size;
static void on_fault(int sig, siginfo_t *info, void *c)
{
	uintptr_t at = (uintptr_t)info->si_addr, pc = ((ucontext_t *)c)->uc_mcontext.arm_pc;

	/* For an instruction that reaches into the page from before it, neon_emulate() names where the instruction begins. */
	if (!me.missing || at + 31 < (uintptr_t)me.missing || at >= (uintptr_t)me.missing + PAGE || pc < (uintptr_t)code_begin || pc >= (uintptr_t)code_begin + code_size) { printf("BAD signal %d at %08lx for %08lx\n", sig, (long)pc, (long)at); fflush(stdout); _exit(3); }
	mprotect(me.missing, PAGE, PROT_READ | PROT_WRITE); me.faults++;
}
static u32 said[80], said_key[8] = { 9, 8, 7, 6, 5, 4, 3, 2 }, said_counter[4] = { 1, 2, 3, 4 };	/* what the signal handler encrypts, and what has to come out */
static const u32 usual[4] = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574 };
static void on_pester(int sig, siginfo_t *info, void *c)
{
	uintptr_t pc = ((ucontext_t *)c)->uc_mcontext.arm_pc; u32 out[80] = { 0 };

	__sync_fetch_and_add(&signals, 1);
	if (code_begin && pc >= (uintptr_t)code_begin && pc < (uintptr_t)code_begin + code_size) __sync_fetch_and_add(&inside, 1);
	((void (*)(void *, void *, size_t, void *, void *))(signals & 1 ? ChaCha20_ctr32_neon : t_ChaCha20_ctr32_neon))(out, out, sizeof out, said_key, said_counter);
	if (memcmp(out, said, sizeof out)) BAD("the signal handler's text is wrong");
}
enum { MOST = 64 };
static volatile int tids[MOST]; static int threads, pause_us;
static void *pester(void *unused)
{
	u64 s = 77; int cpus = sysconf(_SC_NPROCESSORS_CONF);

	while (!stop) {
		int tid; cpu_set_t one;

		s ^= s << 13; s ^= s >> 7; s ^= s << 17; tid = tids[(s >> 20) % threads];
		if (!tid) continue;
		if (s >> 40 & 7) syscall(SYS_tgkill, getpid(), tid, SIGUSR1);
		else { CPU_ZERO(&one); CPU_SET((s >> 50) % cpus, &one); sched_setaffinity(tid, sizeof one, &one); }
		if (s >> 45 & 1) usleep((s >> 46 & 63) * pause_us);
	}
	return unused;
}

/* ---- random cases ---- */
static size_t some_length(void) { int kind = rnd() % 16; return kind == 0 ? 1 + rnd() % 64 : kind < 6 ? 1 + rnd() % 700 : kind < 11 ? 1 + rnd() % 5000 : kind < 15 ? 1 + rnd() % 17000 : 1 + rnd() % 300000; }
/* Takes a page of what the function touches away. The handler gives it back. */
static void take_away(u8 *at, size_t n, int only_reading)
{
	me.faults = 0; me.missing = 0;
	if (rnd() % 4) return;
	me.missing = (u8 *)(((uintptr_t)at + rnd() % n) & -PAGE);
	mprotect(me.missing, PAGE, only_reading ? PROT_READ : PROT_NONE);
}
static void given_back(const char *what, size_t n)
{
	if (me.missing && me.faults != 1) { BAD("%s, %zu bytes: %d faults", what, n, me.faults); mprotect(me.missing, PAGE, PROT_READ | PROT_WRITE); }
	me.missing = 0; lent += me.faults;
}
/* Something small: over the end of a page, or with nothing behind it */
static void *small(int number, size_t n, int step) { u8 *at = me.area + (200 + 3 * number) * PAGE; return rnd() & 1 ? at + 2 * PAGE - n : at + PAGE - rnd() % (n / step) * step; }
static void fill(u8 *p, size_t n) { u32 a = rnd(); for (size_t k = 0; k < n; k++) p[k] = (a = a * 1103515245 + 12345) >> 16; }

static void case_chacha(u8 *want)
{
	int thumb = rnd() & 1, same = rnd() % 3 == 0; size_t n = some_length(), around = 64;
	u8 *in = me.area + PAGE + rnd() % PAGE, *out = same ? in : me.area + 100 * PAGE + rnd() % PAGE;
	u32 *key = small(0, 32, 4), *counter = small(1, 16, 4);

	for (int k = 0; k < 8; k++) key[k] = rnd();
	for (int k = 0; k < 4; k++) counter[k] = rnd();
	if (rnd() % 8 == 0) counter[0] = -(rnd() % 20);	/* over the counter's end */
	fill(in, n); if (!same) fill(out - around, n + 2 * around);
	memcpy(want, out - around, n + 2 * around); chacha(want + around, in, n, key, counter, usual, 20);
	code_begin = (u8 *)((thumb ? t_ChaCha20_ctr32_neon : ChaCha20_ctr32_neon) - CHACHA_BEFORE); code_size = CHACHA_BEFORE + CHACHA_SIZE;
	take_away(rnd() & 1 ? in : out, n, rnd() & same);
	one(thumb ? t_ChaCha20_ctr32_neon : ChaCha20_ctr32_neon, (u32)out, (u32)in, n, (u32)key, (u32)counter);
	given_back("chacha", n); code_begin = 0;
	if (memcmp(want, out - around, n + 2 * around)) BAD("chacha%s%s: %zu bytes, out %03x in %03x counter %08x", thumb ? " thumb" : "", same ? " in place" : "", n, (int)(uintptr_t)out & 4095, (int)(uintptr_t)in & 4095, counter[0]);
	sum(out - around, n + 2 * around); sum(key, 32); sum(counter, 16);
}
static void some_two(two *a, int wild) { for (int k = 0; k < 12; k++) a->v[k] = wild ? rnd() : rnd() & 0x3ffffff; }
static void case_blocks(void)
{
	size_t n = some_length(); u8 *in = me.area + PAGE + rnd() % PAGE; int wild = rnd() % 4 == 0;
	two *h = small(0, sizeof *h, 16), *power = small(1, 2 * sizeof *power, 16);
	struct call x;

	some_two(h, wild); some_two(power, wild); some_two(power + 1, wild); fill(in, n);
	code_begin = (u8 *)openssl_poly1305_neon2_blocks; code_size = 0x438;
	if (n > 32) take_away(in, (n - 1) / 32 * 32, 0); else me.missing = 0, me.faults = 0;
	x = one(openssl_poly1305_neon2_blocks, (u32)h, (u32)power, (u32)in, n, 0);
	given_back("poly1305 blocks", n); code_begin = 0;
	if (x.after[0] != (n - 1) % 32 + 1) BAD("poly1305 blocks: %u of %zu bytes left", x.after[0], n);
	sum(&x.after[0], 4); sum(h, sizeof *h); sum(power, 2 * sizeof *power);
}
static void case_multiply(void)
{
	two *r = small(0, sizeof *r, 16), *x = rnd() % 2 ? r : small(1, sizeof *x, 16), *y = small(2, sizeof *y, 16), *c = small(3, sizeof *c, 16);
	int wild = rnd() % 4 == 0;

	some_two(r, wild); some_two(x, wild); some_two(y, wild); some_two(c, wild);
	code_begin = (u8 *)openssl_poly1305_neon2_addmulmod; code_size = 0x144;
	take_away(rnd() & 1 ? (u8 *)r : rnd() & 1 ? (u8 *)y : (u8 *)c, 40, 0);
	one(openssl_poly1305_neon2_addmulmod, (u32)r, (u32)x, (u32)y, (u32)c, 0);
	given_back("poly1305 multiply", 40); code_begin = 0;
	sum(r, sizeof *r); sum(x, sizeof *x);
}
static void case_sha1(void)
{
	int thumb = rnd() & 1; size_t blocks = some_length() / 64 + 1; u8 *in = me.area + PAGE + rnd() % PAGE; u32 *h = small(0, 20, 4), want[5]; char *code = thumb ? t_sha1_block_data_order_neon : sha1_block_data_order_neon;

	for (int k = 0; k < 5; k++) want[k] = h[k] = rnd();
	fill(in, blocks * 64); sha1(want, in, blocks);
	code_begin = (u8 *)code; code_size = 0xd04;
	take_away(in, blocks * 64, 0);
	one(code, (u32)h, (u32)in, blocks, 0, 0);
	given_back("sha1", blocks * 64); code_begin = 0;
	if (memcmp(want, h, 20)) BAD("sha1%s: %zu blocks, in %03x", thumb ? " thumb" : "", blocks, (int)(uintptr_t)in & 4095);
	sum(h, 20);
}
static void case_mac(void)
{
	size_t n = some_length() % 20000, done = 0; u8 *in = me.area + PAGE + rnd() % PAGE, key[32], want[16], got[16]; mac_state s;

	fill(in, n + 1); fill(key, 32); poly1305(want, in, n, key);
	CRYPTO_poly1305_init_neon(s, key);
	while (done < n) { size_t m = rnd() % 3 ? n - done : 1 + rnd() % (n - done); CRYPTO_poly1305_update_neon(s, in + done, m); done += m; }
	CRYPTO_poly1305_finish_neon(s, got);
	if (memcmp(want, got, 16)) BAD("MAC of %zu bytes", n);
	sum(got, 16);
}

/* Code that is not quite BoringSSL's has to run as it is: 8 rounds instead of 20, and other constants. */
static void case_changed(void)
{
	u8 *copy, text[1500], got[1500], want[1500]; u32 key[8] = { 1, 2, 3 }, counter[4] = { 4, 5 }, other[4] = { 1, 2, 3, 4 };

	copy = mmap(0, 4 * PAGE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); fill(text, sizeof text);
	for (int kind = 0; kind < 3; kind++) {
		int changed = 0;

		memcpy(copy, ChaCha20_ctr32_neon - CHACHA_BEFORE, CHACHA_BEFORE + CHACHA_SIZE);
		if (kind == 1) for (u32 *p = (u32 *)(copy + CHACHA_BEFORE); p < (u32 *)(copy + CHACHA_BEFORE + CHACHA_SIZE); p++) if (*p == 0xe3a0b00a) { *p = 0xe3a0b004; changed++; }	/* mov r11, #10 */
		if (kind == 2) memcpy(copy, other, 16);
		if (kind == 1 && changed != 2) BAD("%d counters of rounds in the code", changed);
		__builtin___clear_cache((char *)copy, (char *)copy + 4 * PAGE);
		for (size_t n = 192; n <= sizeof text; n += 218) {	/* not to the code without NEON, which has a counter of its own */
			size_t m = n % 256 > 128 || n < 256 ? n : n - 128;

			if (m % 256 && m % 256 <= 128) continue;
			chacha(want, text, m, key, counter, kind == 2 ? other : usual, kind == 1 ? 8 : 20);
			one(copy + CHACHA_BEFORE, (u32)got, (u32)text, m, (u32)key, (u32)counter);
			if (memcmp(got, want, m)) BAD("changed code %d: %zu bytes", kind, m);
		}
	}
	munmap(copy, 4 * PAGE);
}

static u64 first_seed, sums[MOST]; static long count;
static void *work(void *number)
{
	int i = (intptr_t)number; u8 *want = malloc(310000);

	me.seed = (first_seed + i) * 0x9e3779b97f4a7c15ull + 1; me.sum = 14695981039346656037ull; me.tid = syscall(SYS_gettid);
	me.area = mmap(0, AREA, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	for (int k = 0; k < 4; k++) mprotect(me.area + (202 + 3 * k) * PAGE, PAGE, PROT_NONE);
	tids[i] = me.tid;
	case_changed();
	for (long t = 0; t < count; t++) switch (rnd() % 10) { case 0: case 1: case 2: case_chacha(want); break; case 3: case 4: case_blocks(); break; case 5: case 6: case_multiply(); break; case 7: case_mac(); break; default: case_sha1(); }
	tids[i] = 0; sums[i] = me.sum; free(want);
	return 0;
}

/* The examples of FIPS 180: "abc", and a million times "a" */
static void sha1_examples(void)
{
	static const u32 begin[5] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0 }, abc[5] = { 0xa9993e36, 0x4706816a, 0xba3e2571, 0x7850c26c, 0x9cd0d89d }, million[5] = { 0x34aa973c, 0xd4c4daa4, 0xf61eeb2b, 0xdbad2731, 0x6534016f };
	static u8 text[1000064]; u32 h[5];

	for (int k = 0; k < 4; k++) {
		char *code = k & 1 ? t_sha1_block_data_order_neon : sha1_block_data_order_neon; size_t n = k & 2 ? 1000000 : 3, all = k & 2 ? 1000064 : 64; u32 bits = __builtin_bswap32(n * 8);

		memset(text, 0, sizeof text); if (k & 2) memset(text, 'a', n); else memcpy(text, "abc", 3);
		text[n] = 0x80; memcpy(&text[all - 4], &bits, 4); memcpy(h, begin, 20);
		one(code, (u32)h, (u32)text, all / 64, 0, 0);
		if (memcmp(h, k & 2 ? million : abc, 20)) BAD("sha1 of %zu bytes", n);
	}
}

/* ---- BoringSSL's test vectors: a letter, and bytes in hexadecimal. C: key nonce counter in out. P: key in MAC. A: key nonce more in out MAC ---- */
static size_t hex(const char *s, u8 *out) { size_t n = 0; if (*s == '-') return 0; for (; s[2 * n] > ' '; n++) { unsigned b; sscanf(s + 2 * n, "%2x", &b); out[n] = b; } return n; }
static void chacha_known(int thumb, u8 *out, const u8 *in, size_t n, const u32 *key, const u32 *counter) { if (n) one(thumb ? t_ChaCha20_ctr32_neon : ChaCha20_ctr32_neon, (u32)out, (u32)in, n, (u32)key, (u32)counter); }
static void vectors(const char *name)
{
	static char line[1 << 20]; static u8 b[6][1 << 16], got[1 << 16]; size_t n[6]; int seen[3] = { 0 }; FILE *f = fopen(name, "r");

	if (!f) { BAD("no file %s", name); return; }
	while (fgets(line, sizeof line, f)) {
		int k = 0; _Alignas(4) u8 counter[16]; mac_state s; u8 mac[16]; const int thumb = seen[0] + seen[2] & 1;

		for (char *w = strtok(line + 1, " \n"); w && k < 6; w = strtok(0, " \n")) { n[k] = hex(w, b[k]); k++; }
		if (*line == 'C') {
			memcpy(counter, b[2], 4); memcpy(counter + 4, b[1], 12); seen[0]++;
			for (size_t m = 1; m <= n[3]; m++) for (int place = 0; place < 2; place++) {	/* each length, as in BoringSSL's test */
				memcpy(got, b[3], m); chacha_known(m & 1, got, place ? got : b[3], m, (u32 *)b[0], (u32 *)counter);
				if (memcmp(got, b[4], m)) BAD("vector: chacha, %zu bytes", m);
			}
		} else if (*line == 'P') {
			CRYPTO_poly1305_init_neon(s, b[0]); CRYPTO_poly1305_update_neon(s, b[1], n[1]); CRYPTO_poly1305_finish_neon(s, mac); seen[1]++;
			if (memcmp(mac, b[2], 16)) BAD("vector: poly1305, %zu bytes", n[1]);
		} else if (*line == 'A') {
			_Alignas(4) u8 once[64] = { 0 }; static const u8 none[16]; u64 lengths[2] = { n[2], n[3] };

			memset(counter, 0, 4); memcpy(counter + 4, b[1], 12); chacha_known(thumb, once, once, 64, (u32 *)b[0], (u32 *)counter);
			counter[0] = 1; chacha_known(thumb, got, b[3], n[3], (u32 *)b[0], (u32 *)counter); seen[2]++;
			CRYPTO_poly1305_init_neon(s, once); CRYPTO_poly1305_update_neon(s, b[2], n[2]); CRYPTO_poly1305_update_neon(s, none, -n[2] & 15); CRYPTO_poly1305_update_neon(s, got, n[3]); CRYPTO_poly1305_update_neon(s, none, -n[3] & 15); CRYPTO_poly1305_update_neon(s, (u8 *)lengths, 16); CRYPTO_poly1305_finish_neon(s, mac);
			if (n[3] != n[4] || memcmp(got, b[4], n[3]) || memcmp(mac, b[5], n[5])) BAD("vector: chacha20 and poly1305, %zu bytes", n[3]);
		}
	}
	printf("BoringSSL's vectors: %d chacha, %d poly1305, %d of both\n", seen[0], seen[1], seen[2]); fclose(f);
}

int main(int argc, char **argv)
{
	struct sigaction fault = { .sa_sigaction = on_fault, .sa_flags = SA_SIGINFO }, pestered = { .sa_sigaction = on_pester, .sa_flags = SA_SIGINFO | SA_RESTART };
	pthread_t t[MOST], p; static u8 stacks[MOST][65536] __attribute__((aligned(16)));

	if (argc < 6) return 2;
	first_seed = strtoull(argv[2], 0, 0); count = atol(argv[3]); threads = atoi(argv[4]);
	sigaction(SIGSEGV, &fault, 0); sigaction(SIGBUS, &fault, 0); sigaction(SIGUSR1, &pestered, 0);
	chacha((u8 *)said, (u8 *)said, sizeof said, said_key, said_counter, usual, 20);
	me.seed = 5; vectors(argv[1]); sha1_examples();
	pause_us = atoi(argv[5]);
	if (pause_us) pthread_create(&p, 0, pester, 0);
	for (int i = 0; i < threads; i++) { pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstack(&a, stacks[i], sizeof stacks[i]); pthread_create(&t[i], &a, work, (void *)(intptr_t)i); }
	for (int i = 0; i < threads; i++) pthread_join(t[i], 0);
	stop = 1; if (pause_us) pthread_join(p, 0);
	printf("SUM"); for (int i = 0; i < threads; i++) printf(" %016llx", (unsigned long long)sums[i]);
	printf("\n%ld calls, %ld pages came back, %ld signals, %ld of them inside a function: %d BAD\n", runs, lent, signals, inside, bad);
	return !!bad;
}
