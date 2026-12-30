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
 * Not modelled: who writes takes the line from the other cores, cache maintenance, the graphics chip's share of the memory, waiting for the result of a multiplication.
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

enum { CPUS = 8, THREADS = 1 << 15, BLOCKS = 1 << 22, L2_SETS = 1024, L2_WAYS = 16, L1_LINES = 1024, WALKS = 128, AHEAD = 1u << 31, LINE = ~AHEAD };
typedef uint32_t u32;
typedef uint64_t u64;

/* What one costs in ns: an instruction, or each word of those that move several; a line from the second cache, from memory, and one that was fetched ahead; writing to a line that is not in the first cache (the write buffer hides most of it, and all of it if line follows line); a page that the TLB does not know; a division that the A5 has to do in software.
 * Measured on the camera: instruction, near, far with walk, ahead (mainline/initramfs/speed.c), and that writing line after line costs nothing more. Guessed: store_near, store_far, walk alone, divide. */
static struct { u32 instruction, near, far, store_near, store_far, ahead, walk, divide, clock; } price, usual = { 2, 43, 185, 20, 100, 53, 30, 80, 1 };
static const struct { const char *name; size_t at; } names[] = {
#define P(x) { #x, offsetof(typeof(price), x) }
	P(instruction), P(near), P(far), P(store_near), P(store_far), P(ahead), P(walk), P(divide), P(clock)
};

struct count { u32 thread, pc; unsigned short instructions, words, divides, waits; u64 runs; u32 code_near, code_far, near, far, store_near, store_far, ahead, walks, stream, none2; };	/* one piece of code in one thread. cost.py reads it */
struct thread { u32 tid, tgid; char name[16]; };
struct block { u32 number, line, line2, pc; unsigned short lines, lines2, instructions, words, divides, waits; };	/* words: those that the instructions move beyond one each */
struct seen { struct count *count; u32 thread; };
struct piece { struct piece *next; u32 used; struct count c[1 << 14]; };

static struct cpu {
	struct count *now;
	u64 ns, random;
	u32 thread, line, code_line, page, written;
	int busy;
	u64 since, worked;	/* host time of this processor's last start, and how long it has run */
	struct seen *seen;	/* by the number of the block */
	struct count **table; u32 mask, filled;
	struct piece *pieces;
	u32 data[L1_LINES], code[L1_LINES], walk[WALKS], space;
} __attribute__((aligned(64))) cpus[CPUS];

static qemu_plugin_id_t me;
static qemu_plugin_u64 total;
static int out, listener;
static atomic_int wanted, counting;	/* 1 = count. A processor that sees a difference changes over */
static u32 switch_to, l2[L2_SETS][L2_WAYS], origin_known;
static unsigned char l2_next[L2_SETS];
static u64 origin;	/* host address of physical address 0 */
static struct qemu_plugin_register *registers[CPUS][16];
static struct thread *threads;
static atomic_uint n_threads, n_blocks;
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
		for (int depth = 0; depth < 40 && at >= 0xc0000000 && !(at & 31) && at != before; depth++) {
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
	if (threads[k].tgid != threads[c->thread].tgid) c->page = ~0;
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

static int first(struct cpu *c, u32 *cache, int ways, u32 line)
{
	u32 *s = cache + line % (L1_LINES / ways) * ways;

	for (int w = 0; w < ways; w++) if (s[w] == line) return 1;
	c->random = c->random * 6364136223846793005ull + 1442695040888963407ull;
	s[(c->random >> 40) % ways] = line;
	return 0;
}

static inline void fetch(struct cpu *c, struct count *n, u32 line)
{
	if (line == c->code_line) return;
	c->code_line = line;
	if (first(c, c->code, 2, line)) return;
	switch (below(line, 0)) {
	case 0: n->code_near++; c->ns += price.near; break;
	case 1: n->ahead++; c->ns += price.ahead; break;
	default: n->code_far++; c->ns += price.far;
	}
}

static void run(unsigned v, void *data)
{
	const struct block *b = data;
	struct cpu *c = &cpus[v];
	struct seen *s = &c->seen[b->number];
	struct count *n = s->count;

	if (!n || s->thread != c->thread) {
		/* The same code lies at different addresses in different processes, and QEMU translates it only once. */
		u32 pc = b->pc >= 0xc0000000 ? b->pc : (reg(v, 15) & ~0xfffu) | (b->pc & 0xfff);
		n = s->count = new_count(c, c->thread, pc, b); s->thread = c->thread;
	}
	c->now = n;
	n->runs++;
	c->ns += (b->instructions + b->words + b->waits) * price.instruction + b->divides * price.divide;
	for (u32 k = 0; k < b->lines; k++) fetch(c, n, b->line + k);
	for (u32 k = 0; k < b->lines2; k++) fetch(c, n, b->line2 + k);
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
	if (address >> 12 != c->page) {
		u32 page = c->page = address >> 12, key = page ^ (address < 0xc0000000 ? c->space << 20 : 0), *w = &c->walk[page % (WALKS / 2) * 2];
		if (w[0] != key) {
			if (w[1] != key) { n->walks++; c->ns += price.walk; }
			w[1] = w[0]; w[0] = key;
		}
	}
	if (first(c, c->data, 4, line)) return;
	if (store) {
		int next = line - c->written < 3;	/* one line after the other, as memset does it */
		int r = below(line, 1);
		c->written = line;
		if (next) n->stream++; else if (!r) { n->store_near++; c->ns += price.store_near; } else { n->store_far++; c->ns += price.store_far; }
	} else switch (below(line, 0)) {
	case 0: n->near++; c->ns += price.near; break;
	case 1: n->ahead++; c->ns += price.ahead; break;
	default: n->far++; c->ns += price.far;
	}
}

/* What an instruction does besides one step: a division, or moving more than one word */
/*
 * Floating point: the A5 starts one instruction each cycle, but a result cannot be used at once. How long that takes is from GCC's description of the A5 (gcc/config/arm/cortex-a5.md), ARM's
 * manual of the unit does not say it. What an instruction waits for is worked out within a block only, so a loop that needs the results of its round before seems too cheap.
 */
struct wait { u32 now, reg[64], flags, multiply, divide; };	/* the cycle from which on something can be used */

static void floats(u32 w, struct block *b, struct wait *t)
{
	int twice = w >> 8 & 1, op = w >> 20 & 11, op2 = w >> 16 & 15, op3 = w >> 6 & 3, d, n, m, use_d = 0, use_n = 1, use_m = 1, set = 1, late = 4, wide_d = twice, wide_m = twice;
	u32 start = t->now;

#define REG(v, x, wide) ((wide) ? ((w >> (x) & 1) << 4 | (w >> (v) & 15)) * 2 & 63 : (w >> (v) & 15) << 1 | (w >> (x) & 1))
#define NEED(r, wide) do { if (t->reg[r] > start) start = t->reg[r]; if ((wide) && t->reg[((r) + 1) & 63] > start) start = t->reg[((r) + 1) & 63]; } while (0)
	if ((w & 0x0f000e10) == 0x0e000a00) {	/* calculates */
		switch (op) {
		case 0: case 1: case 9: case 10: use_d = 1; late = twice ? 11 : 8; if (t->multiply > start) start = t->multiply; break;	/* multiply and add */
		case 2: late = twice ? 7 : 4; if (t->multiply > start) start = t->multiply; break;
		case 3: break;
		case 8: late = twice ? 29 : 14; if (t->divide > start) start = t->divide; break;
		default:
			use_n = 0;
			if (!(op3 & 1)) { use_m = 0; late = 3; }	/* a constant */
			else if (op2 == 1 && op3 == 3) { late = twice ? 29 : 14; if (t->divide > start) start = t->divide; }	/* root */
			else if (op2 == 4 || op2 == 5) { set = 0; use_d = 1; use_m = op2 == 4; }	/* compares */
			else if (op2 == 7) wide_d = !twice;	/* between single and double */
			else if (op2 == 8) wide_m = 0;	/* from an integer */
			else if (op2 >= 12) wide_d = 0;	/* to an integer */
		}
		d = REG(12, 22, wide_d); n = REG(16, 7, twice); m = REG(0, 5, wide_m);
		if (use_n) NEED(n, twice);
		if (use_m) NEED(m, wide_m);
		if (use_d) NEED(d, wide_d);
		if (set) { t->reg[d] = start + late; if (wide_d) t->reg[d + 1] = start + late; }
		else t->flags = start + late;
		if (late == 14 || late == 29) t->divide = start + late;
		if (twice && (op < 3 || op == 9 || op == 10)) t->multiply = start + 4;	/* no other multiplication in the middle of a double one */
	} else if ((w & 0x0f000f10) == 0x0e000a10) {	/* one register from or to the processor */
		n = REG(16, 7, 0);
		if ((w & 0x00f00000) == 0x00f00000) { if (t->flags > start) start = t->flags; }	/* the flags of a comparison */
		else if (w & 0x00100000) NEED(n, 0);
		else if (!(w & 0x00e00000)) t->reg[n] = start + 4;
	} else if ((w & 0x0fe00000) == 0x0c400000) {	/* two registers from or to the processor */
		m = REG(0, 5, twice);
		if (w & 0x00100000) NEED(m, 1); else t->reg[m] = t->reg[(m + 1) & 63] = start + 4;
	} else if ((w & 0x0f200e00) == 0x0d000a00) {	/* loads or stores one */
		d = REG(12, 22, twice);
		if (w & 0x00100000) { t->reg[d] = start + 2 + twice; if (twice) t->reg[d + 1] = start + 3; }
		else NEED(d, twice);
	}
	b->waits += start - t->now;
	t->now = start;
}

static void look(const struct qemu_plugin_insn *i, int arm, struct block *b, struct wait *t)
{
	unsigned char d[4];
	u32 w, words = 0, one = 0;
	size_t n = qemu_plugin_insn_data(i, d, 4);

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
	if (n == 4 && (w & 0x0c000e00) == 0x0c000a00 && (arm ? w >> 28 < 15 : w >> 28 == 14)) floats(w, b, t);
	t->now += words > 1 ? words : 1;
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
	b->number = n_blocks++; b->pc = qemu_plugin_tb_vaddr(tb); b->instructions = n;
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
		c->now = NULL; c->line = c->code_line = c->page = ~0;
	}
	qemu_plugin_register_vcpu_init_cb(me, begin, NULL);
	qemu_plugin_register_vcpu_tb_trans_cb(me, translate, NULL);
	qemu_plugin_register_vcpu_idle_cb(me, idle, NULL);
	qemu_plugin_register_vcpu_resume_cb(me, resume, NULL);
}

/* Head: "cos" and the version of what costs how much (2: with `waits`, and vmov of two registers is one word), number of threads, number of counts, the prices. Then the threads, then the counts. */
static int save(const char *path)
{
	FILE *f = fopen(path, "wb");
	u32 head[4] = { 0x32736f63, n_threads, 0, sizeof(struct count) };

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
	struct sockaddr_un a = { AF_UNIX };
	pthread_t t;

	if (n != 1 || strncmp(words[0], "out=", 4) || (out = open(words[0] + 4, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0) return -1;
	snprintf(a.sun_path, sizeof a.sun_path, "%s.ctl", words[0] + 4); unlink(a.sun_path);
	if ((listener = socket(AF_UNIX, SOCK_STREAM, 0)) < 0 || bind(listener, (void *)&a, sizeof a) || listen(listener, 4)) return -1;
	me = id; price = usual;
	threads = calloc(THREADS, sizeof *threads); n_threads = 1; strcpy(threads[0].name, "(not known)");
	total = qemu_plugin_scoreboard_u64(qemu_plugin_scoreboard_new(sizeof(u64)));
	if (getenv("COST_START")) { switch_to = strtoul(getenv("COST_START"), 0, 0) & ~1; wanted = 1; }
	change(NULL);
	if (clock_gettime == dlsym(RTLD_DEFAULT, "clock_gettime")) { struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now); pace.machine = now.tv_sec * 1000000000ull + now.tv_nsec; pace.host = host_ns(); pthread_create(&t, NULL, keep_pace, NULL); }
	else fprintf(stderr, "cost.so: without LD_PRELOAD the machine's clock goes on as usual\n");
	return pthread_create(&t, NULL, tell, NULL) || pthread_create(&t, NULL, serve, NULL);
}
