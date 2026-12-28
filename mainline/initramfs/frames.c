/*
 * frames MS [d][m][s][o][n]: do the work that Sony's camera software does for every live view picture (picture.h), after a switch to mainline during live view, and report what the hardware did.
 *
 * d: load the front end's bank first, from the copy commands that Sony left in memory (3a1b68). m: load the sensor message for each picture. s: start the front end first (5c0904). o: Sony's order, which arms the start before the chain runs. n: leave out the engine that writes to memory.
 * Every write here was traced in Sony's code. It stops if the live view clocks are not on.
 */
static const unsigned int chain[2] = { 0x9391b100, 0x9391b1e0 };	/* Sony's copy commands for bank 0 and 1: size - 1, from, to, .., next | 1 */
static const unsigned int watched[] = { 0xfc0a2210, 0xfc080104, 0xfc088300, 0xfc0100f0, 0xfc0100f8, 0xfc0100fc, 0xf3000040, 0xf3000044, 0xf3000410, 0xf3002400, 0xf3002404, 0xf3020284, 0xf3020610, 0xf3020c00,
	0xf3030120, 0xf3030164, 0xf3040008, 0xf3120038, 0xf3120048, 0xf3402028, 0xfc0a2218, 0xf3881000, 0xf38812a0 };
#define WATCHED (sizeof(watched) / sizeof(watched[0]))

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

#include "picture.h"

int main(int argc, char **argv)
{
	const char *flags = argc > 2 ? argv[2] : "";
	unsigned int events_seen[EVENTS] = { 0 }, acks[UNITS] = { 0 }, last[WATCHED], changes[WATCHED] = { 0 }, high[WATCHED], ran = 0, begin, ms, lines = 0, v;
	struct cycle c;

	if (argc < 2 || (ms = strtoul(argv[1], 0, 10)) > 20000)
		return 1;
	need(0xf2a300b0, 0xf7ffffee);
	need(0xf2a30020, 0x0107030e);
	if (strchr(flags, 'd') && (!load_bank(0, 1) || !load_bank(1, 1))) {
		printf("STOP: Sony's copy commands are not in memory\n");
		return 1;
	}
	for (unsigned int i = 0; i < WATCHED; i++)
		last[i] = high[i] = rd(watched[i]);
	if (strchr(flags, 's')) {
		v = rd(FE_REQUEST) & ~0x110001u;
		wr(0xfc0100f4, 0);
		wr(FE_REQUEST, v);
		wr(FE_REQUEST, rd(FE_REQUEST) | 0x10000000);
		wr(0xfc01e018, 0x8000000);
		printf("  front end started, status %08x\n", rd(FE_STATUS));
	}
	cycle_begin(&c);
	c.sony_order = !!strchr(flags, 'o');
	c.no_writer = !!strchr(flags, 'n');
	begin = now_us();
	while (now_us() - begin < ms * 1000 || !cycle_rests(&c)) {
		int n = front_end_event(), step = cycle_step(&c, !!strchr(flags, 'm'));

		if (n >= 0 && events_seen[n]++ < 3 && lines++ < 30)
			printf("  %6u us event %d, status %08x, frame %08x\n", now_us() - begin, n, rd(FE_STATUS), rd(0xfc0100f0));
		if (step == SETUP && strchr(flags, 'd'))
			load_bank(c.bank, 0);
		v = unit_interrupts(&c);
		for (int i = 0; i < UNITS; i++)
			acks[i] += v >> i & 1;
		for (unsigned int i = 0; i < WATCHED; i++)
			if ((v = rd(watched[i])) != last[i]) {
				ran += watched[i] == START && v >> 16 & 1 && !(last[i] >> 16 & 1);
				changes[i]++;
				last[i] = v;
				if (v > high[i])
					high[i] = v;
			}
		if (now_us() - begin > ms * 1000 + 100000)
			break;
	}
	if (c.armed)
		disarm(&c);
	printf("  pictures prepared %u, STARTED %u, syncs %u, armed %u, messages %u, asked %u, busy %u, late %u, jammed %u\n", c.pictures, ran, c.count[SYNC], c.count[ARM], c.count[MESSAGE], c.count[REQUEST], c.busy, c.late, c.jammed);
	printf("  events:");
	for (int i = 0; i < EVENTS; i++)
		if (events_seen[i])
			printf(" %d x%u", i, events_seen[i]);
	printf(", unit interrupts:");
	for (int i = 0; i < UNITS; i++)
		if (acks[i])
			printf(" %08x/%x x%u", units[i].status, units[i].bit, acks[i]);
	printf("\n");
	for (unsigned int i = 0; i < WATCHED; i++)
		printf("  %08x: %u changes, now %08x, highest %08x\n", watched[i], changes[i], last[i], high[i]);
	return 0;
}
