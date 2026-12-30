/*
 * Random work for malloc in several threads, for tools/android_memory.py test TREE. Every block holds a pattern that is checked before it is given back, often by another thread. Threads end and begin,
 * a child goes on with the heap while the others work, and after each round as much must be in use as before.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#define CHECK(x) do { if (!(x)) { char t[200]; int n = snprintf(t, 200, "bad: line %d %s\n", __LINE__, #x); write(2, t, n); _exit(3); } } while (0)
struct block { unsigned char *p; uint32_t n, id; };
enum { SHARED = 512, OWN = 300 };
static struct block shared[SHARED];
static pthread_mutex_t lock[SHARED];
static atomic_uint ids, ops;
static int rounds = 20000;
static uint32_t rnd(uint32_t *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }
static void fill(struct block *b) { for (uint32_t i = 0; i < b->n; i++) b->p[i] = (unsigned char)(b->id * 7 + i * 13); }
static void look(struct block *b, uint32_t n) { for (uint32_t i = 0; i < n; i++) CHECK(b->p[i] == (unsigned char)(b->id * 7 + i * 13)); }
static uint32_t some(uint32_t *s) { uint32_t r = rnd(s) % 100; return r < 60 ? rnd(s) % 65 : r < 90 ? rnd(s) % 1100 : r < 99 ? rnd(s) % 9000 : rnd(s) % 300000; }
static void make(struct block *b, uint32_t *s)
{
	uint32_t how = rnd(s) % 10;
	b->n = some(s); b->id = ids++;
	if (how < 6) b->p = malloc(b->n);
	else if (how < 8) {
		uint32_t one = 1 + rnd(s) % 8;
		b->n = b->n / one * one;
		b->p = calloc(b->n / one, one);
		for (uint32_t i = 0; b->p && i < malloc_usable_size(b->p); i++) CHECK(!b->p[i]);
	} else if (how == 8) { uint32_t a = 8u << rnd(s) % 8; b->p = memalign(a, b->n); CHECK(!((uintptr_t)b->p & (a - 1))); }
	else { void *q = NULL; uint32_t a = 16u << rnd(s) % 6; CHECK(!posix_memalign(&q, a, b->n)); b->p = q; CHECK(!((uintptr_t)q & (a - 1))); }
	CHECK(b->p); CHECK(!((uintptr_t)b->p & 7)); CHECK(malloc_usable_size(b->p) >= b->n);
	fill(b);
}
static void change(struct block *b, uint32_t *s)
{
	uint32_t n = some(s) + 1, old = b->n;
	look(b, old);
	b->p = realloc(b->p, n); CHECK(b->p); CHECK(malloc_usable_size(b->p) >= n);
	look(b, old < n ? old : n);
	b->n = n; fill(b);
}
static void end(struct block *b) { look(b, b->n); memset(b->p, 0xdd, b->n); free(b->p); b->p = NULL; }
static void work(uint32_t seed, int n)
{
	struct block own[OWN] = {{0}};
	uint32_t s = seed * 2654435761u | 1;
	for (int i = 0; i < n; i++, ops++) {
		uint32_t k = rnd(&s), mode = k >> 24 & 15;
		if (mode < 10) {
			struct block *b = &own[k % OWN];
			if (!b->p) make(b, &s); else if (mode < 2) change(b, &s); else end(b);
		} else {
			k %= SHARED;
			pthread_mutex_lock(&lock[k]);
			if (!shared[k].p) make(&shared[k], &s); else if (mode == 10) change(&shared[k], &s); else end(&shared[k]);
			pthread_mutex_unlock(&lock[k]);
		}
		if (i % 997 == 0) mallopt(M_PURGE, 0);
		if (i % 1009 == 0) free(NULL);
	}
	for (int i = 0; i < OWN; i++) if (own[i].p) end(&own[i]);
}
static pthread_key_t key;
static void late(void *p) { for (int i = 0; i < 300; i++) free(malloc(i)); free(p); }	/* malloc and free while the thread ends */
static void *thread(void *seed) { pthread_setspecific(key, malloc(40)); work((uintptr_t)seed, rounds / (1 + (uintptr_t)seed % 7)); return malloc(24); }
static size_t in_use(void) { mallopt(M_PURGE, 0); return mallinfo().uordblks; }
static size_t seen; static int count;
static void each(uintptr_t p, size_t n, void *arg) { seen += n; count++; (void)p; (void)arg; }
int main(int argc, char **argv)
{
	uint32_t seed = argc > 1 ? atoi(argv[1]) : 1;
	int threads = argc > 2 ? atoi(argv[2]) : 4;
	if (argc > 3) rounds = atoi(argv[3]);
	setvbuf(stdout, NULL, _IONBF, 0);
	pthread_key_create(&key, late);
	for (int i = 0; i < SHARED; i++) pthread_mutex_init(&lock[i], NULL);
	work(seed, 2000);
	for (int i = 0; i < SHARED; i++) if (shared[i].p) end(&shared[i]);
	size_t before = in_use(), after = 0;
	for (int round = 0; round < 6; round++) {
		pthread_t t[64];
		for (int i = 0; i < threads; i++) CHECK(!pthread_create(&t[i], NULL, thread, (void *)(uintptr_t)(seed * 1000 + round * 64 + i)));
		if (round % 2) {	/* a child while the others work */
			pid_t c = fork();
			CHECK(c >= 0);
			if (!c) {
				struct block b[100]; uint32_t s = seed + 5;
				for (int k = 0; k < 20; k++) { for (int i = 0; i < 100; i++) make(&b[i], &s); for (int i = 0; i < 100; i++) end(&b[i]); }
				_exit(0);
			}
			int st; CHECK(waitpid(c, &st, 0) == c); CHECK(st == 0);
		}
		work(seed + round, 3000);
		for (int i = 0; i < threads; i++) { void *r; CHECK(!pthread_join(t[i], &r)); free(r); }
		for (int i = 0; i < SHARED; i++) if (shared[i].p) end(&shared[i]);
		after = in_use();
		printf("round %d: %u calls, in use before %zu, after %zu\n", round, ops, before, after);
		CHECK(after == before);
	}
	/* the walk over the heap: finds a block of ours, and all calls work again behind it */
	void (*off)(void) = dlsym(RTLD_DEFAULT, "malloc_disable"), (*on)(void) = dlsym(RTLD_DEFAULT, "malloc_enable");
	int (*iterate)(uintptr_t, size_t, void (*)(uintptr_t, size_t, void *), void *) = dlsym(RTLD_DEFAULT, "malloc_iterate");
	if (off && on && iterate) {
		char *p = malloc(100000);
		off(); iterate((uintptr_t)p & ~4095, 4096 * 2, each, NULL); on();
		printf("iterate: %d blocks, %zu bytes\n", count, seen);
		CHECK(count >= 1); free(p);
	} else puts("no malloc_iterate");
	void *volatile huge = malloc((size_t)-5000); CHECK(!huge); CHECK(errno == ENOMEM);
	CHECK(!calloc(0x10000, 0x10000)); CHECK(!calloc(65537, 65536));
	void *z = malloc(0), *y = calloc(0, 5); CHECK(z && y && z != y); free(z); free(y);
	z = realloc(NULL, 10); CHECK(z); z = realloc(z, 0); CHECK(!z);
	/* a limit goes through the dispatch table: from here on every call must be counted */
	int (*android_mallopt)(int, void *, size_t) = dlsym(RTLD_DEFAULT, "android_mallopt");
	size_t limit = 30 << 20;
	if (android_mallopt && android_mallopt(3, &limit, sizeof limit)) {
		for (int i = 0; i < 20000; i++) { void *a = malloc(i % 1000), *b = calloc(1, 33); CHECK(a && b); a = realloc(a, 1 + i % 77); CHECK(a); free(a); free(b); }
		void *big[64]; int n = 0;
		while (n < 64 && (big[n] = malloc(1 << 20))) n++;
		printf("limit of 30 MB: %d blocks of 1 MB\n", n);
		CHECK(n >= 28 && n <= 30);
	} else puts("no limit");
	puts("ok");
	return 0;
}
