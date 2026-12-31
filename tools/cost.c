#define _GNU_SOURCE
/*
 * What would the camera's processor pay for this? A plugin for QEMU that runs the memory accesses of the emulated machine through caches like those of the camera, and adds up what each piece of code cost each thread. tools/perf/cost.py works it.
 * Build:  gcc -O2 -shared -fPIC -I/usr/include/glib-2.0 -I/usr/lib/glib-2.0/include tools/cost.c -o build/cost.so
 * Start:  QEMU="-plugin $PWD/build/cost.so,out=FILE" LD_PRELOAD=$PWD/build/cost.so tools/android_card.sh try ...
 * With LD_PRELOAD the clock of the machine goes, while it counts, as fast as the camera's processor would get on with the work. Then a time that a program in the machine measures is an estimate for the camera, without the card and the graphics chip, and an animation draws as many pictures as there.
 * FILE always has the number of all instructions, renewed 20 times a second, as tools/instructions.c does it. FILE.ctl is a socket that takes one line and answers with one:
 *   start ADDRESS [NAME=NUMBER ..]  count from now on. ADDRESS is that of __switch_to in the kernel, the numbers are those of `price` below, in ns, and `clock`
 *   stop RESULT                     write what was counted to the file RESULT, and go on without counting
 *   total                           instructions and ns so far
 * COST_START=ADDRESS in the environment counts from the machine's first instruction on.
 * While it does not count, the machine is almost as fast as without the plugin. While it counts, it is several times slower than the camera.
 *
 * The camera: Cortex-A5, 32 KB for instructions (2 ways) and 32 KB for data (4 ways) in each core, replaced at random. PL310 with 512 KB for all, 16 ways in turn, which fetches the neighbour of each missing line and, with each reading access, the line 8 further on in the same page.
 * Not modelled: who writes takes the line from the other cores, cache maintenance, the graphics chip's share of the memory, waiting for results from the block before.
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <glib.h>
#include <qemu-plugin.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

enum { CPUS = 8, THREADS = 1 << 15, BLOCKS = 1 << 22, L2_SETS = 1024, L2_WAYS = 16, L1_LINES = 1024, WALKS = 128, PACKED = 1 << 26, AHEAD = 1u << 31, LINE = ~AHEAD };
typedef uint32_t u32;
typedef uint64_t u64;

/* What one costs in ns: an instruction, or each word of those that move several; a line from the second cache, from memory, and one that was fetched ahead; writing to a line that is not in the first cache (the write buffer hides most of it, and all of it if line follows line); a page that the TLB does not know; a division that the A5 has to do in software;
 * the same lines for code; a branch that goes the other way than the last times;  a jump to an address in a register, which the A5 does not know before;
 * a system call, interrupt or fault: getpid takes 635 ns on the camera and its instructions explain 337. The emulated processor is an A15, for which the kernel runs a loop at each entry against Spectre-BHB that the A5 does not need: 90 ns of the missing 298 are that loop.
 * small: a page that is not among the last ten of code or of data, for which there is a small table before the TLB.
 * Measured on the camera with tools/cost_loops.c (its table: tools/cost_loops.txt): all but store_near, store_far and divide, which are guessed. The walks through memory there contain more than one of these: of 234 ns for a
 * read somewhere in 4 MB, 6 are the instruction, an eighth of the lines is still in the second cache, and of the pages the TLB knows an eighth. The entries of the page tables are found in the first cache: with 2048 pages
 * next to each other one costs 22 ns more than one that the TLB knows, with a line of the table for each page 224 more. That writing line after line costs nothing more: mainline/initramfs/speed.c. */
 /* pack=1 is no price but a question: what if the code of all programs and libraries, and of the kernel for itself, lay in the order in which it is first used, without what is never used in between? More than sorting functions can reach. */
static struct { u32 instruction, near, far, store_near, store_far, ahead, walk, divide, clock, code_near, code_far, wrong, indirect, trap, small, pack; } price, usual = { 2, 43, 225, 20, 100, 49, 22, 80, 1, 42, 218, 14, 12, 208, 4, 0 };
static const struct { const char *name; size_t at; } names[] = {
#define P(x) { #x, offsetof(typeof(price), x) }
	P(instruction), P(near), P(far), P(store_near), P(store_far), P(ahead), P(walk), P(divide), P(clock), P(code_near), P(code_far), P(wrong), P(indirect), P(trap), P(small), P(pack)
};

struct count { u32 thread, pc; unsigned short instructions, words, divides; short waits; u64 runs; u32 code_near, code_far, near, far, store_near, store_far, ahead, walks, pages, jumps, code_ahead, code_walks, code_pages, wrong; };	/* one piece of code in one thread. cost.py reads it. code_ahead, code_walks and code_pages are part of ahead, walks and pages: the processor's own counters tell code from data */
struct thread { u32 tid, tgid; char name[16]; };
struct block { u32 number, line, line2, pc; unsigned short lines, lines2, instructions, words, divides; short waits; unsigned char end, fetches; u32 after; };	/* words: those that the instructions move beyond one each */
struct seen { struct count *count; u32 thread; };
struct piece { struct piece *next; u32 used; struct count c[1 << 14]; };

enum { FLOWS, JUMPS, MAYBE, SOMEWHERE };	/* struct block, end: no branch, always the same one (or a return), one with a condition, to an address in a register */
static struct cpu {
	const struct block *last; u64 straight; u32 fetched; unsigned char guess[1024];	/* the block before, since when it has run without a jump, and pieces of 8 bytes since then */

	struct count *now;
	u64 ns, random;
	u32 thread, line, code_line, page, code_page, written;
	int busy;
	u64 since, worked;	/* host time of this processor's last start, and how long it has run */
	struct seen *seen;	/* by the number of the block */
	struct count **table; u32 mask, filled;
	struct piece *pieces;
	u32 data[L1_LINES], code[L1_LINES], walk[WALKS], small[2][10], oldest[2], space;
} __attribute__((aligned(64))) cpus[CPUS];

static qemu_plugin_id_t me;
static qemu_plugin_u64 total;
static int out, listener;
static atomic_int wanted, counting;	/* 1 = count. A processor that sees a difference changes over */
static u32 switch_to, kernel = 0xc0000000, l2[L2_SETS][L2_WAYS], origin_known;
	/* kernel: where the kernel's own memory begins, 0xb0000000 with CONFIG_VMSPLIT_3G_OPT. Its modules lie in the 16 MB before */
static unsigned char l2_next[L2_SETS];
static u64 origin;	/* host address of physical address 0 */
static struct qemu_plugin_register *registers[CPUS][16];
static struct thread *threads;
static atomic_uint n_threads, n_blocks, n_packed, n_packed_kernel, *packed;	/* packed: where each line of memory with code would lie, see pack */
static pthread_mutex_t naming = PTHREAD_MUTEX_INITIALIZER;
static struct { u32 comm, pid, tgid; } where;	/* in the kernel's task_struct */
static u32 thread_table[THREADS * 2];

/* The machine's clock. QEMU asks clock_gettime for it, and with LD_PRELOAD that is this one. */
static struct { atomic_uint turn; u64 host, machine; double speed; } pace = { .speed = 1 };

static u64 host_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC_RAW, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }

static u64 machine_ns(u64 host)
{
	for (;;) {
		u32 turn = atomic_load(&pace.turn);
		u64 t = pace.machine + (u64)((double)(int64_t)(host - pace.host) * pace.speed);
		atomic_thread_fence(memory_order_acquire);
		if (!(turn & 1) && atomic_load(&pace.turn) == turn) return t;
	}
}

static void set_pace(double speed)
{
	u64 host = host_ns(), machine = machine_ns(host);
	atomic_fetch_add(&pace.turn, 1);
	pace.host = host; pace.machine = machine; pace.speed = speed;
	atomic_fetch_add(&pace.turn, 1);
}

QEMU_PLUGIN_EXPORT int clock_gettime(clockid_t id, struct timespec *t)
{
	static int (*real)(clockid_t, struct timespec *);
	if (!real) real = dlsym(RTLD_NEXT, "clock_gettime");
	if (id != CLOCK_MONOTONIC || !pace.host) return real(id, t);
	u64 ns = machine_ns(host_ns());
	t->tv_sec = ns / 1000000000; t->tv_nsec = ns % 1000000000;
	return 0;
}

QEMU_PLUGIN_EXPORT int ppoll(struct pollfd *f, nfds_t n, const struct timespec *t, const sigset_t *m)
{
	static int (*real)(struct pollfd *, nfds_t, const struct timespec *, const sigset_t *);
	double speed = pace.speed;
	if (!real) real = dlsym(RTLD_NEXT, "ppoll");
	if (!t || speed == 1 || !pace.host) return real(f, n, t, m);
	double ns = (t->tv_sec * 1e9 + t->tv_nsec) / speed;
	if (ns > 1e7) ns = 1e7;	/* the speed changes: look again */
	struct timespec longer = { 0, (long)ns };
	return real(f, n, &longer, m);
}

/* As many ns on the machine's clock as the camera's processors need for what these did meanwhile. On a busy computer this thread comes late and the processors stand still for a while, so what the clock got wrong is made up for in the next 5 ms. */
static void *keep_pace(void *none)
{
	u64 ns[CPUS] = { 0 }, worked[CPUS] = { 0 }, last = host_ns();
	double should = 0;	/* what the clock should say */

	for (;; usleep(500)) {
		u64 now = host_ns(), did = 0, took = 0;
		double wall = now - last, share, rate, is = machine_ns(now), speed;

		last = now;
		if (!counting || !price.clock) { if (pace.speed != 1) set_pace(1); should = 0; continue; }
		for (int v = 0; v < CPUS; v++) {
			u64 n = cpus[v].ns, since = cpus[v].since, w = cpus[v].worked + (cpus[v].busy && now > since ? now - since : 0);
			if (n >= ns[v] && w > worked[v] && should) { did += n - ns[v]; took += w - worked[v]; }
			ns[v] = n; worked[v] = w;
		}
		if (!should) should = is;	/* the first round only looks */
		share = took / wall; if (share > 1) share = 1;	/* so much of the time at least one of them worked. The rest of it goes by as usual */
		rate = took ? (double)did / took * share + 1 - share : 1;
		should += rate * wall;
		speed = rate + (should - is) / 5e6;
		set_pace(speed > 1 ? 1 : speed < 0.001 ? 0.001 : speed);
	}
	return none;
}

static u32 reg(unsigned v, int n)
{
	static __thread GByteArray *b;
	if (!b) b = g_byte_array_new();
	g_byte_array_set_size(b, 0);
	return registers[v][n] && qemu_plugin_read_register(registers[v][n], b) ? *(u32 *)b->data : 0;
}

/* The task of processor 0 for idle times is called swapper/0. It is its own parent and its own group: that shows where a task has its numbers. */
static int find_places(const u32 *t, u32 at, u32 words)
{
	const char *name = memmem(t, words * 4, "swapper/0", 10);

	if (!name) return 0;
	for (u32 k = 3; k + 7 < words; k++) if (t[k] == at && t[k + 1] == at && t[k + 6] == at) {
		u32 tgid = t[k - 1] ? k - 2 : k - 1;	/* a kernel with CONFIG_STACKPROTECTOR has a random number in between */
		where.tgid = tgid * 4; where.pid = tgid * 4 - 4;
		__atomic_store_n(&where.comm, name - (char *)t, __ATOMIC_RELEASE);	/* last: the other processors look whether it is there */
		return 1;
	}
	return 0;
}

static u32 *read_task(u32 task, GByteArray *b, u32 *size)
{
	for (*size = 4096; *size >= 1024; *size -= 512) {
		g_byte_array_set_size(b, 0);
		if (qemu_plugin_read_memory_vaddr(task, b, *size)) return (u32 *)b->data;
	}
	return NULL;
}

/* Every task descends from swapper/0, which may not run for a long time on a busy machine. A task has its parent's address twice in a row: goes up from all such pairs. */
static void find_ancestor(u32 task)
{
	GByteArray *mine = g_byte_array_new(), *b = g_byte_array_new();
	u32 size, other, *t = read_task(task, mine, &size), *up;

	if (t && !find_places(t, task, size / 4)) for (u32 k = 3; k + 7 < size / 4 && !where.comm; k++) {
		u32 at = t[k], before = task;
		if (t[k + 1] != at) continue;
		for (int depth = 0; depth < 40 && at >= kernel && !(at & 31) && at != before; depth++) {
			if (!(up = read_task(at, b, &other)) || other < (k + 7) * 4 || find_places(up, at, other / 4)) break;
			before = at; at = up[k];
		}
	}
	g_byte_array_free(mine, TRUE); g_byte_array_free(b, TRUE);
}

static u32 thread_of(u32 task)
{
	static __thread GByteArray *b;
	struct thread t = { 0 };
	u32 k, at;

	if (!b) b = g_byte_array_new();
	if (!where.comm) {
		find_ancestor(task);
		if (!where.comm) return 0;
	}
	g_byte_array_set_size(b, 0);
	if (!qemu_plugin_read_memory_vaddr(task + where.pid, b, 8)) return 0;
	memcpy(&t, b->data, 8);
	g_byte_array_set_size(b, 0);
	if (qemu_plugin_read_memory_vaddr(task + where.comm, b, 16)) memcpy(t.name, b->data, 15);
	pthread_mutex_lock(&naming);
	for (at = t.tid * 2654435761u >> 16; (k = thread_table[at %= THREADS * 2]); at++) if (threads[k].tid == t.tid && threads[k].tgid == t.tgid) break;
	if (!k && n_threads < THREADS - 1) { k = n_threads++; thread_table[at] = k; }
	if (k) threads[k] = t;	/* its name may be new */
	pthread_mutex_unlock(&naming);
	return k;
}

static void change(void *none);

static void switched(unsigned v, void *none)
{
	struct cpu *c = &cpus[v];
	u32 k;

	thread_of(reg(v, 0));	/* the last name counts: a new process gets its own late */
	k = thread_of(reg(v, 2));
	if (threads[k].tgid != threads[c->thread].tgid) c->page = c->code_page = ~0;
	c->space = threads[k].tgid; c->thread = k; c->line = c->code_line = ~0;
	if (wanted != counting) qemu_plugin_reset(me, change, NULL);
}

static struct count *new_count(struct cpu *c, u32 thread, u32 pc, const struct block *b)
{
	struct piece *p = c->pieces;
	struct count *n;
	u32 at;

	if (c->filled * 2 >= c->mask) {
		u32 mask = c->mask * 2 + 1;
		struct count **t = calloc(mask + 1, sizeof *t);
		for (u32 k = 0; k <= c->mask; k++) if ((n = c->table[k])) {
			for (at = (n->pc * 2654435761u ^ n->thread * 40503u) & mask; t[at]; at = (at + 1) & mask);
			t[at] = n;
		}
		free(c->table); c->table = t; c->mask = mask;
	}
	for (at = (pc * 2654435761u ^ thread * 40503u) & c->mask; (n = c->table[at]); at = (at + 1) & c->mask)
		if (n->pc == pc && n->thread == thread && n->instructions == b->instructions) return n;
	if (!p || p->used == G_N_ELEMENTS(p->c)) { p = calloc(1, sizeof *p); p->next = c->pieces; c->pieces = p; }
	n = c->table[at] = &p->c[p->used++]; c->filled++;
	n->thread = thread; n->pc = pc; n->instructions = b->instructions; n->words = b->words; n->divides = b->divides; n->waits = b->waits;
	return n;
}

static int l2_find(u32 line)
{
	u32 *s = l2[line % L2_SETS];
	for (int w = 0; w < L2_WAYS; w++) if ((s[w] & LINE) == line) return w;
	return -1;
}

static void l2_put(u32 line, u32 flag)
{
	u32 set = line % L2_SETS;
	if (l2_find(line) < 0) l2[set][l2_next[set]++ % L2_WAYS] = line | flag;
}

/* A line that the first cache does not have. 0: the second one has it, 1: it was fetched ahead, 2: from memory. All processors work on the second cache without a lock: a mistake now and then does not matter. */
static int below(u32 line, int store)
{
	int way = l2_find(line), r = 0;

	if (way < 0) { l2_put(line, 0); l2_put(line ^ 1, AHEAD); r = 2; }
	else if (l2[line % L2_SETS][way] & AHEAD) { l2[line % L2_SETS][way] = line; r = 1; }
	if (!store && (line + 8) / 128 == line / 128) { l2_put(line + 8, AHEAD); l2_put((line + 8) ^ 1, AHEAD); }
	return r;
}

/* place: which address decides where it lies. The A5's cache for data goes by the physical one, that for code by the virtual one ("VIPT aliasing instruction cache" in the kernel's log) */
static int first(struct cpu *c, u32 *cache, int ways, u32 line, u32 place)
{
	u32 *s = cache + place % (L1_LINES / ways) * ways;

	for (int w = 0; w < ways; w++) if (s[w] == line) return 1;
	c->random = c->random * 6364136223846793005ull + 1442695040888963407ull;
	s[(c->random >> 40) % ways] = line;
	return 0;
}

static u32 mix(u32 a, u32 b) { a = (a ^ b * 40503u) * 2654435761u; return a ^ a >> 15; }

/*
 * Another page. The TLB has 128 entries for code and data together, two for each place. The kernel's own memory is mapped in pieces of 1 MB. What the TLB does not know is read from the tables in memory, through the
 * caches like everything else: an entry for the MB, and one for the page. Where the tables lie is made up, the plugin does not see it, but not which entries share a line.
 */
static u32 look_up(struct cpu *c, struct count *n, u32 address, int code)
{
	int piece = address >= kernel && address < kernel + 0x2f800000;
	u32 space = address < kernel - 0x1000000 ? c->space : 0, key = (address >> 12 & (piece ? ~0xffu : ~0u)) ^ space << 20, *w = &c->walk[(address >> (piece ? 20 : 12)) % (WALKS / 2) * 2], ns = price.small;

	for (int k = 0; k < 10; k++) if (c->small[code][k] == key) return 0;
	c->small[code][c->oldest[code]++ % 10] = key;

	if (w[0] == key) goto end;
	if (w[1] == key) { w[1] = w[0]; w[0] = key; goto end; }
	w[1] = w[0]; w[0] = key;
	n->walks++; n->code_walks += code; ns += price.walk;
	for (int level = 0; level < 2 - piece; level++) {
		u32 line = level ? 0x20000000 + (mix(space, address >> 21) & 0xfffff) * 128 + 64 + (address >> 15) % 64 : 0x10000000 + (mix(space, 0) & 0x3ffff) * 512 + (address >> 23);
		if (first(c, c->data, 4, line, line)) continue;
		switch (below(line, 0)) {
		case 0: n->near++; ns += price.near; break;
		case 1: n->ahead++; ns += price.ahead; break;
		default: n->far++; ns += price.far;
		}
	}
end:
	c->ns += ns; n->pages++; n->code_pages += code;
	return ns;
}

static inline void fetch(struct cpu *c, struct count *n, u32 line, u32 place)
{
	u32 ns;

	if (line == c->code_line) return;
	c->code_line = line;
	if (first(c, c->code, 2, line, place)) return;
	switch (below(line, 0)) {
	case 0: n->code_near++; ns = price.code_near; break;
	case 1: n->ahead++; n->code_ahead++; ns = price.ahead; break;
	default: n->code_far++; ns = price.code_far;
	}
	c->ns += ns; c->straight += ns;	/* nothing is fetched in the meantime */
}

/*
 * The A5 fetches 8 bytes in a cycle and starts one instruction. After a jump it has nothing to start for 2 cycles, unless what it fetched before the jump, or the memory, kept it busy for longer: a loop of three or
 * four instructions takes 4 cycles.
 */
static inline void jump(struct cpu *c, const struct block *b)
{
	const struct block *l = c->last;
	int away = (l->after ^ b->pc) & 0xfff;	/* the same code can lie at several addresses */
	u32 ns = 0;

	if (l->end == MAYBE) {
		unsigned char *g = &c->guess[l->number % sizeof c->guess];
		if ((*g > 1) != !!away) { ns = price.wrong; if (c->now) c->now->wrong++; }
		if (away) *g += *g < 3; else *g -= *g > 0;
	} else if (l->end == SOMEWHERE) ns = price.indirect;
	if (away) {
		u64 least = (2 + c->fetched) * price.instruction, had = c->ns - c->straight;
		if (had < least && l->end != FLOWS) ns += least - had;
		c->fetched = 0; c->straight = c->ns + ns;
	} else if (b->pc & 7) c->fetched--;
	c->ns += ns;
	if (c->now) c->now->jumps += ns;
}

static void run(unsigned v, void *data)
{
	const struct block *b = data;
	struct cpu *c = &cpus[v];
	struct seen *s = &c->seen[b->number];
	struct count *n = s->count;

	if (!n || s->thread != c->thread) {
		/* The same code lies at different addresses in different processes, and QEMU translates it only once. */
		u32 pc = b->pc >= kernel ? b->pc : (reg(v, 15) & ~0xfffu) | (b->pc & 0xfff);
		n = s->count = new_count(c, c->thread, pc, b); s->thread = c->thread;
	}
	if (c->last) jump(c, b);
	c->last = b; c->fetched += b->fetches;
	c->now = n;
	if (b->pc >> 5 == 0xffff0000 >> 5) { c->ns += price.trap; n->jumps += price.trap; }	/* the vectors */
	n->runs++;
	c->ns += (b->instructions + b->words + b->waits) * price.instruction + b->divides * price.divide;
	if (price.pack && b->pc < 0xffff0000) {
		for (u32 k = 0; k < b->lines + b->lines2; k++) {
			u32 l = (k < b->lines ? b->line + k : b->line2 + k - b->lines) & (PACKED - 1), at = packed[l];
			if (!at) { u32 none = 0; at = b->pc < kernel - 0x1000000 ? atomic_fetch_add(&n_packed, 1) + 1 : PACKED / 2 + atomic_fetch_add(&n_packed_kernel, 1); if (!atomic_compare_exchange_strong(&packed[l], &none, at)) at = none; }
			if (at >> 7 != c->code_page) { c->code_page = at >> 7; c->straight += look_up(c, n, at < PACKED / 2 ? 0x40000000 + (c->code_page << 12) : kernel, 1); }
			fetch(c, n, 0x30000000 + at, at);
		}
		return;
	}
	if (n->pc >> 12 != c->code_page) { c->code_page = n->pc >> 12; c->straight += look_up(c, n, n->pc, 1); }
	for (u32 k = 0; k < b->lines; k++) fetch(c, n, b->line + k, (n->pc >> 5) + k);
	if (b->lines2) { c->code_page++; c->straight += look_up(c, n, c->code_page << 12, 1); }
	for (u32 k = 0; k < b->lines2; k++) fetch(c, n, b->line2 + k, (c->code_page << 7) + k);
}

static void touch(unsigned v, qemu_plugin_meminfo_t info, u64 address, void *none)
{
	struct cpu *c = &cpus[v];
	struct count *n = c->now;
	int store = qemu_plugin_mem_is_store(info);
	struct qemu_plugin_hwaddr *h;
	u32 line;

	if (address >> 5 == c->line || !n) return;
	c->line = address >> 5;
	h = qemu_plugin_get_hwaddr(info, address);
	if (!h || qemu_plugin_hwaddr_is_io(h)) return;
	line = qemu_plugin_hwaddr_phys_addr(h) >> 5;
	if (address >> 12 != c->page) { c->page = address >> 12; look_up(c, n, address, 0); }
	if (first(c, c->data, 4, line, line)) return;
	if (store) {
		int next = line - c->written < 3;	/* one line after the other, as memset does it */
		int r = below(line, 1);
		c->written = line;
		if (next); else if (!r) { n->store_near++; c->ns += price.store_near; } else { n->store_far++; c->ns += price.store_far; }
	} else switch (below(line, 0)) {
	case 0: n->near++; c->ns += price.near; break;
	case 1: n->ahead++; c->ns += price.ahead; break;
	default: n->far++; c->ns += price.far;
	}
}

/* What an instruction does besides one step: a division, or moving more than one word */
/*
 * Floating point: the A5 starts one instruction each cycle, but a result cannot be used at once. How long that takes was measured on the camera (tools/cost_loops.txt),
 * and what is not in that table is from GCC's description of the A5 (gcc/config/arm/cortex-a5.md): double multiply and add, and double division, with the 4 cycles added that single division takes longer on the camera than there. ARM's manual of the unit does not say it. What an instruction waits for is
 * worked out within a block only, so a loop that needs the results of its round before seems too cheap.
 */
/* The cycle from which on something can be used: a register of floating point, one of the processor in an addition, shifted or multiplied, as an address. single: the last instruction took one cycle, a branch can start with it */
struct wait { u32 now, reg[64], flags, multiply, divide, plain[16], shifted[16], address[16], loaded; int single; };

static void floats(u32 w, struct block *b, struct wait *t)
{
	int twice = w >> 8 & 1, op = w >> 20 & 11, op2 = w >> 16 & 15, op3 = w >> 6 & 3, d, n, m, use_d = 0, use_n = 1, use_m = 1, set = 1, late = 4, wide_d = twice, wide_m = twice;
	u32 start = t->now;

#define REG(v, x, wide) ((wide) ? ((w >> (x) & 1) << 4 | (w >> (v) & 15)) * 2 & 63 : (w >> (v) & 15) << 1 | (w >> (x) & 1))
#define NEED(r, wide) do { if (t->reg[r] > start) start = t->reg[r]; if ((wide) && t->reg[((r) + 1) & 63] > start) start = t->reg[((r) + 1) & 63]; } while (0)
	if ((w & 0x0f000e10) == 0x0e000a00) {	/* calculates */
		switch (op) {
		case 0: case 1: case 9: case 10: use_d = 2; late = twice ? 11 : 8; if (t->multiply > start) start = t->multiply; break;	/* multiply and add */
		case 2: late = twice ? 7 : 4; if (t->multiply > start) start = t->multiply; break;
		case 3: break;
		case 8: late = twice ? 33 : 18; if (t->divide > start) start = t->divide; break;
		default:
			use_n = 0;
			if (!(op3 & 1)) { use_m = 0; late = 3; }	/* a constant */
			else if (op2 == 1 && op3 == 3) { late = twice ? 33 : 18; if (t->divide > start) start = t->divide; }	/* root */
			else if (op2 == 4 || op2 == 5) { set = 0; use_d = 1; use_m = op2 == 4; }	/* compares */
			else if (op2 == 7) wide_d = !twice;	/* between single and double */
			else if (op2 == 8) wide_m = 0;	/* from an integer */
			else if (op2 >= 12) wide_d = 0;	/* to an integer */
		}
		d = REG(12, 22, wide_d); n = REG(16, 7, twice); m = REG(0, 5, wide_m);
		if (use_n) NEED(n, twice);
		if (use_m) NEED(m, wide_m);
		if (use_d == 2) { u32 at = t->reg[d] - (twice ? 6 : 3); if (t->reg[d] > 6 && at > start) start = at; }	/* what is added to comes in only after the multiplication */
		else if (use_d) NEED(d, wide_d);
		if (set) { t->reg[d] = start + late; if (wide_d) t->reg[d + 1] = start + late; }
		else t->flags = start + 2;
		if (late == 18 || late == 33) t->divide = start + late;
		if (twice && (op < 3 || op == 9 || op == 10)) t->multiply = start + 4;	/* no other multiplication in the middle of a double one */
	} else if ((w & 0x0f000f10) == 0x0e000a10) {	/* one register from or to the processor */
		n = REG(16, 7, 0);
		if ((w & 0x00f00000) == 0x00f00000) { if (t->flags > start) start = t->flags; }	/* the flags of a comparison */
		else if (w & 0x00100000) NEED(n, 0);
		else if (!(w & 0x00e00000)) t->reg[n] = start + 2;
	} else if ((w & 0x0fe00000) == 0x0c400000) {	/* two registers from or to the processor */
		m = REG(0, 5, twice);
		if (w & 0x00100000) NEED(m, 1); else t->reg[m] = t->reg[(m + 1) & 63] = start + 2;
	} else if ((w & 0x0f200e00) == 0x0d000a00) {	/* loads or stores one */
		d = REG(12, 22, twice);
		if (w & 0x00100000) { t->reg[d] = start + 2 + twice; if (twice) t->reg[d + 1] = start + 3; }
		else NEED(d, twice);
	}
	b->waits += start - t->now;
	t->now = start;
}

/* Not glib's: this file is also loaded before programs that do not have glib, and those miss its table at once */
static int is_word(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

static int starts(const char *s, const char *with) { return !strncmp(s, with, strlen(with)); }

static int is_condition(const char *s) { return strlen(s) == 2 && strstr("eq ne hs cs lo cc mi pl vs vc hi ls ge lt gt le", s) != NULL; }

/* The number of the next register of the processor in an instruction's text, -1: something else, -2: the end. *in: 1 within [], 2 within {}. *mark: what came before it: ']' or '!' or ',' .. */
static int next_register(const char **at, int *in, int *back, int *bent, int *parts)
{
	static const char names[16][4] = { "r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "sb", "sl", "fp", "ip", "sp", "lr", "pc" };
	const char *p = *at;
	size_t n;

	for (; *p && !is_word(*p); p++) {
		if (*p == '[') *in = 1; else if (*p == '{') *in = 2;
		else if (*p == ']') { *in = 0; if (p[1] == ',') *back = 1; } else if (*p == '}') *in = 0;
		else if (*p == '!') *back = 1;
		else if (*p == ',') ++*parts;
	}
	if (!*p) { *at = p; return -2; }
	for (n = 0; is_word(p[n]) || p[n] == '_'; n++);
	*at = p + n;
	if (n == 3 && (!strncmp(p, "lsl", 3) || !strncmp(p, "lsr", 3) || !strncmp(p, "asr", 3) || !strncmp(p, "ror", 3) || !strncmp(p, "rrx", 3))) *bent = 1;
	for (int k = 0; k < 16; k++) if (n == 2 && !strncmp(p, names[k], 2)) return k;
	return -1;
}

/* When can this instruction start, and when can its result be used? In cycles, as measured on the camera (tools/cost_loops.txt). From QEMU's text of it: that is slow, but it happens only once for each block */
static void integers(const char *text, u32 words, int is_float, u32 w, struct block *b, struct wait *t)
{
	char name[12] = "";
	int out[20], address[4], n = 0, n_address = 0, in = 0, back = 0, bent = 0, parts = 0, which, bent_one = -1, listed = 0, first = 0, kind;
	enum { OTHER, LOAD, STORE, MULTIPLY, SHIFT, COMPARE, BRANCH, FREE } what = OTHER;
	const char *p = text, *base;
	u32 start, end, later = 0;

	for (size_t k = 0; *p && *p != ' ' && *p != '.' && *p != '\t'; p++) if (k < sizeof name - 1) name[k++] = *p;
	while (*p && *p != ' ' && *p != '\t') p++;
	while ((which = next_register(&p, &in, &back, &bent, &parts)) != -2) {
		if (bent && bent_one < 0 && !in && n) bent_one = out[n - 1];
		if (which < 0) continue;
		if (in == 1 && n_address < 4) address[n_address++] = which; else if (n < 20) { listed |= in == 2; out[n++] = which; }
	}
	base = name;
	if (starts(base, "ldm") || starts(base, "stm")) { address[n_address++] = out[0]; first = 1; }
	if (starts(base, "pop") || starts(base, "push")) { address[n_address++] = 13; back = 1; }
	if (starts(base, "ldr") || starts(base, "ldm") || starts(base, "pop")) what = LOAD;
	else if (starts(base, "str") || starts(base, "stm") || starts(base, "push")) what = STORE;
	else if (starts(base, "mul") || starts(base, "mla") || starts(base, "mls") || starts(base, "umull") || starts(base, "smull") || starts(base, "umlal") || starts(base, "smlal") || starts(base, "smul") || starts(base, "smla") || starts(base, "smm") || starts(base, "umaal")) what = MULTIPLY;
	else if (starts(base, "lsl") || starts(base, "lsr") || starts(base, "asr") || starts(base, "ror") || starts(base, "uxt") || starts(base, "sxt")) what = SHIFT;
	else if (starts(base, "cmp") || starts(base, "cmn") || starts(base, "tst") || starts(base, "teq")) what = COMPARE;
	else if (!strcmp(base, "b") || !strcmp(base, "bl") || starts(base, "bx") || starts(base, "blx") || starts(base, "tbb") || starts(base, "tbh") || (*base == 'b' && is_condition(base + 1)) || (starts(base, "bl") && is_condition(base + 2))) what = BRANCH;
	else if (starts(base, "nop") || (starts(base, "it") && strspn(base, "ite") == strlen(base))) what = FREE;

	/* how the block ends */
	kind = b->end;
	if (what == BRANCH || starts(base, "cb")) kind = starts(base, "cb") || is_condition(base + strlen(base) - 2) ? MAYBE : *base == 't' || (n && out[0] != 14) ? SOMEWHERE : JUMPS;
	else if (n && what != STORE && what != COMPARE && out[listed ? n - 1 : 0] == 15) kind = listed || (n > 1 && out[1] == 14) ? JUMPS : SOMEWHERE;
	b->end = kind;

	if ((what == BRANCH || what == FREE) && t->single) { b->waits--; t->single = 0; return; }	/* starts together with the one before */
	start = t->now;
#define WAIT(when) do { u32 x = when; if (x > start) start = x; } while (0)
	for (int k = 0; k < n_address; k++) if (address[k] < 15) WAIT(t->address[address[k]]);
	if (is_float) {
		b->waits += start - t->now; t->now = start;
		floats(w, b, t);
		start = t->now; end = start + words;
		if (back && n_address) { t->plain[address[0]] = end; t->shifted[address[0]] = end + 1; t->address[address[0]] = end + 2; }
		if ((starts(base, "vmov") || starts(base, "vmrs")) && w & 0x00100000) for (int k = 0; k < n; k++) { t->plain[out[k]] = end; t->shifted[out[k]] = end + 1; t->address[out[k]] = end + 2; }
		t->now = end; t->single = words == 1;
		return;
	}
	switch (what) {
	case LOAD: break;
	case STORE:
		for (int k = first + starts(base, "strex"); k < n; k++) if (t->plain[out[k]]) WAIT(t->plain[out[k]] - 1);
		if (starts(base, "strex")) later = 7;
		break;
	case MULTIPLY: for (int k = strlen(base) > 4 && base[3] == 'l' && base[4] == 'l' ? 2 : 1; k < n; k++) WAIT(t->shifted[out[k]]); break;
	case SHIFT: for (int k = parts > 1 || n > 1; k < n; k++) WAIT(t->shifted[out[k]]); break;
	default:
		if (starts(base, "dmb") || starts(base, "dsb")) { if (t->loaded) WAIT(t->loaded + 4); break; }
		for (int k = what != COMPARE && what != BRANCH && !starts(base, "cb") && (parts > 1 || starts(base, "mov") || starts(base, "mvn") || starts(base, "mr")) && !starts(base, "movt"); k < n; k++) WAIT(out[k] == bent_one && k == n - 1 ? t->shifted[out[k]] : t->plain[out[k]]);
	}
	b->waits += start - t->now + later;
	end = start + words + later;	/* the first cycle for the next instruction */
#define READY(r, x, y, z) do { t->plain[r] = x; t->shifted[r] = y; t->address[r] = z; } while (0)
	if (what == LOAD) {
		for (int k = first; k < n; k++) { u32 at = start + (n - first > 1 ? k - first : 0); READY(out[k], at + 2, at + 3, at + 3); }
		t->loaded = end;
	} else if (starts(base, "strex")) { READY(out[0], end, end + 1, end + 2); t->loaded = start + 7; }
	else if (what == MULTIPLY) for (int k = 0; k < (strlen(base) > 4 && base[4] == 'l' ? 2 : 1) && k < n; k++) READY(out[k], start + 2, start + 3, start + 4);
	else if (what != STORE && what != COMPARE && what != BRANCH && n && !starts(base, "cb") && !starts(base, "mcr")) READY(out[0], end, end + 1, end + 2);
	if (back && n_address) READY(address[0], end, end + 1, end + 2);
	t->now = end; t->single = words == 1 && !later && what != BRANCH;
}

static void look(const struct qemu_plugin_insn *i, int arm, struct block *b, struct wait *t)
{
	unsigned char d[4];
	u32 w, words = 0, one = 0;
	size_t n = qemu_plugin_insn_data(i, d, 4);
	char *text;

	if (n == 2) {
		w = d[1] << 8 | d[0];
		if ((w & 0xf600) == 0xb400) words = __builtin_popcount(w & 0x1ff);	/* push, pop */
		else if ((w & 0xf000) == 0xc000) words = __builtin_popcount(w & 0xff);
	} else if (arm) {
		memcpy(&w, d, 4);
		if ((w & 0x0fd0f0f0) == 0x0710f010) b->divides++;
		else if ((w & 0x0e000000) == 0x08000000) words = __builtin_popcount(w & 0xffff);
		else if ((w & 0x0e1000d0) == 0x000000d0) words = 2;
		else one = (w & 0x0e000e00) == 0x0c000a00;
	} else {
		w = (u32)d[1] << 24 | d[0] << 16 | d[3] << 8 | d[2];
		if ((w & 0xffd0f0f0) == 0xfb90f0f0) b->divides++;
		else if ((w & 0xfe400000) == 0xe8000000) words = __builtin_popcount(w & 0xffff);
		else if ((w & 0xfe400000) == 0xe8400000 && w & 0x01200000) words = 2;
		else one = (w & 0xfe000e00) == 0xec000a00;
	}
	if (one) words = (w & 0x0fe00000) == 0x0c400000 ? 1 /* two registers from or to the processor */ : (w & 0x01200000) == 0x01000000 ? (w >> 8 & 1) + 1 : w & 0xff;	/* the floating point registers: one, or several */
	if (words > 1) b->words += words - 1;
	text = qemu_plugin_insn_disas(i);
	if (text) integers(text, words > 1 ? words : 1, n == 4 && (w & 0x0c000e00) == 0x0c000a00 && (arm ? w >> 28 < 15 : w >> 28 == 14), w, b, t);
	g_free(text);
}

static void translate(struct qemu_plugin_tb *tb, void *none)
{
	size_t n = qemu_plugin_tb_n_insns(tb);
	struct block *b;
	struct wait t = { 0 };
	int arm = 0;

	qemu_plugin_register_vcpu_tb_exec_inline_per_vcpu(tb, QEMU_PLUGIN_INLINE_ADD_U64, total, n);
	if (switch_to) for (size_t k = 0; k < n; k++) {
		struct qemu_plugin_insn *i = qemu_plugin_tb_get_insn(tb, k);
		if (qemu_plugin_insn_vaddr(i) == switch_to) qemu_plugin_register_vcpu_insn_exec_cb(i, switched, QEMU_PLUGIN_CB_R_REGS, NULL);
	}
	if (!counting || n_blocks >= BLOCKS - 1) return;
	b = calloc(1, sizeof *b);	/* QEMU does not tell when it forgets a block, so this is not freed. It is little */
	for (size_t k = 0; k < n; k++) {	/* ARM or Thumb? Each long Thumb instruction has a second byte of at least e8, an ARM instruction hardly ever */
		struct qemu_plugin_insn *i = qemu_plugin_tb_get_insn(tb, k);
		unsigned char d[4] = { 0 };
		if (qemu_plugin_insn_data(i, d, 4) == 2 || qemu_plugin_insn_vaddr(i) & 2) { arm = 0; break; }
		if (d[1] < 0xe8) arm = 1;
	}
	b->number = n_blocks++; b->pc = b->after = qemu_plugin_tb_vaddr(tb); b->instructions = n;
	for (size_t k = 0; k < n; k++) b->after += qemu_plugin_insn_size(qemu_plugin_tb_get_insn(tb, k));
	b->fetches = (b->after + 7) / 8 - b->pc / 8;
	for (size_t k = 0; k < n; k++) {
		struct qemu_plugin_insn *i = qemu_plugin_tb_get_insn(tb, k);
		u64 host = (u64)qemu_plugin_insn_haddr(i), physical;
		u32 from, to;

		if (host && !origin_known && qemu_plugin_translate_vaddr(qemu_plugin_insn_vaddr(i), &physical)) { origin = host - physical; origin_known = 1; }
		if (host) {
			from = (host - origin) >> 5; to = (host - origin + qemu_plugin_insn_size(i) - 1) >> 5;
			if (!b->lines) { b->line = from; b->lines = to - from + 1; }
			else if (!b->lines2 && from >= b->line && from <= b->line + b->lines) { if (to >= b->line + b->lines) b->lines = to - b->line + 1; }
			else if (!b->lines2) { b->line2 = from; b->lines2 = to - from + 1; }
			else if (to >= b->line2 + b->lines2) b->lines2 = to - b->line2 + 1;
		}
		look(i, arm, b, &t);
		qemu_plugin_register_vcpu_mem_cb(i, touch, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, NULL);
	}
	qemu_plugin_register_vcpu_tb_exec_cb(tb, run, QEMU_PLUGIN_CB_R_REGS, b);
}

static void idle(unsigned v, void *none)
{
	cpus[v].worked += host_ns() - cpus[v].since; cpus[v].busy = 0;
	if (wanted != counting) qemu_plugin_reset(me, change, NULL);
}

static void resume(unsigned v, void *none) { cpus[v].since = host_ns(); cpus[v].busy = 1; }

static void begin(unsigned v, void *none)
{
	GArray *a = qemu_plugin_get_registers();

	for (guint k = 0; k < a->len; k++) {
		qemu_plugin_reg_descriptor *d = &g_array_index(a, qemu_plugin_reg_descriptor, k);
		int n = -1;
		if (d->name[0] == 'r') n = atoi(d->name + 1); else if (!strcmp(d->name, "pc")) n = 15;
		if (n >= 0 && n < 16 && v < CPUS && !registers[v][n]) registers[v][n] = d->handle;
	}
	g_array_free(a, TRUE);
	if (v < CPUS) { resume(v, NULL); cpus[v].random = v * 7919 + 1; }
}

/* Called while no processor runs and all translated code has been thrown away. */
static void change(void *none)
{
	counting = wanted;
	for (int v = 0; v < CPUS; v++) {
		struct cpu *c = &cpus[v];
		if (counting) {
			while (c->pieces) { struct piece *p = c->pieces; c->pieces = p->next; free(p); }
			free(c->table); c->mask = (1 << 16) - 1; c->filled = 0; c->table = calloc(c->mask + 1, sizeof *c->table);
			if (c->seen) munmap(c->seen, sizeof(struct seen) * BLOCKS);
			c->seen = mmap(0, sizeof(struct seen) * BLOCKS, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
			c->ns = 0; n_blocks = 0;
		}
		c->now = NULL; c->line = c->code_line = c->page = c->code_page = ~0; c->last = NULL; c->straight = c->ns; c->fetched = 0;
	}
	qemu_plugin_register_vcpu_init_cb(me, begin, NULL);
	qemu_plugin_register_vcpu_tb_trans_cb(me, translate, NULL);
	qemu_plugin_register_vcpu_idle_cb(me, idle, NULL);
	qemu_plugin_register_vcpu_resume_cb(me, resume, NULL);
}

/* Head: "cos" and the version of what costs how much (2: with `waits` of floating point, and vmov of two registers is one word; 3: all waits, `jumps` and prices as measured on the camera with cost_loops.c), number of threads, number of counts, the prices. Then the threads, then the counts. */
static int save(const char *path)
{
	FILE *f = fopen(path, "wb");
	u32 head[4] = { 0x33736f63, n_threads, 0, sizeof(struct count) };

	if (!f) return -1;
	for (int v = 0; v < CPUS; v++) for (struct piece *p = cpus[v].pieces; p; p = p->next) head[2] += p->used;
	fwrite(head, sizeof head, 1, f); fwrite(&price, sizeof price, 1, f);
	fwrite(threads, sizeof *threads, n_threads, f);
	for (int v = 0; v < CPUS; v++) for (struct piece *p = cpus[v].pieces; p; p = p->next) fwrite(p->c, sizeof *p->c, p->used, f);
	return fclose(f) ? -1 : (int)head[2];
}

static int until(int state)
{
	for (int k = 0; k < 2000; k++, usleep(10000)) if (counting == state) return 1;
	return 0;
}

static void answer(int s)
{
	char line[1024], *w, *more;
	ssize_t n = read(s, line, sizeof line - 1);
	u64 ns = 0;

	if (n <= 0) return;
	line[n] = 0; w = strtok_r(line, " \n", &more);
	if (!w) return;
	for (int v = 0; v < CPUS; v++) ns += cpus[v].ns;
	if (!strcmp(w, "start") && !counting) {
		price = usual; w = strtok_r(NULL, " \n", &more);
		switch_to = w ? strtoul(w, 0, 0) & ~1 : 0;
		if (switch_to) kernel = switch_to & 0xf0000000;
		while ((w = strtok_r(NULL, " \n", &more))) for (size_t k = 0; k < G_N_ELEMENTS(names); k++) {
			size_t l = strlen(names[k].name);
			if (!strncmp(w, names[k].name, l) && w[l] == '=') *(u32 *)((char *)&price + names[k].at) = strtoul(w + l + 1, 0, 0);
		}
		wanted = 1; dprintf(s, until(1) ? "counting\n" : "ERROR no processor changed over\n");
	} else if (!strcmp(w, "stop") && counting) {
		wanted = 0;
		if (!until(0)) dprintf(s, "ERROR no processor changed over\n");
		else if ((w = strtok_r(NULL, " \n", &more)) && (n = save(w)) >= 0) dprintf(s, "saved %zd counts, %llu ns\n", n, (unsigned long long)ns);
		else dprintf(s, "ERROR cannot write\n");
	} else if (!strcmp(w, "total")) dprintf(s, "%llu %llu\n", (unsigned long long)qemu_plugin_u64_sum(total), (unsigned long long)ns);
	else dprintf(s, "ERROR %s, it %s\n", w, counting ? "counts" : "does not count");
}

static void *serve(void *none)
{
	for (;;) { int s = accept(listener, NULL, NULL); if (s >= 0) { answer(s); close(s); } }
	return none;
}

static void *tell(void *none)
{
	char s[32];

	for (;; usleep(50000)) pwrite(out, s, sprintf(s, "%20llu\n", (unsigned long long)qemu_plugin_u64_sum(total)), 0);
	return none;
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int n, char **words)
{
	packed = mmap(0, sizeof *packed * PACKED, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	struct sockaddr_un a = { AF_UNIX };
	pthread_t t;

	if (n != 1 || strncmp(words[0], "out=", 4) || (out = open(words[0] + 4, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0) return -1;
	snprintf(a.sun_path, sizeof a.sun_path, "%s.ctl", words[0] + 4); unlink(a.sun_path);
	if ((listener = socket(AF_UNIX, SOCK_STREAM, 0)) < 0 || bind(listener, (void *)&a, sizeof a) || listen(listener, 4)) return -1;
	me = id; price = usual;
	threads = calloc(THREADS, sizeof *threads); n_threads = 1; strcpy(threads[0].name, "(not known)");
	total = qemu_plugin_scoreboard_u64(qemu_plugin_scoreboard_new(sizeof(u64)));
	if (getenv("COST_START")) { switch_to = strtoul(getenv("COST_START"), 0, 0) & ~1; kernel = switch_to & 0xf0000000; wanted = 1; }
	change(NULL);
	if (clock_gettime == dlsym(RTLD_DEFAULT, "clock_gettime")) { struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now); pace.machine = now.tv_sec * 1000000000ull + now.tv_nsec; pace.host = host_ns(); pthread_create(&t, NULL, keep_pace, NULL); }
	else fprintf(stderr, "cost.so: without LD_PRELOAD the machine's clock goes on as usual\n");
	return pthread_create(&t, NULL, tell, NULL) || pthread_create(&t, NULL, serve, NULL);
}
