/*
 * frames MS [c][2][d][k][o][s][t][g|G]: do the work that Sony's software does for every picture frame, after a switch to mainline during live view.
 *
 * It always acknowledges the front end's events (Sony's interrupt 136). c: ask the front end for the next frame, bank by bank (5c0724). 2: only at every second tick (25 pictures a second, 50 ticks).
 * d: load the bank first, from the copy commands that Sony left in memory (3a1b68). k: restart the line timer (interrupt 36).
 * o: acknowledge the two measuring units (interrupts 67 and 68). s: start the front end first (5c0904).
 * t: read and acknowledge the sync captures (interrupt 83, 186998), which shows whether the frame sync still runs. The fc0a3 counters (Sony's debug print calls them OPB sums and counts) read 0 in Sony's own live view too, so they prove nothing.
 * g: start each picture (56d732). At one tick Sony arms three writes that the hardware makes by itself at the next frame sync: fc0a2210 = 1 and a pulse on fc02a00c. 2 ms after they fired it disarms them and asks for the frame. G: also set the picture's timing again, as Sony does each time.
 * Every write here was traced in Sony's code with tools/live_call.py. It stops if the live view clocks are not on.
 */
#define EVENTS		14
#define FE_REQUEST	0xfc0100fc
#define FE_STATUS	0xfc0100f8
#define BANK_BITS	0x01110011	/* the bits that Sony's request replaces */

static const struct event { unsigned int status, bit, clear; } events[EVENTS] = {
	[0] = { 0xfc088904, 1, 0xfc088904 }, [8] = { 0xfc01f018, 0x4000000, 0xfc01f01c }, [9] = { 0xfc0a0014, 1, 0xfc0a0014 }, [10] = { 0xfc0a0020, 1, 0xfc0a0020 },
	[11] = { 0xfc080104, 0xffffffff, 0xfc080104 }, [12] = { 0xfc080110, 1, 0xfc080110 }, [13] = { 0xfc01f018, 0x80000000, 0xfc01f01c },
};
static const unsigned int chain[2] = { 0x9391b100, 0x9391b1e0 };	/* Sony's copy commands for bank 0 and 1: size - 1, from, to, .., next | 1 */
static const unsigned int watched[] = { 0xf3000040, 0xf3000044, 0xf3000410, 0xf3002400, 0xf3002404, 0xf3020284, 0xf3030120, 0xf3030164, 0xf3040008, 0xfc0100f0, 0xfc0100f8, 0xfc0100fc,
	0xfc080104, 0xfc0a2210, 0xfc01d000, 0xfc01d014, 0xfc01d018, 0xfc01d01c, 0xfc088300, 0xfc088904, 0xfc0a3900, 0xfc0a3a10 };
#define WATCHED (sizeof(watched) / sizeof(watched[0]))

/* The table at fc016fd0: address (fcxxxxxx as 01xxxxxx) and value of each write that the hardware makes at the frame sync. */
static const unsigned int start_table[][2] = { { 0xfc016ff0, 0x010a2210 }, { 0xfc016ff4, 1 }, { 0xfc016fe8, 0x0102a00c }, { 0xfc016fec, 0 }, { 0xfc016fe0, 0x0102a00c }, { 0xfc016fe4, 0xfc0 } };
/* Live view timing, mode 21, from Sony's 18ad98 run on the snapshot. Its writes to fc0a2620, fc0a2624 and fc0a2640 depend on the exposure and are left as they are. */
static const unsigned int timing[][2] = {
	{ 0xfc0a2224, 0x25d }, { 0xfc0a2238, 0x3ffe3ffe }, { 0xfc0a223c, 0x3ffe3ffe }, { 0xfc0a2240, 0 }, { 0xfc0a2244, 0x1f9025c }, { 0xfc0a2250, 0x3ffe3ffe }, { 0xfc0a2254, 0x3ffe3ffe },
	{ 0xfc0a2258, 0 }, { 0xfc0a225c, 0x1f9025c }, { 0xfc0a22c0, 0 },
}, timing2[][2] = {
	{ 0xfc0a2304, 0 }, { 0xfc0a230c, 0 }, { 0xfc0a2320, 0x267025c }, { 0xfc0a2324, 0x6590267 }, { 0xfc0a2338, 0x3fdc3ffe }, { 0xfc0a233c, 0x3fdc3ffe }, { 0xfc0a2340, 0 }, { 0xfc0a2344, 0x1f9025c },
	{ 0xfc0a2348, 0 }, { 0xfc0a234c, 0x1f9025c }, { 0xfc0a2350, 0 }, { 0xfc0a2354, 0x1f9025c }, { 0xfc0a2358, 0x3fdc3ffe }, { 0xfc0a235c, 0x3fdc3ffe }, { 0xfc0a2378, 0x1c }, { 0xfc0a237c, 0x1f70259 },
	{ 0xfc0a23bc, 0x25c0000 }, { 0xfc0a2c14, 1 }, { 0xfc0a2c1c, 0 }, { 0xfc0a2c20, 0x3ffe3ffe }, { 0xfc0a2c44, 0x3ffe3ffe }, { 0xfc0a2c4c, 0 },
};

#ifdef SIMULATE
#include "frames_sim.h"
#else
static char *pages[64];
static unsigned int page_at[64];

static volatile unsigned int *at(unsigned int addr)
{
	static int fd = -1;
	int i;

	for (i = 0; i < 64 && pages[i]; i++)
		if (page_at[i] == (addr & ~4095u))
			return (volatile unsigned int *)(pages[i] + (addr & 4092));
	if (fd < 0)
		fd = open("/dev/mem", O_RDWR | O_SYNC, 0);
	if (i == 64 || (pages[i] = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, addr & ~4095u)) == MAP_FAILED) {
		printf("cannot map %08x\n", addr);
		exit(1);
	}
	page_at[i] = addr & ~4095u;
	return (volatile unsigned int *)(pages[i] + (addr & 4092));
}

static unsigned int rd(unsigned int addr) { return *at(addr); }
static void wr(unsigned int addr, unsigned int v) { *at(addr) = v; }

static unsigned int now_us(void)
{
	struct timeval t;

	gettimeofday(&t, 0);
	return t.tv_sec * 1000000u + t.tv_usec;
}
#endif

static void need(unsigned int addr, unsigned int value)
{
	if (rd(addr) != value) {
		printf("STOP: %08x reads %08x, not %08x\n", addr, rd(addr), value);
		exit(1);
	}
}

/* Check the whole chain before the first word is written. */
static int load_bank(int bank, int check)
{
	static const unsigned int to[2][4] = { { 0xfc09a400, 0xfc010100, 0xfc010140, 0xfc010490 }, { 0xfc09a400, 0xfc010f00, 0xfc010f40, 0xfc011290 } };
	static const unsigned int size[4] = { 0x500, 0x40, 0x350, 0xa70 };
	unsigned int c = chain[bank];

	for (int i = 0; i < 4; i++, c += 32) {
		unsigned int from = rd(c + 4), next = rd(c + 20);

		if (rd(c) != size[i] - 1 || rd(c + 8) != to[bank][i] || (from >> 20 != 0x937 && from >> 20 != 0x939) || from & 3 || next != (i < 3 ? (c + 32) | 1 : 0))
			return 0;
		for (unsigned int o = 0; !check && o < size[i]; o += 4)
			wr(to[bank][i] + o, rd(from + o));
	}
	return 1;
}

#define SET(list) for (unsigned int i = 0; i < sizeof(list) / sizeof(list[0]); i++) wr(list[i][0], list[i][1])
static void arm(int again)
{
	if (again)
		SET(timing);
	SET(start_table);
	wr(0xfc080104, 0x10);
	wr(0xfc080108, rd(0xfc080108) | 0x10);
	if (again)
		SET(timing2);
}

static void disarm(void)
{
	wr(0xfc080108, rd(0xfc080108) & ~0x10u);
	for (unsigned int i = 0; i < 6; i++)
		wr(start_table[i][0], 0);
}

static void restart_timer(unsigned int status)
{
	static int second;	/* Sony sets the two positions in turn, 98f was next at the switch */

	wr(0xf3000048, status);
	wr(0xf3000010, status >> 24);
	if (status & 0x8000000) {
		wr(0xf3002000, 0x10);
		wr(0xf3002000, 0x10000);
		wr(0xf3002000, 0x100000);
	}
	wr(0xf3000014, status >> 24);
	if (status & 0x4000000) {
		wr(0xf3000010, 8);
		wr(0xf3000024, second ? 0x3298f : 0x98f);
		second ^= 1;
		wr(0xf3000014, 8);
	}
}

int main(int argc, char **argv)
{
	const char *flags = argc > 2 ? argv[2] : "";
	int commit = !!strchr(flags, 'c'), load = !!strchr(flags, 'd'), kick = !!strchr(flags, 'k'), other = !!strchr(flags, 'o'), half = !!strchr(flags, '2'), sync = !!strchr(flags, 't'), again = !!strchr(flags, 'G'), start = again || strchr(flags, 'g'), bank = 0, lines = 0;
	unsigned int count[EVENTS] = { 0 }, last[WATCHED], changes[WATCHED] = { 0 }, high[WATCHED], asked = 0, started = 0, due = 0, ask = 0, busy = 0, kicks[2] = { 0 }, acks[2] = { 0 }, syncs[8] = { 0 }, first[8], latest[8], begin, ms;

	if (argc < 2 || (ms = strtoul(argv[1], 0, 10)) > 20000)
		return 1;
	need(0xf2a300b0, 0xf7ffffee);
	need(0xf2a30020, 0x0107030e);
	if (load && (!load_bank(0, 1) || !load_bank(1, 1))) {
		printf("STOP: Sony's copy commands are not in memory\n");
		return 1;
	}
	for (unsigned int i = 0; i < WATCHED; i++)
		last[i] = high[i] = rd(watched[i]);
	if (strchr(flags, 's')) {
		unsigned int v = rd(FE_REQUEST) & ~0x110001u;

		wr(0xfc0100f4, 0);
		wr(FE_REQUEST, v);
		wr(FE_REQUEST, rd(FE_REQUEST) | 0x10000000);
		wr(0xfc01e018, 0x8000000);
		printf("  front end started, status %08x\n", rd(FE_STATUS));
	}
	bank = rd(FE_REQUEST) >> 4 & 1;	/* the last one asked for: a request still waiting is repeated, otherwise it is the other bank's turn */
	if (!(rd(FE_REQUEST) & 1))
		bank ^= 1;
	begin = now_us();
	while (now_us() - begin < ms * 1000) {
		unsigned int n = rd(0xfc01ff00), v;

		if (n < EVENTS && events[n].status && (v = rd(events[n].status) & events[n].bit)) {
			wr(events[n].clear, v);
			if (count[n]++ < 6 && lines++ < 40)
				printf("  %6u us event %u, status %08x, frame %08x\n", now_us() - begin, n, rd(FE_STATUS), rd(0xfc0100f0));
			wr(0xfc01ff00, 1);
			if (n == 12 && start && count[12] & 1) {
				arm(again);
				started++;
			} else if (start && started && (n == 12 || n == 11) && !due)
				due = now_us() | 1;
			if (n == 12 && commit && !start && (!half || count[12] & 1))
				ask = 1;
		}
		if (due && now_us() - due > 2000) {	/* as late after the tick as in the recording of Sony's live view */
			disarm();
			due = 0;
			ask = commit;
		}
		if (ask) {
			ask = 0;
			if (rd(FE_STATUS) & 0x10u << bank)
				busy++;
			else {
				if (load)
					load_bank(bank, 0);
				wr(FE_REQUEST, (rd(FE_REQUEST) & ~BANK_BITS) | bank << 4 | 1);
				asked++;
				bank ^= 1;
			}
		}
		v = rd(0xf3000048) & 0xc000000;
		if (kick && v) {
			kicks[0] += !!(v & 0x4000000);
			kicks[1] += !!(v & 0x8000000);
			restart_timer(v);
		}
		for (int i = 0; other && i < 2; i++)
			if ((v = rd(0xf3030104 + i * 0x40))) {
				wr(0xf3030104 + i * 0x40, v);
				acks[i]++;
			}
		v = sync ? rd(0xf3c30004) & 0xf0 : 0;
		for (int i = 4; i < 8; i++)
			if (v >> i & 1) {
				wr(0xf3c30008, 1u << i);
				latest[i] = rd(0xf3c30020 + 4 * i);
				if (syncs[i]++ == 1)	/* the first one was left over from Sony */
					first[i] = latest[i];
			}
		for (unsigned int i = 0; i < WATCHED; i++)
			if ((v = rd(watched[i])) != last[i]) {
				changes[i]++;
				last[i] = v;
				if (v > high[i])
					high[i] = v;
			}
	}
	printf("  events:");
	for (int i = 0; i < EVENTS; i++)
		if (count[i])
			printf(" %d x%u", i, count[i]);
	if (start)
		disarm();
	printf(", started %u, asked %u times, busy %u, timer restarts %u and %u, measuring %u and %u\n", started, asked, busy, kicks[0], kicks[1], acks[0], acks[1]);
	for (int i = 4; i < 8; i++)
		if (syncs[i] > 2)
			printf("  sync %d: %u times, the last %u in %u us\n", i, syncs[i], syncs[i] - 2, (latest[i] - first[i]) >> 1);
		else if (sync)
			printf("  sync %d: %u times\n", i, syncs[i]);
	for (unsigned int i = 0; i < WATCHED; i++)
		printf("  %08x: %u changes, now %08x, highest %08x\n", watched[i], changes[i], last[i], high[i]);
	return 0;
}
