/* Compares the matrix functions of two libhwui.so, or measures them:
 *   hwui_matrix_test ORIGINAL.so OTHER.so [ROUNDS]     on a processor with NEON (or qemu-arm-static -cpu cortex-a15) if one of them needs it
 *   hwui_matrix_test --speed A.so [B.so]
 * It loads the libraries itself, so they need no Android. The addresses are those of LineageOS 20 for 32-bit ARM, the ones that hwui_matrix.cc replaces.
 * Build: tools/hwui_matrix_test.sh */
#include <elf.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>

enum { CONCAT = 0x1844e0, TRANSLATE = 0x1845ec, MAP44 = 0x1847d0, MAP33 = 0x18d030 };
struct rect { float l, t, r, b; };
struct m33 { float m[9]; int32_t type; };
typedef float *concat_t(float *, const float *, const float *);
typedef float *__attribute__((pcs("aapcs"))) translate_t(float *, float, float, float);	/* Android passes numbers in the ordinary registers */
typedef void map44_t(struct rect *, const float *, const struct rect *);
typedef int map33_t(const struct m33 *, struct rect *, const struct rect *, int clip);

static const char *slots[1 << 16];
static __attribute__((used)) void report(uint32_t slot) { printf("a function that this test does not have: %s\n", slots[slot >> 2 & 0xffff]); exit(2); }
static __attribute__((naked)) void none(void) { asm("mov r0, r12\n b report"); }	/* the jump table leaves the address of the table's entry in r12 */

static int one(void) { return 1; }
static void clear(void *p, size_t n) { memset(p, 0, n); }

static uint8_t *load(const char *path)
{
	int fd = open(path, O_RDONLY);
	uint8_t *f, *base;
	off_t size = lseek(fd, 0, SEEK_END);
	if (fd < 0 || (f = mmap(0, size, PROT_READ, MAP_PRIVATE, fd, 0)) == MAP_FAILED) { perror(path); exit(1); }
	Elf32_Ehdr *e = (void *)f;
	Elf32_Phdr *p = (void *)(f + e->e_phoff);
	uint32_t end = 0, d[64] = {0}, *relr, where = 0;
	for (int k = 0; k < e->e_phnum; k++) if (p[k].p_type == PT_LOAD && p[k].p_vaddr + p[k].p_memsz > end) end = p[k].p_vaddr + p[k].p_memsz;
	base = mmap(0, end + 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	for (int k = 0; k < e->e_phnum; k++) if (p[k].p_type == PT_LOAD) memcpy(base + p[k].p_vaddr, f + p[k].p_offset, p[k].p_filesz);
	for (int k = 0; k < e->e_phnum; k++) if (p[k].p_type == PT_DYNAMIC) for (Elf32_Dyn *y = (void *)(base + p[k].p_vaddr); y->d_tag; y++) if (y->d_tag > 0 && y->d_tag < 64) d[y->d_tag] = y->d_un.d_val;
	relr = (void *)(base + d[36]);
	for (uint32_t k = 0; k < d[35] / 4; k++) {
		if (!(relr[k] & 1)) { where = relr[k]; *(uint32_t *)(base + where) += (uint32_t)base; where += 4; continue; }
		for (int b = 1; b < 32; b++) if (relr[k] >> b & 1) *(uint32_t *)(base + where + 4 * (b - 1)) += (uint32_t)base;
		where += 31 * 4;
	}
	static const struct { const char *name; void *f; } ours[] = { {"memcpy", memcpy}, {"memset", memset}, {"memmove", memmove}, {"malloc", malloc}, {"free", free}, {"calloc", calloc}, {"realloc", realloc},
		{"mallopt", one}, {"__aeabi_memclr", clear}, {"__aeabi_memclr4", clear}, {"__aeabi_memclr8", clear}, {"__aeabi_memmove8", memmove}, {"__cxa_guard_acquire", one}, {"__cxa_guard_release", one}, {"__cxa_atexit", one}, {"_Znwj", malloc}, {"_ZdlPv", free}, {"_Znaj", malloc}, {"_ZdaPv", free}, {"__aeabi_memcpy", memcpy}, {"__aeabi_memcpy4", memcpy}, {"__aeabi_memcpy8", memcpy}, {"__aeabi_memmove", memmove}, {"__aeabi_memmove4", memmove} };
	Elf32_Sym *sym = (void *)(base + d[DT_SYMTAB]);
	Elf32_Rel *rel = (void *)(base + d[DT_JMPREL]);
	for (uint32_t k = 0; k < d[DT_PLTRELSZ] / 8; k++) {
		Elf32_Sym *s = sym + ELF32_R_SYM(rel[k].r_info);
		const char *name = (char *)base + d[DT_STRTAB] + s->st_name;
		void *to = s->st_shndx ? base + s->st_value : (void *)none;
		for (unsigned n = 0; n < sizeof(ours) / sizeof(*ours); n++) if (!strcmp(name, ours[n].name)) to = ours[n].f;
		*(void **)(base + rel[k].r_offset) = to;
		slots[(uint32_t)(base + rel[k].r_offset) >> 2 & 0xffff] = name;
	}
	/* Variables of other libraries, such as the value that guards the stack: all of them are this one */
	static uint32_t variable[64];
	Elf32_Shdr *h = (void *)(f + e->e_shoff);
	for (int k = 0; k < e->e_shnum; k++) if (!strcmp((char *)f + h[e->e_shstrndx].sh_offset + h[k].sh_name, ".got"))
		for (uint32_t *w = (void *)(base + h[k].sh_addr); w < (uint32_t *)(base + h[k].sh_addr + h[k].sh_size); w++) if (!*w) *w = (uint32_t)variable;
	__builtin___clear_cache((char *)base, (char *)base + end);
	return base;
}
#define F(lib, type, at) ((type *)((lib) + (at) + 1))

static uint32_t seed = 1;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; return seed ^= seed << 5; }
static int strange;	/* also numbers that are infinite or none at all */
static float number(void)
{
	static const float odd[] = { INFINITY, -INFINITY, NAN };
	static const float some[] = { 0, -0.f, 1, -1, 0.5f, 2, 640, 360, 1.5f, 1.f / 3, 100.25f, -48, 1e-3f, 1e6f };
	if (strange && rnd() % 16 == 0) return odd[rnd() % 3];
	return rnd() % 3 ? some[rnd() % 14] : ((int)rnd() >> (rnd() % 24)) / 1024.f;
}
static void matrix(float *m, int kind)
{
	for (int k = 0; k < 16; k++) m[k] = k % 5 ? 0 : 1;
	if (kind >= 1) m[12] = number(), m[13] = number();
	if (kind >= 2) m[0] = number(), m[5] = number();
	if (kind >= 3) m[1] = number(), m[4] = number();
	if (kind == 4) { int k = rnd() % 16; m[k] = number(); }
	if (kind == 5) for (int k = 0; k < 16; k++) m[k] = number();
}
static struct rect rect(void)
{
	struct rect r = { number(), number(), number(), number() };
	if (rnd() & 1) { float x; if (r.l > r.r) x = r.l, r.l = r.r, r.r = x; if (r.t > r.b) x = r.t, r.t = r.b, r.b = x; }
	return r;
}
static int bad[4], good[4], notnumber, zero;
static void compare(int what, const float *a, const float *b, int n, const float *in, int m)
{
	int same = 1;
	for (int k = 0; k < n; k++) if (memcmp(a + k, b + k, 4)) { if (isnan(a[k]) && isnan(b[k])) notnumber++; else if (!a[k] && !b[k]) zero++; else same = 0; }
	if (same) { good[what]++; return; }
	if (bad[what]++ < 3) {
		printf("BAD %d\n  in   ", what); for (int k = 0; k < m; k++) printf(" %.9g", in[k]);
		printf("\n  first"); for (int k = 0; k < n; k++) printf(" %.9g", a[k]);
		printf("\n  other"); for (int k = 0; k < n; k++) printf(" %.9g", b[k]);
		printf("\n");
	}
}
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }

int main(int argc, char **argv)
{
	setvbuf(stdout, 0, _IOLBF, 0);
	if (argc > 2 && !strcmp(argv[1], "--speed")) {
		for (int l = 2; l < argc; l++) {
			uint8_t *lib = load(argv[l]);
			printf("%s\n", argv[l]);
			for (int kind = 1; kind <= 5; kind += kind == 3 ? 2 : 1) {
				float a[16], b[16], c[16]; struct rect r = { 10, 20, 300, 200 }, o; struct m33 m = { { 1, 0, 5, 0, 1, 6, 0, 0, 1 }, 0x80 };
				enum { N = 20000 };
				double t[5];
				seed = 7; matrix(a, kind); matrix(b, kind);
				if (kind >= 2) m.m[0] = 2, m.m[4] = 3;
				if (kind >= 3) m.m[1] = 0.25f, m.m[3] = 0.5f;
				if (kind == 5) m.m[6] = 0.001f;
				t[0] = now(); for (int k = 0; k < N; k++) F(lib, concat_t, CONCAT)(c, a, b);
				t[1] = now(); for (int k = 0; k < N; k++) { F(lib, translate_t, TRANSLATE)(c, 1, 2, 0); }
				t[2] = now(); for (int k = 0; k < N; k++) F(lib, map44_t, MAP44)(&o, a, &r);
				t[3] = now(); if (kind < 5) for (int k = 0; k < N; k++) F(lib, map33_t, MAP33)(&m, &o, &r, 1);
				t[4] = now();
				printf("  %-12s setConcat %5.0f  preTranslate %5.0f  MapRect %5.0f  mapRect %5.0f ns\n", (const char *[]){ "", "moved", "scaled", "turned", "", "perspective" }[kind], (t[1] - t[0]) / N, (t[2] - t[1]) / N, (t[3] - t[2]) / N, (t[4] - t[3]) / N);
			}
		}
		return 0;
	}
	if (argc < 3) return 1;
	uint8_t *A = load(argv[1]), *B = load(argv[2]);
	int rounds = argc > 3 ? atoi(argv[3]) : 300000;
	for (int k = 0; k < rounds; k++) {
		float in[36], x[16], y[16];
		int ka = rnd() % 6, kb = rnd() % 6;
		strange = k & 1;
		matrix(in, ka); matrix(in + 16, kb);
		F(A, concat_t, CONCAT)(x, in, in + 16); F(B, concat_t, CONCAT)(y, in, in + 16);
		compare(0, x, y, 16, in, 32);
		memcpy(x, in, 64); memcpy(y, in, 64);	/* the result in place of one of the matrices */
		F(A, concat_t, CONCAT)(x, x, in + 16); F(B, concat_t, CONCAT)(y, y, in + 16);
		compare(0, x, y, 16, in, 32);
		memcpy(x, in + 16, 64); memcpy(y, in + 16, 64);
		F(A, concat_t, CONCAT)(x, in, x); F(B, concat_t, CONCAT)(y, in, y);
		compare(0, x, y, 16, in, 32);
		memcpy(x, in, 64); memcpy(y, in, 64);
		F(A, translate_t, TRANSLATE)(x, in[16], in[17], in[18]); F(B, translate_t, TRANSLATE)(y, in[16], in[17], in[18]);
		compare(1, x, y, 16, in, 19);
		struct rect r = rect(), p, q;
		memcpy(in + 16, &r, 16);
		F(A, map44_t, MAP44)(&p, in, &r); F(B, map44_t, MAP44)(&q, in, &r);
		compare(2, &p.l, &q.l, 4, in, 20);
		struct m33 m = { { in[0], in[4], in[12], in[1], in[5], in[13], in[3], in[7], in[15] }, 0x80 }, n = m;	/* 0x80: the kind of matrix is not known yet */
		int clip = rnd() & 1, u = F(A, map33_t, MAP33)(&m, &p, &r, clip) & 255, v = F(B, map33_t, MAP33)(&n, &q, &r, clip) & 255;
		if (u != v) q.l = NAN, p.l = 0;
		compare(3, &p.l, &q.l, 4, in, 20);
		p = q = r;	/* in place */
		F(A, map33_t, MAP33)(&m, &p, &p, clip); F(B, map33_t, MAP33)(&n, &q, &q, clip);
		compare(3, &p.l, &q.l, 4, in, 20);
	}
	static const char *names[] = { "setConcat", "preTranslate", "MapRect (4x4)", "mapRect (3x3)" };
	for (int k = 0; k < 4; k++) printf("%-14s %d the same, %d different\n", names[k], good[k], bad[k]);
	printf("%d results were not a number in both, %d were -0 in one and 0 in the other\n", notnumber, zero);
	return bad[0] || bad[1] || bad[2] || bad[3];
}
