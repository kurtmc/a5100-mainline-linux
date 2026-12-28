/*
 * What Sony's camera software does for each live view picture, driven by polling. Shared by frames.c and the check in the loader module. The includer has rd() and wr().
 *
 * The sensor link gives a sync every 20 ms, a picture is two of them long. Bit 0 of HALF tells which half it is. Times in ms after the sync, as recorded in Sony's live view (build/live/take6):
 *   half 0:  0.03 link bits, 1.8 arm the start, 2.5 set up the capture chain and start the engine that writes the picture to memory, 16 start the chain and load the sensor message
 *   half 1:  (the start fires by itself) 0.03 link bits, 2.4 disarm, 3.0 ask the front end for the picture
 * The start only runs if the chain waits for it. A start that fires without a chain jams the start for good: START reads 1 until the camera restarts (measured in take6 and take9).
 * So the start is armed after the chain was started, unless Sony's order is asked for, and a start that somebody else left armed without a chain is disarmed. Every write was traced in Sony's code with tools/live_call.py and tools/live_chain.py.
 */
#include "chain.h"

#define FE_REQUEST	0xfc0100fc
#define FE_STATUS	0xfc0100f8
#define BANK_BITS	0x01110011	/* the bits that Sony's request replaces */
#define HALF		0xf3402028
#define START		0xfc0a2210	/* bit 0: a start waits, bit 16: the picture runs */
#define CAPTURE		0xf3000410	/* first and last unit of the chain. Bit 0: waits for a start, bit 16: takes a picture */
#define OUTPUT		0xf3020610
#define SETUP_DONE	0xf3002400	/* bit 0: the chain and the writer are set up for a picture that did not come yet */
#define MESSAGE_WAITS	0xfc088300	/* the sensor message is loaded and not sent yet */
#define SET(list) for (unsigned int i = 0; i < sizeof(list) / sizeof(list[0]); i++) wr(list[i][0], list[i][1])

/* The table at fc016fd0: address (fcxxxxxx as 01xxxxxx) and value of each write that the hardware makes at the frame sync. */
static const unsigned int start_table[][2] = { { 0xfc016ff0, 0x010a2210 }, { 0xfc016ff4, 1 }, { 0xfc016fe8, 0x0102a00c }, { 0xfc016fec, 0 }, { 0xfc016fe0, 0x0102a00c }, { 0xfc016fe4, 0xfc0 } };

/* The third message of Sony's live view mode setup (190e68), sent by the hardware at the next frame sync. One byte per register from fc088340. */
static const unsigned int message_head[][2] = { { 0xfc088800, 0 }, { 0xfc088808, 1 }, { 0xfc088304, 0 }, { 0xfc088308, 2 }, { MESSAGE_WAITS, 1 }, { 0xfc08830c, 0 } };
static const unsigned char message[] = {
	0x81, 0x04, 0x81, 0x00, 0x9c, 0x08, 0x81, 0x07, 0x81, 0x01, 0x2a, 0x00, 0x00, 0x00, 0x00, 0x81,
	0x04, 0x81, 0x00, 0x85, 0x44, 0x81, 0x04, 0x81, 0x00, 0x8d, 0x30, 0x81, 0x04, 0x81, 0x00, 0xa1,
	0x40, 0x00,
};

/* The front end's events (interrupt 136): fc01ff00 names the one that waits. */
#define EVENTS		14
static const struct event { unsigned int status, bit, clear; } events[EVENTS] = {
	[0] = { 0xfc088904, 1, 0xfc088904 }, [8] = { 0xfc01f018, 0x4000000, 0xfc01f01c }, [9] = { 0xfc0a0014, 1, 0xfc0a0014 }, [10] = { 0xfc0a0020, 1, 0xfc0a0020 },
	[11] = { 0xfc080104, 0xffffffff, 0xfc080104 }, [12] = { 0xfc080110, 1, 0xfc080110 }, [13] = { 0xfc01f018, 0x80000000, 0xfc01f01c },
};

/* Returns the number of the event that was acknowledged, or -1. */
static int front_end_event(void)
{
	unsigned int n = rd(0xfc01ff00), v;

	if (n >= EVENTS || !events[n].status || !(v = rd(events[n].status) & events[n].bit))
		return -1;
	wr(events[n].clear, v);
	wr(0xfc01ff00, 1);
	return n;
}

/* The interrupts of the capture chain, with the writes that Sony's handlers make for each bit. */
#define UNITS		11
#define WRITER_DONE	10
static const struct unit { unsigned int status, bit, writes, write[6][2]; } units[UNITS] = {
	{ 0xf3000048, 0x4000000, 6, { { 0xf3000048, 0x4000000 }, { 0xf3000010, 4 }, { 0xf3000014, 4 }, { 0xf3000010, 8 }, { 0xf3000024, 0x98f }, { 0xf3000014, 8 } } },		/* 36 */
	{ 0xf3000048, 0x8000000, 6, { { 0xf3000048, 0x8000000 }, { 0xf3000010, 8 }, { 0xf3002000, 0x10 }, { 0xf3002000, 0x10000 }, { 0xf3002000, 0x100000 }, { 0xf3000014, 8 } } },
	{ 0xf302042c, 0x2000000, 5, { { 0xf302042c, 0x2003f00 }, { 0xf3020008, 0x1111 }, { 0xf3020000, 0xffff }, { 0xf3020410, 2 }, { 0xf3020414, 2 } } },			/* 72 */
	{ 0xf302042c, 0x1000000, 4, { { 0xf302042c, 0x100003f }, { 0xf3020410, 1 }, { 0xf3020414, 1 }, { 0xf302041c, 0 } } },
	{ 0xf302042c, 1, 6, { { 0xf302042c, 0x3000301 }, { 0xf3020008, 0x111 }, { 0xf3020000, 0xfff }, { 0xf3020410, 3 }, { 0xf3020414, 3 }, { 0xf302041c, 0 } } },
	{ 0xf3030104, 1, 1, { { 0xf3030104, 1 } } }, { 0xf3030104, 2, 1, { { 0xf3030104, 2 } } },										/* 67 */
	{ 0xf3030144, 1, 1, { { 0xf3030144, 1 } } }, { 0xf3030144, 2, 2, { { 0xf3030144, 2 }, { 0xf30313f4, 0 } } },								/* 68 */
	{ 0xf3040004, 2, 1, { { 0xf3040004, 2 } } },																/* 73 */
	[WRITER_DONE] = { 0xf3881000, 0xf0, 2, { { 0xf3881000, 0xf0 }, { 0xf3880034, 1 } } },											/* 40 */
};

enum { SYNC = 0, ARM, SETUP, GO, MESSAGE, DISARM, REQUEST, STEPS, NOTHING = -1 };
static const struct step { unsigned int us; int what; } plan[3][4] = {
	{ { 2500, SETUP }, { 15500, GO }, { 15600, ARM }, { 15700, MESSAGE } },
	{ { 2400, DISARM }, { 3000, REQUEST } },
	{ { 1800, ARM }, { 2500, SETUP }, { 16000, GO }, { 16100, MESSAGE } },	/* half 0 in Sony's order */
};
struct cycle { unsigned int half, next, synced, sync_at, bank, armed, pictures, count[STEPS], busy, late, jammed, sony_order, writing, no_writer; };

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

static void disarm(struct cycle *c)
{
	wr(0xfc080108, rd(0xfc080108) & ~0x10u);
	for (unsigned int i = 0; i < 6; i++)
		wr(start_table[i][0], 0);
	c->armed = 0;
}

static void cycle_begin(struct cycle *c)
{
	for (unsigned int i = 0; i < sizeof(*c) / 4; i++)
		((unsigned int *)c)[i] = 0;
	c->bank = (rd(FE_REQUEST) >> 4 & 1) ^ !(rd(FE_REQUEST) & 1);	/* a request that still waits is repeated, otherwise it is the other bank's turn */
	c->armed = rd(0xfc080108) >> 4 & 1;	/* taken over from Sony's software */
	c->pictures = rd(CAPTURE) & rd(OUTPUT) & 1;
	c->writing = rd(SETUP_DONE) & 1;
	if (c->armed && !c->pictures)
		disarm(c);
	wr(0xf3c30008, 0x40);	/* an old sync */
}

/* True between two pictures: the last one is complete and no start is armed. Stop only here. */
static int cycle_rests(const struct cycle *c)
{
	return c->synced == 1 && c->half && !c->armed && (ticks() - c->sync_at) / 2 >= 17000;
}

/* The front end's bank also alternates, and it is known after a restart of this loop, so it selects the buffers. */
static void load(const unsigned int (*list)[2], unsigned int n, unsigned int other)
{
	for (unsigned int i = 0; i < n; i++) {
		unsigned int v = list[i][1];

		for (unsigned int k = 0; other && k < sizeof(chain_swap) / 8; k++)
			if (list[i][0] == chain_swap[k][0])
				v ^= chain_swap[k][1];
		wr(list[i][0], v);
	}
}

/* Call this all the time. Does what is due and returns that step, or NOTHING. */
static int cycle_step(struct cycle *c, int send)
{
	unsigned int us, v;
	const struct step *s = plan[c->half ? 1 : c->sony_order ? 2 : 0];

	if (rd(0xf3c30004) & 0x40) {	/* sync 6 */
		wr(0xf3c30008, 0x40);
		c->sync_at = rd(0xf3c30038);
		c->synced = 2;
	}
	us = (ticks() - c->sync_at) / 2;
	if (c->synced == 2 && us >= 30) {
		c->late += c->next < (c->half ? 2 : 4) && c->count[SYNC];
		c->synced = 1;
		c->next = 0;
		if ((v = rd(0xf3120048)))
			wr(0xf3120048, v);
		c->half = rd(HALF) & 1;
		for (int i = 0; i < 3; i++)	/* interrupt 35, 181b70 */
			wr(link_at[i][0], link_at[i][1] | c->half << 16);
		c->count[SYNC]++;
		return SYNC;
	}
	if (c->synced != 1 || c->next >= (c->half ? 2 : 4) || us < s[c->next].us)
		return NOTHING;
	s += c->next++;
	switch (s->what) {
	case ARM:
		c->jammed += rd(START) & 1;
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
	case MESSAGE:
		if (!send || rd(MESSAGE_WAITS))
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
	case REQUEST:
		if (!c->pictures)
			return NOTHING;
		if (rd(FE_STATUS) & 0x10u << c->bank) {
			c->busy++;
			return NOTHING;
		}
		wr(FE_REQUEST, (rd(FE_REQUEST) & ~BANK_BITS) | c->bank << 4 | 1);
		c->bank ^= 1;
		break;
	}
	c->count[s->what]++;
	return s->what;
}
