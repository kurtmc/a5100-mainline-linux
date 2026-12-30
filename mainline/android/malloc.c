/*
 * A small stock of free blocks for every thread, in front of the jemalloc in Android's C library. That one is built to save memory: every malloc and every free takes a lock and costs 400 to 600
 * instructions, and a slab whose last block is freed goes back to the kernel at once. tools/android_memory.py puts this into the library.
 *
 * The blocks in stock are ordinary blocks of jemalloc, which it believes to be in use. So everything else in the library goes on working with the same heap: realloc, memalign, malloc_usable_size,
 * mallinfo, fork. A stock holds 33 KB at most, when all sizes are full. A thread gets one after WAIT calls, so that the many threads that only sleep cost nothing.
 *
 * It is off unless the property ro.a5100.malloc is 1, because it takes protection away. Android's allocator ends a program that frees a block twice, and mostly one that reads a block after it was freed, as the
 * page is gone. Here such a page stays, so reading goes on unnoticed. A block that is freed twice is noticed only while it is in stock, and one address inside a block is as good as another.
 *
 * The thread's word 6 behind the thread pointer (TLS_SLOT_SANITIZER, which only the other allocator of Android uses) has the stock, or how many calls the thread has made, or OFF.
 */
#include <stddef.h>
#include <stdint.h>

#define HIDDEN __attribute__((visibility("hidden")))
#define SLOW __attribute__((noinline))
#define likely(x) __builtin_expect(!!(x), 1)

enum { WAIT = 128, OFF = 4095, KINDS = 24, SMALL = 1024, M_PURGE = -101 };

/* jemalloc 5.1.0 as in android-13.0.0_r75, on 32 bits */
struct page { void *extent; uint32_t kind; uint8_t slab; };		/* rtree_leaf_elm_t */
struct blocks { int32_t low, count; void **behind; };			/* cache_bin_t */
extern HIDDEN struct { char lock[72]; struct page *of[1024]; } je_extents_rtree;
extern HIDDEN int *je_tcache_bin_info;
extern HIDDEN unsigned int je_tsd_tsd;
extern HIDDEN char *je_arenas[];
HIDDEN void *je_malloc(size_t), je_free(void *);
HIDDEN void je_arena_tcache_fill_small(void *tsd, void *arena, const void *tcache, struct blocks *, unsigned int kind, uint64_t);
HIDDEN void je_tcache_bin_flush_small(void *tsd, const void *tcache, struct blocks *, unsigned int kind, unsigned int rest);
/* bionic */
extern HIDDEN struct { char before[0x28]; const void *dispatch; } __libc_globals;	/* set when something watches the calls of malloc */
void *pthread_getspecific(unsigned int);
const void *__system_property_find(const char *);
void abort(void);
HIDDEN void pthread_key_clean_all(void) __asm__("_Z21pthread_key_clean_allv");
/* the library's own versions stay where they are, for everything that is rare */
HIDDEN void *old_malloc(size_t), *old_calloc(size_t, size_t), *old_realloc(void *, size_t), old_free(void *);
HIDDEN int old_mallopt(int, int);
HIDDEN void *a5_memset(void *, int, size_t), *a5_memcpy(void *, const void *, size_t);

struct stock {
	struct { uint16_t top, first, end, unused; } of[KINDS];		/* from the start of the stock, in bytes */
	void *block[12 * 8 + 8 * 8 + 4 * 8];
};

static inline uintptr_t *mine(void)
{
	uintptr_t *thread;
	asm("mrc p15, 0, %0, c13, c0, 3" : "=r"(thread));
	return thread + 6;
}

#define AT(s, offset) (*(void **)((char *)(s) + (offset)))

/* 8, 16 .. 64, then four sizes up to each power of two */
static inline unsigned int kind_of(size_t less)		/* the size less 1 */
{
	unsigned int shift = 29 - __builtin_clz(less | 32);
	return (less >> shift) + 4 * shift - 12;
}

static inline size_t size_of(unsigned int kind)
{
	return kind < 4 ? 8 * kind + 8 : ((kind & 3) + 5) << ((kind >> 2) + 2);
}

static inline const struct page *page_of(const void *p)		/* of a small block, else NULL */
{
	const struct page *page = je_extents_rtree.of[(uintptr_t)p >> 22];
	if (!page)
		return NULL;
	page += (uintptr_t)p >> 12 & 1023;
	return page->slab && page->kind < KINDS ? page : NULL;
}

static inline void *tsd(void)
{
	return (char *)pthread_getspecific(je_tsd_tsd) + 8;
}

/* The lowest blocks were put in first. */
static void give_back(struct stock *s, unsigned int kind, unsigned int count)
{
	unsigned int first = s->of[kind].first, i, left = (s->of[kind].top - first) / 4 - count;
	void **block = &AT(s, first);
	struct blocks all = { 0, count, block + count };

	je_tcache_bin_flush_small(tsd(), (char *)je_arenas - 0x1fc, &all, kind, 0);	/* reads only the arena */
	for (i = 0; i < left; i++)
		block[i] = block[count + i];
	s->of[kind].top = first + 4 * left;
}

static void give_all_back(struct stock *s)
{
	for (unsigned int k = 0; k < KINDS; k++)
		if (s->of[k].top != s->of[k].first)
			give_back(s, k, (s->of[k].top - s->of[k].first) / 4);
}

static void *fetch(struct stock *s, unsigned int kind)
{
	static const uint8_t part[KINDS] = { 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3 };	/* 16 >> part blocks */
	unsigned int first = s->of[kind].first;
	int i;
	void **block = &AT(s, first);
	struct blocks new = { 0, 0, block + (16 >> part[kind]) };

	je_arena_tcache_fill_small(tsd(), je_arenas[0], part - 0x204, &new, kind, 0);	/* reads only the shifts */
	if (new.count <= 0)
		return NULL;
	for (i = 0; i < new.count; i++)		/* moves something only when the memory ran out */
		block[i] = new.behind[i - new.count];
	s->of[kind].top = first + 4 * (new.count - 1);
	return block[new.count - 1];
}

static int wanted(void)
{
#ifdef ALWAYS	/* for the tests, where there are no properties */
	return 1;
#endif
	const char *property = (const char *)__system_property_find("ro.a5100.malloc");	/* a number, then the value */
	return property && property[4] == '1';
}

/* The stock of this thread, or NULL. */
static struct stock *stock(void)
{
	uintptr_t *my = mine(), now = *my;
	struct stock *s;
	unsigned int k, at;

	if (__libc_globals.dispatch || now == OFF)
		return NULL;
	if (now > OFF)
		return (struct stock *)now;
	if (now < WAIT) {
		*my = now + 1;
		return NULL;
	}
	*my = OFF;
	if (!wanted())
		return NULL;
	s = je_malloc(sizeof *s);
	if (!s)
		return NULL;
	for (k = 0, at = offsetof(struct stock, block); k < KINDS; k++) {
		je_tcache_bin_info[k] = 16;	/* what fetch() may ask for. Nothing else reads it, jemalloc's own stocks are off. */
		s->of[k].top = s->of[k].first = at;
		s->of[k].end = at += k < 8 ? 12 * 4 : k < 16 ? 8 * 4 : 4 * 4;
	}
	*my = (uintptr_t)s;
	return s;
}

SLOW static void *slow_malloc(size_t size)
{
	struct stock *s = stock();
	void *p = s && size - 1 < SMALL ? fetch(s, kind_of(size - 1)) : NULL;
	return p ? p : old_malloc(size);
}

void *new_malloc(size_t size)
{
	struct stock *s = (struct stock *)*mine();
	if (likely(!__libc_globals.dispatch && size - 1 < SMALL && (uintptr_t)s > OFF)) {
		unsigned int kind = kind_of(size - 1), top = s->of[kind].top;
		if (likely(top != s->of[kind].first)) {
			s->of[kind].top = top - 4;
			return AT(s, top - 4);
		}
	}
	return slow_malloc(size);
}

/* A block that is freed a second time while it is in stock would go to two owners. */
static inline void put(struct stock *s, unsigned int kind, void *p)
{
	void **top = &AT(s, s->of[kind].top), **first = &AT(s, s->of[kind].first), **at = top;
	while (at != first)
		if (*--at == p)
			abort();
	*top = p;
	s->of[kind].top += 4;
}

SLOW static void slow_free(void *p)
{
	const struct page *page = page_of(p);
	struct stock *s = page ? stock() : NULL;
	if (!s) {
		old_free(p);
		return;
	}
	unsigned int kind = page->kind;
	if (s->of[kind].top == s->of[kind].end)
		give_back(s, kind, (s->of[kind].end - s->of[kind].first) / 8);
	put(s, kind, p);
}

void new_free(void *p)
{
	struct stock *s = (struct stock *)*mine();
	if (likely(!__libc_globals.dispatch && (uintptr_t)s > OFF)) {
		const struct page *page = page_of(p);
		if (likely(page)) {
			unsigned int kind = page->kind;
			if (likely(s->of[kind].top != s->of[kind].end)) {
				put(s, kind, p);
				return;
			}
		}
	}
	slow_free(p);
}

void *new_calloc(size_t count, size_t size)
{
	size_t all;
	void *p;
	if (__builtin_mul_overflow(count, size, &all) || all - 1 >= SMALL || __libc_globals.dispatch)
		return old_calloc(count, size);
	p = new_malloc(all);
	return p ? a5_memset(p, 0, size_of(kind_of(all - 1))) : p;	/* the whole block, as jemalloc does */
}

void *new_realloc(void *old, size_t size)
{
	const struct page *page;
	size_t before;
	void *p;
	if (size - 1 >= SMALL || __libc_globals.dispatch)
		return old_realloc(old, size);
	if (!old)
		return new_malloc(size);
	page = page_of(old);
	if (!page)
		return old_realloc(old, size);
	if (page->kind == kind_of(size - 1))
		return old;
	before = size_of(page->kind);
	p = new_malloc(size);
	if (p) {
		a5_memcpy(p, old, before < size ? before : size);
		new_free(old);
	}
	return p;
}

/* In pthread_exit, in place of pthread_key_clean_all: that ends jemalloc's data of this thread. */
void leave(void)
{
	uintptr_t *my = mine(), now = *my;
	*my = OFF;
	if (now > OFF) {
		give_all_back((struct stock *)now);
		je_free((void *)now);
	}
	pthread_key_clean_all();
}

int new_mallopt(int what, int value)
{
	uintptr_t now = *mine();
	if (what == M_PURGE && now > OFF)
		give_all_back((struct stock *)now);
	return old_mallopt(what, value);
}
