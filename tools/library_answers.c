/* What libz, libpng, libcrypto and libm of Android answer, for library_test.py: a line with a checksum for each of their functions that is tried. The inputs come from arithmetic, so they are the same each time. */
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char byte;
static uint64_t sum;
static void add(const void *p, size_t n) { for (const byte *b = p; n--; b++) sum = (sum ^ *b) * 0x100000001b3; }
static unsigned int seed = 7;
static unsigned int next(void) { seed = seed * 1103515245 + 12345; return seed >> 8; }
static void said(const char *what, int k) { printf("%s %d: %016llx\n", what, k, (unsigned long long)sum); sum = 0xcbf29ce484222325; }
static void *library;
static void *f(const char *name) { void *p = dlsym(library, name); if (!p) printf("%s is missing\n", name); return p; }
#define F(result, name, ...) result (*name)(__VA_ARGS__) = f(#name)

enum { SIZE = 200000 };
static byte in[SIZE + 64], out[2 * SIZE + 4096], back[SIZE + 64];

/* 0: noise, 1: text, 2: a picture, 3: the same byte, 4: noise with repeats from far away */
static void fill(byte *p, int n, int kind)
{
	static const char *words[] = { "the ", "camera ", "photo", "\n", "exposure ", "of ", "light, " };
	for (int i = 0; i < n;)
		if (kind == 1) for (const char *w = words[next() % 7]; *w && i < n;) p[i++] = *w++;
		else p[i] = kind == 0 ? next() : kind == 2 ? i % 997 / 4 + (next() & 3) : kind == 3 ? 9 : i > 30000 && i & 4096 ? p[i - 30000] : next(), i++;
}

static void z(void)
{
	F(unsigned long, crc32, unsigned long, const byte *, unsigned int); F(unsigned long, adler32, unsigned long, const byte *, unsigned int);
	F(int, compress2, byte *, unsigned long *, const byte *, unsigned long, int); F(int, uncompress, byte *, unsigned long *, const byte *, unsigned long);
	fill(in, SIZE, 0);
	for (int n = 0; n < 700; n++) for (int o = 0; o < 20; o += 3) { unsigned long c[] = { crc32(n, in + o, n), adler32(1, in + o, n) }; add(c, 8); }
	for (int n = 1000; n < SIZE; n = n * 3 / 2) { unsigned long c[] = { crc32(0, in + n % 13, n), adler32(n, in + n % 13, n) }; add(c, 8); }
	said("crc32, adler32", 0);
	for (int kind = 0; kind < 5; kind++)
		for (int level = 0; level < 10; level++) {
			unsigned long n = sizeof out, m = SIZE;
			fill(in, SIZE, kind);
			int r[] = { compress2(out, &n, in, SIZE, level), uncompress(back, &m, out, n) };
			if (memcmp(in, back, SIZE)) puts("NOT what went in");
			add(r, 8); add(&n, 4); add(out, n); said("compress2", kind * 10 + level);
		}
	for (int n = 1; n < 3000; n += 7) { unsigned long s = sizeof out, m = n; compress2(out, &s, in + n, n, n % 10); int r = uncompress(back, &m, out, s); add(&r, 4); add(out, s); add(back, m); out[s / 2] ^= 1 << n % 8; m = SIZE; r = uncompress(back, &m, out, s); add(&r, 4); }
	said("small pieces, some with a mistake", 0);
}

static void png(void)
{
	typedef struct { void *opaque; uint32_t version, width, height, format, flags, entries, warning; char message[64]; } image;
	F(int, png_image_write_to_memory, image *, void *, unsigned int *, int, const void *, int, const void *); F(int, png_image_begin_read_from_memory, image *, const void *, unsigned int); F(int, png_image_finish_read, image *, const void *, void *, int, void *);
	static byte pixels[400 * 300 * 8], again[400 * 300 * 8 + 64], file[400 * 300 * 9];
	static const int formats[] = { 0, 1, 2, 3, 0x13, 0x21 | 2, 0x33, 4, 5, 6, 7 };	/* grey, with alpha, colour, both, the other way round, alpha first, linear with 16 bits */
	for (int k = 0; k < 11; k++) for (int width = 370; width > 5; width /= 7) {
		image i = { .version = 1, .width = width, .height = 270, .format = formats[k] };
		unsigned int size = sizeof file;
		fill(pixels, sizeof pixels, 2 + 2 * (k & 1));
		int r = png_image_write_to_memory(&i, file, &size, 0, pixels, 0, 0);
		add(&r, 4); add(file, size);
		for (int l = 0; l < 11; l++) {
			image j = { .version = 1 };
			memset(again, 0, sizeof again);
			r = png_image_begin_read_from_memory(&j, file, size);
			add(&j.width, 12);
			j.format = formats[l];
			r += 2 * png_image_finish_read(&j, "\20\60\120", again, 0, 0);
			add(&r, 4); add(again, sizeof again);
		}
		said("png", k * 1000 + width);
	}
}

static void crypto(void)
{
	static const int lengths[] = { 0, 1, 15, 16, 17, 31, 32, 33, 63, 64, 65, 100, 127, 128, 129, 191, 192, 193, 255, 256, 257, 511, 1000, 4096, 10007, 100000 };
	F(int, EVP_Digest, const void *, size_t, byte *, unsigned int *, const void *, void *); F(byte *, HMAC, const void *, const void *, size_t, const byte *, size_t, byte *, unsigned int *);
	F(void *, EVP_CIPHER_CTX_new, void); F(int, EVP_CipherInit_ex, void *, const void *, void *, const byte *, const byte *, int); F(int, EVP_CipherUpdate, void *, byte *, int *, const byte *, int); F(int, EVP_CipherFinal_ex, void *, byte *, int *);
	F(void *, EVP_AEAD_CTX_new, const void *, const byte *, size_t, size_t); F(int, EVP_AEAD_CTX_seal, const void *, byte *, size_t *, size_t, const byte *, size_t, const byte *, size_t, const byte *, size_t);
	F(int, EVP_AEAD_CTX_open, const void *, byte *, size_t *, size_t, const byte *, size_t, const byte *, size_t, const byte *, size_t);
	F(int, X25519, byte *, const byte *, const byte *); F(void, X25519_public_from_private, byte *, const byte *); F(void, ED25519_keypair_from_seed, byte *, byte *, const byte *); F(int, ED25519_sign, byte *, const byte *, size_t, const byte *);
	F(int, ED25519_verify, const byte *, size_t, const byte *, const byte *);
	F(void *, BN_bin2bn, const byte *, size_t, void *); F(size_t, BN_bn2bin, const void *, byte *); F(void *, BN_new, void); F(void *, BN_CTX_new, void); F(int, BN_mod_exp_mont, void *, const void *, const void *, const void *, void *, void *);
	F(int, BN_mod_exp_mont_consttime, void *, const void *, const void *, const void *, void *, void *);
	F(void *, EC_GROUP_new_by_curve_name, int); F(void *, EC_POINT_new, const void *); F(int, EC_POINT_mul, const void *, void *, const void *, const void *, const void *, void *); F(size_t, EC_POINT_point2oct, const void *, const void *, int, byte *, size_t, void *);
	F(void, CRYPTO_chacha_20, byte *, const byte *, size_t, const byte *, const byte *, uint32_t);
	static const char *digests[] = { "EVP_md5", "EVP_sha1", "EVP_sha224", "EVP_sha256", "EVP_sha384", "EVP_sha512", 0 };
	static const char *ciphers[] = { "EVP_aes_128_ctr", "EVP_aes_192_ctr", "EVP_aes_256_ctr", "EVP_aes_128_cbc", "EVP_aes_256_cbc", "EVP_aes_128_ecb", "EVP_aes_256_ecb", "EVP_des_ede3_cbc", 0 };
	static const char *aeads[] = { "EVP_aead_aes_128_gcm", "EVP_aead_aes_256_gcm", "EVP_aead_chacha20_poly1305", "EVP_aead_xchacha20_poly1305", "EVP_aead_aes_128_gcm_siv", "EVP_aead_aes_256_gcm_siv", "EVP_aead_aes_128_ctr_hmac_sha256", 0 };
	static const int keys[] = { 16, 32, 32, 32, 16, 32, 48 }, nonces[] = { 12, 12, 12, 24, 12, 12, 12 };
	fill(in, SIZE, 0);
	for (int k = 0; digests[k]; k++) {
		const void *(*md)(void) = f(digests[k]);
		for (int n = 0; n < 26; n++) for (int o = 0; o < 3; o++) {
			byte d[64]; unsigned int size;
			EVP_Digest(in + o, lengths[n], d, &size, md(), 0); add(d, size);
			HMAC(md(), in, 7 + n * 5, in + o, lengths[n], d, &size); add(d, size);
		}
		said(digests[k], 0);
	}
	for (int k = 0; ciphers[k]; k++) {
		const void *(*c)(void) = f(ciphers[k]);
		for (int n = 0; n < 26; n++) for (int o = 0; o < 2; o++) {
			void *x = EVP_CIPHER_CTX_new(); int a = 0, b = 0, c1 = 0, c2 = 0;
			EVP_CipherInit_ex(x, c(), 0, in + n, in + 60 + n, 1); EVP_CipherUpdate(x, out + o, &a, in + 100 + o, lengths[n]); EVP_CipherFinal_ex(x, out + o + a, &b); add(out + o, a + b);
			x = EVP_CIPHER_CTX_new(); EVP_CipherInit_ex(x, c(), 0, in + n, in + 60 + n, 0); EVP_CipherUpdate(x, back, &c1, out + o, a + b); EVP_CipherFinal_ex(x, back + c1, &c2);
			if (c1 + c2 != lengths[n] || memcmp(back, in + 100 + o, lengths[n])) puts("NOT what went in");
		}
		said(ciphers[k], 0);
	}
	for (int k = 0; aeads[k]; k++) {
		const void *(*a)(void) = f(aeads[k]);
		for (int n = 0; n < 26; n++) for (int more = 0; more < 60; more += 13) {
			void *x = EVP_AEAD_CTX_new(a(), in + 3 * n, keys[k], 0); size_t size = 0, size2 = 0;
			int r = EVP_AEAD_CTX_seal(x, out, &size, sizeof out, in + 200, nonces[k], in + 300, lengths[n], in + 7, more); add(&r, 4); add(out, size);
			r = EVP_AEAD_CTX_open(x, back, &size2, SIZE, in + 200, nonces[k], out, size, in + 7, more);
			if (!r || size2 != lengths[n] || memcmp(back, in + 300, size2)) puts("NOT what went in");
			out[size / 2] ^= 4; if (EVP_AEAD_CTX_open(x, back, &size2, SIZE, in + 200, nonces[k], out, size, in + 7, more)) puts("a change was NOT noticed");
		}
		said(aeads[k], 0);
	}
	for (int n = 0; n < 300; n++) { CRYPTO_chacha_20(out, in + n % 5, n * 7, in + 50, in + 90, n); add(out, n * 7); }
	said("chacha20", 0);
	for (int n = 0; n < 12; n++) {
		byte a[64], b[64], c[64], pub[32], sig[64];
		X25519_public_from_private(a, in + 32 * n); X25519_public_from_private(b, in + 32 * n + 1000); X25519(c, in + 32 * n, b); X25519(b, in + 32 * n + 1000, a);
		if (memcmp(b, c, 32)) puts("the two do NOT agree");
		add(a, 32); add(c, 32);
		ED25519_keypair_from_seed(pub, a, in + 32 * n + 2000); ED25519_sign(sig, in, 77 * n, a); add(pub, 32); add(sig, 64);
		if (!ED25519_verify(in, 77 * n, sig, pub)) puts("a signature is NOT right");
	}
	said("curve25519", 0);
	void *ctx = BN_CTX_new();
	for (int n = 32; n <= 384; n += 32) {
		in[2 * n - 1] |= 1; in[n] |= 128;
		void *m = BN_bin2bn(in + n, n, 0), *b = BN_bin2bn(in + 5000, n - 1, 0), *e = BN_bin2bn(in + 6000, n > 128 ? 16 : n, 0), *r = BN_new(), *s = BN_new();
		BN_mod_exp_mont(r, b, e, m, ctx, 0); BN_mod_exp_mont_consttime(s, b, e, m, ctx, 0);
		memset(out, 0, 800); BN_bn2bin(r, out); BN_bn2bin(s, out + 400); add(out, 800);
		if (memcmp(out, out + 400, 400)) puts("two ways do NOT agree");
	}
	said("powers of large numbers", 0);
	static const int curves[] = { 713, 415, 715, 716 };
	for (int k = 0; k < 4; k++) for (int n = 0; n < 4; n++) {
		void *g = EC_GROUP_new_by_curve_name(curves[k]), *p = EC_POINT_new(g), *q = EC_POINT_new(g), *a = BN_bin2bn(in + 100 * n, 28, 0), *b = BN_bin2bn(in + 100 * n + 50, 28, 0);
		EC_POINT_mul(g, p, a, 0, 0, ctx); EC_POINT_mul(g, q, a, p, b, ctx);
		add(out, EC_POINT_point2oct(g, p, 4, out, 200, ctx)); add(out, EC_POINT_point2oct(g, q, 4, out, 200, ctx));
	}
	said("elliptic curves", 0);
}

static double number(int n)
{
	static const double odd[] = { 0, -0., 1, -1, .5, 2, INFINITY, -INFINITY, NAN, 1e-300, 1e300, 1e-40, 3.14159265358979, 709, -745, 1e-20 };
	union { struct { uint32_t l, h; } w; double d; } u;
	if (n < 16) return odd[n];
	u.w.l = next() | next() << 24; u.w.h = next() | next() << 24;
	return n % 4 == 0 ? u.d : (int)(next() % 2000001 - 1000000) / (n % 4 == 1 ? 1e6 : n % 4 == 2 ? 1e4 : 1e2) + u.w.l * 1e-15;
}

static void m(void)
{
	static const char *one[] = { "sin", "cos", "tan", "asin", "acos", "atan", "sinh", "cosh", "tanh", "asinh", "acosh", "atanh", "exp", "exp2", "expm1", "log", "log2", "log10", "log1p", "logb", "cbrt", "sqrt", "erf", "erfc", "lgamma", "tgamma", "floor", "ceil", "round", "rint", "nearbyint", "trunc", "fabs", 0 },
		*two[] = { "pow", "atan2", "fmod", "hypot", "fmin", "fmax", "fdim", "copysign", "nextafter", "remainder", 0 };
	char name[20];
	for (int k = 0; one[k]; k++) {
		double (*d)(double) = f(one[k]); snprintf(name, 20, "%sf", one[k]); float (*s)(float) = f(name);
		for (int n = 0; n < 3000; n++) { double r = d(number(n)); if (r != r) r = 0; add(&r, 8); }
		said(one[k], 0);
		for (int n = 0; n < 3000; n++) { float r = s(number(n)); if (r != r) r = 0; add(&r, 4); }
		said(name, 0);
	}
	for (int k = 0; two[k]; k++) {
		double (*d)(double, double) = f(two[k]); snprintf(name, 20, "%sf", two[k]); float (*s)(float, float) = f(name);
		for (int n = 0; n < 3000; n++) { double r = d(number(n), number(n * 7 % 3000)); if (r != r) r = 0; add(&r, 8); }
		said(two[k], 0);
		for (int n = 0; n < 3000; n++) { float r = s(number(n), number(n * 7 % 3000)); if (r != r) r = 0; add(&r, 4); }
		said(name, 0);
	}
}

/* Sound in Ogg files and calls */
static void opus(void)
{
	F(void *, opus_encoder_create, int, int, int, int *); F(int, opus_encode, void *, const short *, int, byte *, int); F(int, opus_encoder_ctl, void *, int, ...);
	F(void *, opus_decoder_create, int, int, int *); F(int, opus_decode, void *, const byte *, int, short *, int, int); F(int, opus_decode_float, void *, const byte *, int, float *, int, int);
	static short pcm[2 * 960], heard[2 * 5760];
	static float real[2 * 5760];
	for (int kind = 0; kind < 18; kind++) {
		int channels = 1 + kind % 2, rate = kind % 3 == 0 ? 8000 : kind % 3 == 1 ? 16000 : 48000, frame = rate / 50, error, phase = 0;
		void *e = opus_encoder_create(rate, channels, 2048 + kind / 9, &error), *d = opus_decoder_create(48000, channels, &error), *g = opus_decoder_create(48000, channels, &error);
		opus_encoder_ctl(e, 4002, 9000 + kind * 7000);	/* bits per second */
		for (int k = 0; k < 40; k++) {
			for (int i = 0; i < frame * channels; i++) phase += 300 + 40 * k, pcm[i] = (phase & 0x7fff) - 0x4000 + (next() & 1023);
			int n = opus_encode(e, pcm, frame, out, 4000), m = opus_decode(d, k % 13 == 12 ? 0 : out, k % 13 == 12 ? 0 : n, heard, 960, 0), r = opus_decode_float(g, out, n, real, 960, 0);	/* now and then a piece is lost */
			add(&n, 4); if (n > 0) add(out, n);
			add(&m, 4); if (m > 0) add(heard, m * channels * 2);
			if (r > 0) add(real, r * channels * 4);
		}
		said("opus", kind);
	}
}

/* The places of letters */
static void letters(void)
{
	F(void *, hb_blob_create_from_file, const char *); F(void *, hb_face_create, void *, unsigned int); F(void *, hb_font_create, void *); F(void, hb_font_set_scale, void *, int, int);
	F(void *, hb_buffer_create, void); F(void, hb_buffer_add_utf8, void *, const char *, int, unsigned int, int); F(void, hb_buffer_guess_segment_properties, void *); F(void, hb_shape, void *, void *, const void *, unsigned int);
	F(byte *, hb_buffer_get_glyph_infos, void *, unsigned int *); F(byte *, hb_buffer_get_glyph_positions, void *, unsigned int *); F(void, hb_buffer_clear_contents, void *);
	static const char *texts[] = { "Settings", "AVATAR To. Wa fi ffl 1/2", "\xc3\x84\xc3\xa9\xcc\x81 \xce\xa9\xd0\x96", "Shutter 1/250 f/5.6 ISO 3200", "e\xcc\x88\xcc\xa3 x" };
	void *font = hb_font_create(hb_face_create(hb_blob_create_from_file("/system/fonts/Roboto-Regular.ttf"), 0)), *b = hb_buffer_create();
	for (int k = 0; k < 40; k++) {
		unsigned int n = 0;
		hb_font_set_scale(font, 700 + 331 * k, 700 + 331 * k); hb_buffer_clear_contents(b); hb_buffer_add_utf8(b, texts[k % 5], -1, 0, -1); hb_buffer_guess_segment_properties(b); hb_shape(font, b, 0, 0);
		byte *what = hb_buffer_get_glyph_infos(b, &n), *where = hb_buffer_get_glyph_positions(b, &n);
		add(&n, 4); for (unsigned int i = 0; i < n; i++) add(what + 20 * i, 12), add(where + 20 * i, 16);
		if (!n) puts("NOT one letter");
		said("hb_shape", k);
	}
}

/* Sound at another rate. AudioResampler of Android 13 is a C++ class: its functions in the order of its table, behind the two that end it */
struct piece { const void *raw; size_t frames; };
struct giver { void *const *table; const byte *from; int size, left; };
static int give(struct giver *g, struct piece *p) { if ((int)p->frames > g->left) p->frames = g->left; p->raw = p->frames ? g->from : 0; return p->frames ? 0 : -1; }
static void took(struct giver *g, struct piece *p) { g->from += p->frames * g->size; g->left -= p->frames; p->frames = 0; p->raw = 0; }
static void rates(void)
{
	void **(*create)(int, int, int, int) = f("_ZN7android14AudioResampler6createE14audio_format_tiiNS0_11src_qualityE");
	static void *const table[] = { 0, 0, give, took };
	static short pcm[2 * 9000];
	static float real[2 * 9000];
	static int answer[2 * 4096];
	for (int i = 0; i < 18000; i++) pcm[i] = (i * 37 & 0x3fff) - 0x2000 + (next() & 4095), real[i] = pcm[i] / 32768.f;
	for (int format = 1; format <= 5; format += 4) for (int quality = 0; quality < 8; quality++) for (int channels = 1; channels <= 2; channels++) for (int k = 0; k < 4; k++) {
		static const int from[] = { 44100, 8000, 48000, 32000 }, to[] = { 48000, 48000, 44100, 44100 };
		if (format == 5 && quality && quality < 5) continue;	/* only the dynamic ones take real numbers */
		void **r = create(format, channels, to[k], quality);
		struct giver g = { table, format == 1 ? (byte *)pcm : (byte *)real, channels * (format == 1 ? 2 : 4), 9000 };
		memset(answer, 0, sizeof answer);
		((void (*)(void *, int))((void **)*r)[3])(r, from[k]); ((void (*)(void *, float, float))((void **)*r)[4])(r, .8f, .3f);
		for (int part = 0; part < 4; part++) { int n = ((size_t (*)(void *, int *, size_t, struct giver *))((void **)*r)[5])(r, answer + 2 * 300 * part, 300, &g); add(&n, 4); }
		add(answer, sizeof answer); said("AudioResampler", format * 1000 + quality * 100 + channels * 10 + k);
	}
}

int main(int n, char **a)
{
	static const struct { const char *name; void (*try)(void); } all[] = { { "libz.so", z }, { "libpng.so", png }, { "libcrypto.so", crypto }, { "libm.so", m }, { "libopus.so", opus }, { "libharfbuzz_ng.so", letters },
		{ "libaudioprocessing.so", rates } };
	for (int i = 1; i < n; i++) for (int k = 0; k < sizeof all / sizeof *all; k++) if (!strcmp(a[i], all[k].name)) {
		if (!(library = dlopen(a[i], RTLD_NOW))) { puts(dlerror()); return 1; }
		sum = 0xcbf29ce484222325; all[k].try();
	}
	puts("end");
	return 0;
}
