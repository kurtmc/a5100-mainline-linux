/*
 * What Sony's camera software does for each live view picture, driven by polling. Shared by frames.c and the check in the loader module. The includer has rd() and wr().
 *
 * The sensor link gives a sync every 20 ms, a picture is two of them long. Bit 0 of HALF tells which half it is. Times in ms after the sync, as recorded in Sony's live view (build/live/take6):
 *   both:    0.1 set the timers of the sync unit. Two of them, at 2.5, do not interrupt the processor, so they drive other hardware. Then the writes of the jobs that Sony's sync interrupt starts
 *   half 0:  0.03 link bits, 1.8 arm the start, 2.5 set up the capture chain and start the engine that writes the picture to memory, 16 start the chain and the generator that drives the sensor, and load the sensor message
 *   half 1:  (the start fires by itself) 0.03 link bits, 0.65 start the phase data if phase detect autofocus is on, 2.4 disarm, then copy the settings into the front end's bank and ask it for the picture. The front end begins to take it at 8.9 and reports it at 12.3
 * The settings must be copied for every picture. Without that the front end reports event 10 at 8.5 and takes nothing, and the next start jams (measured in take10).
 * The start only runs if the chain waits for it. A start that fires without a chain jams the start for good: START reads 1 until the camera restarts (measured in take6 and take9).
 * So the start is armed after the chain was started, unless Sony's order is asked for, and a start that somebody else left armed without a chain is disarmed. Every write was traced in Sony's code with tools/live_call.py and tools/live_chain.py.
 */
#include "bend.h"
#include "chain.h"
#include "white.h"

#define FE_REQUEST	0xfc0100fc	/* bit 0: asked, bit 4: with the settings of this bank */
#define FE_FRAME	0xfc0100f0	/* the name of the last picture: the first word of its settings */
#define FE_STATUS	0xfc0100f8
#define BANK_BITS	0x01110011	/* the bits that Sony's request replaces */
#define HALF		0xf3402028
#define START		0xfc0a2210	/* bit 0: a start waits, bit 16: the picture runs */
#define CAPTURE		0xf3000410	/* first and last unit of the chain. Bit 0: waits for a start, bit 16: takes a picture */
#define OUTPUT		0xf3020610
#define SETUP_DONE	0xf3002400	/* bit 0: the chain and the writer are set up for a picture that did not come yet */
#define FRAME_FIRST	0x537afa00	/* Sony names pictures by the address of their entry in a ring of 16 */
#define FRAME_LAST	0x537b01f8
#define FRAME_SIZE	0x88
#define MESSAGE_ON	0xfc088300	/* the loaded sensor message goes out at the next start. Sony's software writes 1 and 0, the hardware does not change it */
#define SET(list) for (unsigned int i = 0; i < sizeof(list) / sizeof(list[0]); i++) wr(list[i][0], list[i][1])

/* The table at fc016fd0: address (fcxxxxxx as 01xxxxxx) and value of each write that the hardware makes at the frame sync. */
static const unsigned int start_table[][2] = { { 0xfc016ff0, 0x010a2210 }, { 0xfc016ff4, 1 }, { 0xfc016fe8, 0x0102a00c }, { 0xfc016fec, 0 }, { 0xfc016fe0, 0x0102a00c }, { 0xfc016fe4, 0xfc0 } };

/* The third message of Sony's live view mode setup (190e68), sent by the hardware at the next frame sync. One byte per register from fc088340. */
static const unsigned int message_head[][2] = { { 0xfc088800, 0 }, { 0xfc088808, 1 }, { 0xfc088304, 0 }, { 0xfc088308, 2 }, { MESSAGE_ON, 1 }, { 0xfc08830c, 0 } };
static const unsigned char message[] = {
	0x81, 0x04, 0x81, 0x00, 0x9c, 0x08, 0x81, 0x07, 0x81, 0x01, 0x2a, 0x00, 0x00, 0x00, 0x00, 0x81,
	0x04, 0x81, 0x00, 0x85, 0x44, 0x81, 0x04, 0x81, 0x00, 0x8d, 0x30, 0x81, 0x04, 0x81, 0x00, 0xa1,
	0x40, 0x00,
};

/* Light time and gain for the sensor's next picture, in its registers 5 to 16. Sony's software sends them in the first message of the setup (190e68), at once and just before the third one, whose register 0xfc088800 is 0. */
static void sensor_light(unsigned int shutter, unsigned int gain)
{
	const unsigned char head[] = { 0x81, 0x0f, 0x81, 0x00, 0x05, shutter, shutter >> 8, 1, 0 };

	wr(0xfc08830c, 0);
	wr(0xfc088800, 2);
	wr(0xfc088808, 1);
	wr(0xfc088304, 0);
	wr(0xfc088308, 2);
	wr(MESSAGE_ON, 1);
	wr(0xfc08830c, 0);
	for (unsigned int i = 0; i < 9; i++)
		wr(0xfc088340 + 4 * i, head[i]);
	for (unsigned int i = 0; i < 8; i++)
		wr(0xfc088364 + 4 * i, i & 1 ? gain >> 8 : gain & 255);
	wr(0xfc088904, 1);
	for (unsigned int i = 0; i < 3; i++)
		wr(0xfc088808, i != 1);
}

/* The front end's events (interrupt 136): fc01ff00 names the one that waits. */
#define EVENTS		14
static const struct event { unsigned int status, bit, clear; } events[EVENTS] = {
	[0] = { 0xfc088904, 1, 0xfc088904 }, [8] = { 0xfc01f018, 0x4000000, 0xfc01f01c }, [9] = { 0xfc0a0014, 0xffffffff, 0xfc0a0014 }, [10] = { 0xfc0a0020, 0xffffffff, 0xfc0a0020 },
	[11] = { 0xfc080104, 0xffffffff, 0xfc080104 }, [12] = { 0xfc080110, 1, 0xfc080110 }, [13] = { 0xfc01f018, 0x80000000, 0xfc01f01c },
};

/* Sony's copy commands for the settings of bank 0 and 1, four each: size - 1, from, to, .., next | 1. Its DMA controller runs them for every picture (3a1b68), here the processor does. */
static const unsigned int bank_copy[2] = { 0x9391b100, 0x9391b1e0 };
static const unsigned int bank_to[2][4] = { { 0xfc09a400, 0xfc010100, 0xfc010140, 0xfc010490 }, { 0xfc09a400, 0xfc010f00, 0xfc010f40, 0xfc011290 } };
static const unsigned int bank_size[4] = { 0x500, 0x40, 0x350, 0xa70 };

/* True if the commands are in memory and read only from the two places that the loader maps. */
static int bank_ready(int bank)
{
	for (unsigned int i = 0, c = bank_copy[bank]; i < 4; i++, c += 32) {
		unsigned int from = rd(c + 4);

		if (rd(c) != bank_size[i] - 1 || rd(c + 8) != bank_to[bank][i] || rd(c + 20) != (i < 3 ? (c + 32) | 1 : 0) || from & 3 ||
		    !((from >= 0x937ae000 && from + bank_size[i] <= 0x937b0000) || (from >= 0x9391b000 && from + bank_size[i] <= 0x9391e000)))
			return 0;
	}
	return 1;
}

static void bank_load(int bank)
{
	unsigned int last = rd(FE_FRAME), name = last >= FRAME_FIRST && last < FRAME_LAST ? last + FRAME_SIZE : FRAME_FIRST;

	for (unsigned int i = 0; i < 4; i++) {
		unsigned int from = rd(bank_copy[bank] + 32 * i + 4);

		for (unsigned int o = 0; o < bank_size[i]; o += 4)
			wr(bank_to[bank][i] + o, i == 1 && !o ? name : rd(from + o));
	}
}

/* Returns the number of the event that was acknowledged, or -1. */
static int front_end_event(void)
{
	unsigned int n = rd(0xfc01ff00), v;

	if (n >= EVENTS || !events[n].status || !(v = rd(events[n].status) & events[n].bit))
		return -1;
	wr(events[n].clear, v);
	wr(0xfc01ff00, 1);
	if (n == 8) {	/* the picture is complete, 5c0804 */
		wr(0xfc0100f4, 0);
		if (!(rd(FE_STATUS) & 0x30))	/* no bank is in use */
			wr(FE_REQUEST, rd(FE_REQUEST) & ~1u);
	}
	return n;
}

/* The interrupts of the capture chain, with the writes that Sony's handlers make for each bit. */
#define UNITS		11
#define SMALL_DONE	9	/* a small colour picture (convert.h) */
#define WRITER_DONE	10
static const struct unit { unsigned int status, bit, writes, write[6][2]; } units[UNITS] = {
	{ 0xf3000048, 0x4000000, 6, { { 0xf3000048, 0x4000000 }, { 0xf3000010, 4 }, { 0xf3000014, 4 }, { 0xf3000010, 8 }, { 0xf3000024, 0x98f }, { 0xf3000014, 8 } } },		/* 36 */
	{ 0xf3000048, 0x8000000, 6, { { 0xf3000048, 0x8000000 }, { 0xf3000010, 8 }, { 0xf3002000, 0x10 }, { 0xf3002000, 0x10000 }, { 0xf3002000, 0x100000 }, { 0xf3000014, 8 } } },
	{ 0xf302042c, 0x2000000, 5, { { 0xf302042c, 0x2003f00 }, { 0xf3020008, 0x1111 }, { 0xf3020000, 0xffff }, { 0xf3020410, 2 }, { 0xf3020414, 2 } } },			/* 72 */
	{ 0xf302042c, 0x1000000, 4, { { 0xf302042c, 0x100003f }, { 0xf3020410, 1 }, { 0xf3020414, 1 }, { 0xf302041c, 0 } } },
	{ 0xf302042c, 1, 6, { { 0xf302042c, 0x3000301 }, { 0xf3020008, 0x111 }, { 0xf3020000, 0xfff }, { 0xf3020410, 3 }, { 0xf3020414, 3 }, { 0xf302041c, 0 } } },
	{ 0xf3030104, 1, 1, { { 0xf3030104, 1 } } }, { 0xf3030104, 2, 1, { { 0xf3030104, 2 } } },										/* 67 */
	{ 0xf3030144, 1, 1, { { 0xf3030144, 1 } } }, { 0xf3030144, 2, 2, { { 0xf3030144, 2 }, { 0xf30313f4, 0 } } },								/* 68 */
	[SMALL_DONE] = { 0xf3040004, 2, 1, { { 0xf3040004, 2 } } },																/* 73 */
	[WRITER_DONE] = { 0xf3881000, 0xf0, 2, { { 0xf3881000, 0xf0 }, { 0xf3880034, 1 } } },											/* 40 */
};

/* What Sony sets at every sync (interrupt 83, 186998), the same in both halves. A timer has a time (the sync's plus these ticks of 2 MHz) and one bit for each output, bit 0 is interrupt 84. */
static const unsigned int sync_unit[][2] = { { 0xf3c08280, 9 }, { 0xf3c08284, 0xffe }, { 0xf3c0828c, 0xffff }, { 0xf3c08288, 0xffff } };
#define TIMERS		5
static const struct timer { unsigned int at, ticks, outputs; } timers[TIMERS] = {
	{ 0xf3c30118, 5000, 1 }, { 0xf3c30120, 5000, 0x20 }, { 0xf3c30128, 5002, 0x400 }, { 0xf3c30138, 17000, 1 }, { 0xf3c30110, 14000, 1 },
};

static void set_timers(unsigned int sync_at)
{
	SET(sync_unit);
	for (int i = 0; i < TIMERS; i++) {
		wr(timers[i].at + 4, sync_at + timers[i].ticks);
		wr(timers[i].at, timers[i].outputs);
	}
}

/* Interrupt 84, 1869c8: acknowledge the timers that ran out and switch them off. */
static void timers_done(unsigned int sync_at)
{
	unsigned int v = rd(0xf3c300f4);

	if (!v)
		return;
	wr(0xf3c300fc, v);
	for (int i = 0; i < TIMERS; i++)
		if (v >> (timers[i].at - 0xf3c30110) / 8 & 1) {
			wr(timers[i].at + 4, sync_at + timers[i].ticks);
			wr(timers[i].at, 0);
		}
}

/* What the jobs behind the same interrupt write, in Sony's order: 256e3c, 263758, 291b34 and 254018, the same in both halves. They end about 2 ms after the sync. mask: the bits that Sony's code replaces. ALL is a register that it never reads. */
#define ALL		0xffffffff
static const unsigned short tone_curve[96] = {	/* from 0xf3015300 */
	0xf, 0x1e, 0x2f, 0x43, 0x54, 0x65, 0x76, 0x86, 0x94, 0xa3, 0xb2, 0xc2, 0xce, 0xdd, 0xea, 0xf5,
	0x100, 0x10b, 0x116, 0x123, 0x130, 0x13d, 0x147, 0x152, 0x15c, 0x167, 0x172, 0x180, 0x189, 0x192, 0x19b, 0x1a5,
	0x1b8, 0x1cb, 0x1da, 0x1e7, 0x1f4, 0x203, 0x210, 0x21c, 0x227, 0x234, 0x23f, 0x24a, 0x255, 0x261, 0x26c, 0x276,
	0x28a, 0x29c, 0x2ad, 0x2bc, 0x2cb, 0x2da, 0x2e7, 0x2f3, 0x2ff, 0x309, 0x313, 0x31c, 0x325, 0x32d, 0x335, 0x33d,
	0x34b, 0x35a, 0x368, 0x374, 0x37f, 0x388, 0x390, 0x398, 0x39f, 0x3a6, 0x3ad, 0x3b3, 0x3b8, 0x3bd, 0x3c1, 0x3c4,
	0x3cf, 0x3d8, 0x3e0, 0x3e7, 0x3ee, 0x3f4, 0x3fc, 0x3ff, 0x3ff, 0x3ff, 0x3ff, 0x3ff, 0x3ff, 0x3ff, 0x3ff, 0x3ff,
};
static const unsigned int jobs[][3] = {	/* address, mask, value */
	{ 0xf3015494, ALL, 2 }, { 0xf3015498, ALL, 2 }, { 0xf301549c, ALL, 4 }, { 0xf30154a0, ALL, 3 }, { 0xf30154a4, ALL, 4 }, { 0xf30154a8, ALL, 4 }, { 0xf30154ac, ALL, 3 }, { 0xf30154b0, ALL, 4 }, { 0xf30154b4, ALL, 3 },
	{ 0xf30317e0, ALL, 0x43ec9754 },
	{ 0xf3003c28, 0xffff0fff, 0xaa0000f0 }, { 0xf3003c2c, 0xf1, 0 }, { 0xf3003c00, 0x0fff3fff, 0x10000 },
	{ 0xf3c04100, 0x1000, 0x1000 }, { 0xf3c04100, 0x100, 0x100 }, { 0xf3c04104, 0x1100, 0x1000 }, { 0xf3c04108, ALL, 0 },
	{ 0xf3020b84, ALL, 0x1000100 }, { 0xf3020b88, ALL, 0x1000100 },
};

static void sync_jobs(void)
{
	wr(0xf3015480, 0);
	wr(0xf3015484, 0);
	wr(0xf3015488, 0);
	wr(0xf30154b8, 1);
	for (unsigned int i = 0; i < 96; i++)
		wr(0xf3015300 + 4 * i, tone_curve[i]);
	for (unsigned int i = 0; i < sizeof(jobs) / sizeof(jobs[0]); i++)
		wr(jobs[i][0], jobs[i][1] == ALL ? jobs[i][2] : (rd(jobs[i][0]) & ~jobs[i][1]) | jobs[i][2]);
}

/* With phase detect autofocus on, the front end also gives out phase data, and Sony starts that for every picture too. Without it the front end reports event 10 and takes nothing.
 * Bit 0: a start waits, bit 16: it runs, like START. Sony sets the three outputs 3.8 ms before the start (258f3c), and the unit itself 0.65 ms after the start (258fb0, seen in the profile of take17).
 * The unit first loads a table from memory. Its address, 0xfc0982a0, stays as Sony left it. */
#define PHASE_TABLE	0xfc098280	/* bit 0: load, and the next register, bit 0: busy */
#define PHASE_START	0xfc099110
#define PHASE_US	640
static const unsigned int phase_outputs[3] = { 0xfc0a2710, 0xfc0a2610, 0xfc0a2310 };
static unsigned int phase_detect;	/* whether it is on. It stays as it was when Sony's software stopped */

static unsigned int phase_seen(void) { return !!(rd(phase_outputs[0]) & 0x10001); }	/* true from the arming of a picture until its end */

static void phase_start(void)
{
	if (rd(PHASE_START) & 1)	/* Sony's software has done it for this picture */
		return;
	if (!(rd(PHASE_TABLE + 4) & 1))
		wr(PHASE_TABLE, rd(PHASE_TABLE) | 1);
	wr(PHASE_START, rd(PHASE_START) | 1);
}

/* The generator that drives the sensor, DrvSGC in Sony's messages. It runs for one half, so Sony starts it twice for every picture (2551a0). The sensor gives a picture at every second start and counts on over a rest, so a loop must end after an even number of starts. */
#define DRIVE_START	0xfc0a1110

static void drive(void)
{
	if (!(rd(DRIVE_START) & 1))
		wr(DRIVE_START, rd(DRIVE_START) | 1);
}

/* What Sony's software does with the sensor message after it went out (18e308, 18e340). The hardware does not clear it. */
static void clear_message(void)
{
	for (unsigned int i = 0; i < 128; i++)
		wr(0xfc088340 + 4 * i, 0);
	wr(0xfc08830c, rd(0xfc08830c) & ~0xffu);
	wr(MESSAGE_ON, rd(MESSAGE_ON) & ~1u);
}

enum { SYNC = 0, ARM, SETUP, GO, MESSAGE, DISARM, REQUEST, LOAD, PHASE, DRIVE, REDRIVE, LIGHT, STEPS, NOTHING = -1 };
#define READY_UNTIL 14000	/* us after a sync: there is time for SETUP before LIGHT */
#define HALF_PERIOD 16683	/* us from sync to sync, as long as nothing better is known. Measured: 20000 in live view */
static const unsigned int plan_steps[3] = { 6, 5, 5 };
static const struct step { unsigned int us; int what; } plan[3][6] = {
	{ { 2500, SETUP }, { 15200, LIGHT }, { 15500, GO }, { 15550, DRIVE }, { 15600, ARM }, { 15700, MESSAGE } },
	{ { PHASE_US, PHASE }, { 2400, DISARM }, { 2450, LOAD }, { 3000, REQUEST }, { 15600, REDRIVE } },
	{ { 1800, ARM }, { 2500, SETUP }, { 16000, GO }, { 16050, DRIVE }, { 16100, MESSAGE } },	/* half 0 in Sony's order */
};
struct cycle { unsigned int half, next, synced, sync_at, bank, armed, pictures, count[STEPS], busy, late, jammed, sony_order, writing, no_writer, loaded, driven, slip, slipped, slips, light, shutter, gain, period; struct white white; };	/* light, white.red: 0 if there is nothing new. period: between the last two syncs, 0 if that is not known */

/* Returns the units whose interrupt was acknowledged, one bit each. */
static unsigned int unit_interrupts(struct cycle *c)
{
	static unsigned int second;	/* Sony sets the line of the next interrupt 36 in turn, 98f was next at the switch */
	unsigned int done = 0;

	for (unsigned int i = 0; i < UNITS; i++) {
		if (!(rd(units[i].status) & units[i].bit))
			continue;
		done |= 1u << i;
		for (unsigned int k = 0; k < units[i].writes; k++)
			wr(units[i].write[k][0], units[i].write[k][0] == 0xf3000024 && second++ & 1 ? 0x3298f : units[i].write[k][1]);
	}
	if (done >> WRITER_DONE & 1)
		c->writing = 0;
	return done;
}

static unsigned int ticks(void) { return rd(0xf3c300e0); }	/* 2 MHz */

static const unsigned int link_at[3][2] = { { 0xf3120038, 0x101 }, { 0xf3000038, 0x101 }, { 0xf3100038, 0x100 } };

/* What Sony's interrupts 35 and 83 do at a sync. */
static void sync_work(unsigned int half, unsigned int sync_at)
{
	unsigned int v = rd(0xf3120048);

	if (v)
		wr(0xf3120048, v);
	for (int i = 0; i < 3; i++)	/* 181b70 */
		wr(link_at[i][0], link_at[i][1] | half << 16);
	set_timers(sync_at);
	sync_jobs();
}

static void disarm(struct cycle *c)
{
	wr(0xfc080108, rd(0xfc080108) & ~0x10u);
	for (unsigned int i = 0; i < 6; i++)
		wr(start_table[i][0], 0);
	c->armed = 0;
}

/* photo.h: the photo's last list has set up the sensor for three frames, as Sony's software does before the first picture of live view. So that picture can begin at the next sync, if that one begins half 1. */
static int cycle_is_ready;

static void cycle_begin(struct cycle *c)
{
	int ready = cycle_is_ready;

	cycle_is_ready = 0;
	for (unsigned int i = 0; i < sizeof(*c) / 4; i++)
		((unsigned int *)c)[i] = 0;
	c->bank = ~rd(FE_REQUEST) >> 4 & 1;	/* the other one than the last request, which may still be running */
	c->armed = rd(0xfc080108) >> 4 & 1;	/* taken over from Sony's software */
	c->pictures = rd(CAPTURE) & rd(OUTPUT) & 1;
	c->writing = rd(SETUP_DONE) & 1;
	if (c->armed && !c->pictures)
		disarm(c);
	phase_detect |= phase_seen();
	wr(0xf3c30008, 0x40);	/* an old sync */
	if (rd(START) >> 16 & 1 && !(rd(FE_REQUEST) & 1)) {	/* a picture began and nobody asked for it yet: go on in this half */
		c->sync_at = rd(0xf3c30038);
		c->half = c->synced = c->pictures = 1;
		if ((ticks() - c->sync_at) / 2 < 2000) {	/* Sony's software may not have done it yet */
			set_timers(c->sync_at);
			sync_jobs();
		}
		c->next = (ticks() - c->sync_at) / 2 >= PHASE_US + 100;	/* Sony's software has started the phase data */
	} else if (rd(HALF) & 1) {	/* Sony's software did the work of this half up to here */
		c->sync_at = rd(0xf3c30038);
		c->half = c->synced = 1;
		c->pictures = 0;
		c->next = c->armed ? 1 : plan_steps[1] - 1;	/* the table that began this half may still be armed */
	} else if (ready && !c->armed && (ticks() - rd(0xf3c30038)) / 2 < READY_UNTIL) {
		c->sync_at = rd(0xf3c30038);
		c->synced = c->driven = 1;
	}
}

/* True between two pictures: the last one is complete, no start is armed and the second start of the drive is not due yet. Stop only here, and then call cycle_end(). */
static int cycle_rests(const struct cycle *c)
{
	unsigned int us = (ticks() - c->sync_at) / 2;

	return c->synced == 1 && c->half && !c->armed && c->next == plan_steps[1] - 1 && us >= 13000 && us < 15500;
}

static void cycle_end(struct cycle *c)
{
	if (c->armed)
		disarm(c);
	clear_message();
}

/* The front end's bank also alternates, and it is known after a restart of this loop, so it selects the buffers. */
static void load(const unsigned int (*list)[2], unsigned int n, unsigned int other)
{
	for (unsigned int i = 0; i < n; i++) {
		unsigned int v = list[i][1];

		for (unsigned int k = 0; other && k < sizeof(chain_swap) / 8; k++)
			if (list[i][0] == chain_swap[k][0])
				v ^= chain_swap[k][1];
		v = bend_value(list[i][0], v, 0xf3884010);
		if (list[i][0] == 0xf3881008)	/* interrupts on. The upper half is the correction's, which may still be running (correct.h) */
			v |= rd(0xf3881008);
		wr(list[i][0], v);
	}
}

/* Microseconds in which cycle_step has nothing to do. 0 in the first "from" us after a sync, and in the last half millisecond before the next step or sync. period: when that sync comes */
static unsigned int cycle_quiet(const struct cycle *c, unsigned int from, unsigned int period)
{
	unsigned int row = c->half ? 1 : c->sony_order ? 2 : 0, us = (ticks() - c->sync_at) / 2;
	unsigned int due = c->next < plan_steps[row] ? plan[row][c->next].us : period;

	return c->synced == 1 && us > from && us + 500 < due ? due - us - 500 : 0;
}

/* How long the program can sleep. The sensor's marks come 0.95 and 1.19 ms after a sync. */
static unsigned int cycle_free(const struct cycle *c) { return cycle_quiet(c, 1300, c->period ? c->period : HALF_PERIOD); }

/* Call this all the time. Does what is due and returns that step, or NOTHING. */
static int cycle_step(struct cycle *c, int send)
{
	unsigned int us;
	unsigned int row = c->half ? 1 : c->sony_order ? 2 : 0;
	const struct step *s = plan[row];

	if (rd(0xf3c30004) & 0x40) {	/* sync 6 */
		unsigned int before = c->sync_at;

		wr(0xf3c30008, 0x40);
		c->sync_at = rd(0xf3c30038);
		c->period = (c->sync_at - before) / 2;
		if (c->period < HALF_PERIOD || c->period > 20500)	/* the first one, or one was lost: rather look too early for the next */
			c->period = 0;
		c->synced = 2;
	}
	for (unsigned int bit = 0x10; bit <= 0x20; bit <<= 1)	/* the frame pulse at 0.95 and a mark at 1.19, 186998 */
		if (rd(0xf3c30004) & bit)
			wr(0xf3c30008, bit);
	if (c->synced == 1)
		timers_done(c->sync_at);
	us = (ticks() - c->sync_at) / 2;
	if (c->synced == 2 && us >= 30) {
		c->late += c->next < plan_steps[row] && c->count[SYNC];
		c->synced = 1;
		c->next = 0;
		c->half = rd(HALF) & 1;
		sync_work(c->half, c->sync_at);
		c->count[SYNC]++;
		return SYNC;
	}
	if (c->synced != 1 || c->next >= plan_steps[row] || us < s[c->next].us)
		return NOTHING;
	s += c->next++;
	if (!c->half && !c->driven)	/* a loop begins with the drive start in half 1, or the sensor's pictures come in the wrong half */
		return NOTHING;
	switch (s->what) {
	case PHASE:
		if (!phase_detect)
			return NOTHING;
		phase_start();
		break;
	case DRIVE:
		drive();
		for (int i = 0; phase_detect && i < 3; i++)
			wr(phase_outputs[i], rd(phase_outputs[i]) | 1);
		break;
	case REDRIVE:
		c->slipped = c->slip;
		c->slip = 0;
		if (c->slipped)	/* one start less, and the pictures come in the right half again */
			c->slips++;
		else
			drive();
		clear_message();
		c->driven = 1;
		break;
	case ARM:
		c->jammed += rd(START) & 1;
		c->slip = rd(START) & 1 && !c->slipped;	/* no picture came at the last start */
		c->slipped = 0;
		SET(start_table);
		wr(0xfc080104, 0x10);
		wr(0xfc080108, rd(0xfc080108) | 0x10);
		c->armed = 1;
		break;
	case SETUP:
		load(chain_setup, sizeof(chain_setup) / 8, c->bank);
		if (!c->writing && !c->no_writer) {	/* an engine that still waits for the last picture takes the next one */
			load(chain_writer, sizeof(chain_writer) / 8, c->bank);
			c->writing = 1;
		}
		break;
	case GO:
		for (int i = 0; i < 3; i++)	/* 1817f0: start at the next sync */
			wr(link_at[i][0], (rd(link_at[i][0]) & ~0x10000u) | !c->half << 16);
		SET(chain_go);
		c->pictures++;
		break;
	case LIGHT:
		if (!c->light && !c->white.red)
			return NOTHING;
		if (c->light)
			sensor_light(c->shutter, c->gain);
		for (int i = 0; c->white.red && i < 10; i++)	/* Sony does this 3 ms earlier, also between two pictures */
			wr(white_at[i], white_value(white_at[i], c->white));
		c->light = c->white.red = 0;
		break;
	case MESSAGE:
		if (!send)
			return NOTHING;
		SET(message_head);
		for (unsigned int i = 0; i < sizeof(message); i++)
			wr(0xfc088340 + 4 * i, message[i]);
		break;
	case DISARM:
		if (!c->armed)
			return NOTHING;
		disarm(c);
		break;
	case LOAD:
		if (!c->pictures)
			return NOTHING;
		if (rd(FE_STATUS) & 0x10u << c->bank) {
			c->busy++;
			return NOTHING;
		}
		if (!bank_ready(c->bank))
			return NOTHING;
		bank_load(c->bank);
		c->loaded = 1;
		break;
	case REQUEST:
		if (!c->loaded)
			return NOTHING;
		c->loaded = 0;
		wr(FE_REQUEST, (rd(FE_REQUEST) & ~BANK_BITS) | c->bank << 4 | 1);
		c->bank ^= 1;
		break;
	}
	c->count[s->what]++;
	return s->what;
}
