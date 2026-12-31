#pragma once
/*
 * The lens on an E-mount: aperture, focus, and what it says about itself. The includer has rd() and wr() (registers.h), ticks() (picture.h) and now_us().
 *
 * It talks over serial port f2001000, an ARM PL011, with an ARM PL080 for the data, and two wires that say who is talking: pin 5.4 is high while the camera sends, 0.5 while the lens does.
 * Every register write here is one that Sony's program makes; the addresses in brackets are its routines in av-cam.bin. What it writes and this does not: the interrupt masks (nothing here waits
 * for an interrupt), and the port's test registers, with which it empties the send buffer.
 *
 * A message: f0, length (2 bytes, the whole message), class, number, parts, sum from the length on (2 bytes), 55. A part is one byte that names it and its data.
 * Class 1: once a picture. The lens sends 05 and 06, then the camera 03 and 04 with the same number. Class 2: question and answer at the start. 468 messages in a copy of the camera's memory have this form.
 *
 * lens_begin(), then lens_step() all the time. It never waits. LENS_MEMORY is 4 KB that nothing else uses: the DMA controller writes there without asking anybody.
 */
#ifndef LENS_MEMORY
#define LENS_MEMORY	0x90fd0000u	/* Not Linux's memory. livejump.sh keeps the third sample of registers there, live_pull.py has read it before anything uses this */
#endif
#define LENS_OUT	LENS_MEMORY
#define LENS_IN		(LENS_MEMORY + 0x400)
#define LENS_IN_SIZE	512		/* as Sony has it */
#include "divide.h"

#define LENS_PORT	0xf2001000u
#define LENS_DMA	0xf0102000u
#define LENS_KIT	0x8019		/* E PZ 16-50mm F3.5-5.6 OSS */
#define LENS_ORDER	14		/* Sony's longest one */

enum lens_state { LENS_NONE, LENS_SLEEP, LENS_SLEEPS, LENS_PARKED, LENS_REST, LENS_KNOCK, LENS_LINE, LENS_KNOCKED, LENS_ASK, LENS_FASTER, LENS_FASTER_END, LENS_POWER, LENS_RUNS, LENS_GONE, LENS_CUT, LENS_BACK };

struct lens {
	enum lens_state state;		/* LENS_RUNS: everything below is true */
	unsigned int id, type;
	unsigned int aperture, widest, narrowest;	/* in 256ths of a stop, f/1 is 4096. lens_stops() gives the unit of light.h. widest is that of the focal length now */
	unsigned int focus, focus_far, focus_near;	/* the motor's position */
	unsigned int focus_flags, distance;	/* as the lens sends them: 06 byte 0 and 05 bytes 20 and 21 */
	unsigned int focal, focal_marked;	/* mm * 10 */
	unsigned char able[33];		/* part n is known to the lens: able[n - 1 >> 3 + 1] bit n - 1 & 7 */
	unsigned int clock_reads;	/* how often lens_open() had to ask whether the port has its clock */
	unsigned int pictures, sent, bad, lost, tries;	/* messages 05, messages of the camera, damaged ones, pictures without an answer from us, starts */
	unsigned int faults;		/* messages in which the lens reports a fault of its own, the last one is in fault[] */
	unsigned char fault[7];
	int leaves;			/* it was told to sleep: lens_leaves() */
	unsigned int focus_moves;	/* 4: it goes to a place, 2: it sweeps, 0: it rests. "focus" is already the place where it goes to (Sony's recording lens2) */
	unsigned int order_at;		/* when the last order for the focus went out, now_us(). It is on its way while order_size is not 0 */
	int zoom, zooms;		/* what lens_zoom() was told, and what the motor was told last. 0: rests */

	unsigned int since, stepped, sending, fast, asked, answer, number, heard, news, stale, sync, said, turn, order_size, wanted, wide_open, aim, zoom_focal, zoom_still, pin_7_11, polite, refused, cold;
	unsigned char reply[256], order[LENS_ORDER], in[LENS_IN_SIZE + 64];
};

#ifndef LENS_LOG
#define LENS_LOG(who, bytes, size) do { } while (0)
#endif

/*
 * The supply of the lens's own electronics [1b1aa0]. The power chip switches it: bit 0 of byte 49 in message 31 (part 0a) asks for it, bit 0 of byte 35 in reply 30 (part 03) tells how it is, bit 1 that this is known. front.h has 21 in that byte, 20 cuts it.
 * The includer asks for on or off and returns what the chip said last: 1, 0, or -1 if it is not known. It is called again and again until the answer fits. Without it a lens that is stuck stays so.
 */
#ifndef LENS_SUPPLY
#define LENS_SUPPLY(on) (-1)
#endif

#ifndef LENS_SIMULATE
static unsigned int port_rd(unsigned int r) { return *(volatile unsigned short *)at(LENS_PORT + r); }
static void port_wr(unsigned int r, unsigned int v) { *(volatile unsigned short *)at(LENS_PORT + r) = v; }
#endif

/* Pins: bank * 0x100 + bit [5f2ea4, 5f2eb0, 5f2ebc] */
enum { LENS_IS_THERE = 0x009 /* low */, LENS_TALKS = 0x005, WE_TALK = 0x504, WIRE_OUT = 0x20b, WIRE_IN = 0x20a, MOTOR_A = 0x318, MOTOR_B = 0x31a, PIN_7_11 = 0x70b };

static void pin_set(unsigned int pin, int high) { wr(0xf2910000 + (pin & 0xf00) + (high ? 0x44 : 0x48), 1u << (pin & 31)); }
static int pin_get(unsigned int pin) { return rd(0xf2910000 + (pin & 0xf00) + 0x10) >> (pin & 31) & 1; }

/* The motor's supply [4b0560]. 1 and 2 are the kinds of lenses that part 07 tells. */
static void lens_motor(int type)
{
	if (type == 1) {
		pin_set(MOTOR_A, 0);
		pin_set(MOTOR_B, 1);
	} else {
		pin_set(MOTOR_B, 0);
		pin_set(MOTOR_A, type == 2);
	}
}

static int lens_clock;	/* the port has its clock: from lens_open() to lens_park() */

/* [4299f4]. Sony does not wait, but the port may lose its clock next, and if the controller still reads it then, the whole chip stops. So first halt it and let it finish, like Linux's amba-pl08x.c. */
static void lens_dma_stop(int channel)
{
	unsigned int at = LENS_DMA + 0x100 + 0x20 * channel;

	if (rd(at + 0x10) & 1) {
		if (!channel && lens_clock)
			port_wr(0x48, port_rd(0x48) & ~1u);
		wr(at + 0x10, rd(at + 0x10) | 0x40000);
		for (int i = 0; i < 2000 && rd(at + 0x10) & 0x20000; i++)
			;
	}
	wr(at + 0x10, rd(at + 0x10) & ~1u);
	wr(at + 0xc, rd(at + 0xc) & ~0x80000000u);
	wr(at + 0x10, rd(at + 0x10) & ~0x8000u);
	wr(at + 0x10, rd(at + 0x10) & ~0x4000u);
}

/* [42a1b4, 429a60, 429b38]. The controller itself runs already, other units use it. */
static void lens_dma_start(int channel, unsigned int setup, unsigned int from, unsigned int to, unsigned int control)
{
	unsigned int at = LENS_DMA + 0x100 + 0x20 * channel;

	wr(LENS_DMA + 0x30, rd(LENS_DMA + 0x30) & ~6u);
	wr(LENS_DMA + 0x30, rd(LENS_DMA + 0x30) | 1);
	wr(at + 0x10, setup);
	wr(LENS_DMA + 8, 1u << channel);
	wr(LENS_DMA + 0x10, 1u << channel);
	wr(at, from);
	wr(at + 4, to);
	wr(at + 0xc, control);
	wr(at + 8, 0);
	wr(at + 0x10, setup | 1);
}

/* [4b03f8] */
static void lens_listen(void)
{
	lens_dma_start(0, 0x100d018, LENS_PORT, LENS_IN, 0x9940b000 | LENS_IN_SIZE);
	port_wr(0x48, port_rd(0x48) | 1);
	port_wr(0x30, port_rd(0x30) | 0x200);
}

/* 1500000 or 750000 baud, 8 bits, no parity [4b0314, 42c7d8], then listen [4b0514] */
static void lens_speed(struct lens *l, int fast)
{
	lens_dma_stop(0);
	port_wr(0x30, port_rd(0x30) & ~0x200u);
	port_wr(0x24, fast ? 2 : 4);	/* the clock is 48 MHz */
	port_wr(0x28, 0);
	port_wr(0x2c, 0x60);
	port_wr(0x34, 0x12);
	port_wr(0x1c, 0xffff);
	port_wr(0x30, port_rd(0x30) & ~0xc060u);
	port_wr(0x2c, 0x70);
	port_wr(0x44, 0xff2);
	port_wr(0x30, port_rd(0x30) | 1);
	l->fast = fast;
	lens_listen();
}

/* [4b048c] */
static void lens_open(struct lens *l, int fast)
{
	static const unsigned int pins[][2] = {
		{ 0xf2910238, 0x800 }, { 0xf2910204, 0x800 }, { 0xf2910228, 0x800 }, { 0xf2912248, 0x800 }, { 0xf2912254, 0x800 }, { 0xf2912204, 0x800 },
		{ 0xf2910238, 0x400 }, { 0xf2910208, 0x400 }, { 0xf2910224, 0x400 }, { 0xf2912248, 0x400 }, { 0xf2912254, 0x400 }, { 0xf2912214, 0x400 },
		{ 0xf2a30068, 0x1000000 }, { 0xf2a300a8, 0x400 }, { 0xf2a31180, 0xf }, { 0xf2a31030, 1 },
	};

	lens_dma_stop(1);
	lens_dma_stop(0);
	for (unsigned int i = 0; i < sizeof(pins) / 8; i++)
		wr(pins[i][0], pins[i][1]);
	for (l->clock_reads = 0; rd(0xf2a31030); l->clock_reads++)	/* until the clock has its new speed, without an end, as Sony does. A touch of the port before that is never answered, and this processor is gone for good */
		if (l->clock_reads > 1000)
			usleep(100);
	wr(0xf2a300a4, 0x400);
	wr(0xf2a30044, 0x200);
	wr(0xf2a30064, 0x1000000);
	(void)rd(0xf2a30060);	/* the clock is on */
	lens_clock = 1;
	port_wr(0x30, port_rd(0x30) & ~0x300u);
	port_wr(0x38, 0);
	lens_speed(l, fast);
}

/* The wires are plain pins again [4b06c0] */
static void lens_park(void)
{
	static const unsigned int pins[][2] = {
		{ 0xf2a30068, 0x1000000 }, { 0xf2a300a8, 0x400 },
		{ 0xf2910234, 0x800 }, { 0xf2910204, 0x800 }, { 0xf2910228, 0x800 }, { 0xf2912244, 0x800 }, { 0xf2912258, 0x800 }, { 0xf2912204, 0x800 },
		{ 0xf2910234, 0x400 }, { 0xf2910208, 0x400 }, { 0xf2910224, 0x400 }, { 0xf2912248, 0x400 }, { 0xf2912258, 0x400 }, { 0xf2912214, 0x400 },
	};

	pin_set(WE_TALK, 0);
	if (lens_clock) {	/* without its clock the port must not be touched */
		port_wr(0x38, 0);
		port_wr(0x30, port_rd(0x30) & ~0x100u);
		port_wr(0x30, port_rd(0x30) & ~0x200u);
		port_wr(0x30, port_rd(0x30) & ~1u);
	}
	lens_dma_stop(1);
	lens_dma_stop(0);
	if (lens_clock)
		(void)port_rd(0x30);	/* the port has everything */
	lens_clock = 0;
	for (unsigned int i = 0; i < sizeof(pins) / 8; i++)
		wr(pins[i][0], pins[i][1]);
}

/* [4b0750]. The bytes after the message are 0: the controller takes whole words. */
static void lens_send(struct lens *l, unsigned int class, unsigned int number, const unsigned char *parts, unsigned int size)
{
	unsigned int length = size + 8, sum = 0, word = 0;

	for (unsigned int i = 0; i < ((length + 3) & ~3u); i++) {
		unsigned int b = i == 0 ? 0xf0 : i == 1 ? length : i == 2 ? 0 : i == 3 ? class : i == 4 ? number : i < length - 3 ? parts[i - 5] : i == length - 3 ? sum & 255 : i == length - 2 ? sum >> 8 : i == length - 1 ? 0x55 : 0;

		if (i && i < length - 3)
			sum += b;
		word |= b << 8 * (i & 3);
		if ((i & 3) == 3) {
			wr(LENS_OUT + (i & ~3u), word);
			word = 0;
		}
	}
	(void)rd(LENS_OUT);	/* the memory has it */
	LENS_LOG(class == 2 ? "camera, 2" : "camera, 1", parts, size);
	pin_set(WE_TALK, 1);
	port_wr(0x48, port_rd(0x48) & ~2u);
	port_wr(0x30, port_rd(0x30) | 0x100);
	lens_dma_start(1, 0x100cb40, LENS_OUT, LENS_PORT, 0x96099000 | (length + 3) / 4);
	port_wr(0x48, port_rd(0x48) | 2);
	l->sending = 1;
	l->asked = parts[0];
	l->answer = l->refused = 0;
	l->sent++;
}

/* The end of a message [4b03a4, 4b07f8]. Returns 1 while the camera still talks, and for the 300 us after it in which Sony sends nothing either. */
static int lens_sends(struct lens *l)
{
	unsigned int now = now_us();

	if (l->sending == 1 && !(rd(LENS_DMA + 0x130) & 1)) {	/* the rest is in the port's buffer */
		l->sending = 2;
		l->said = now;
	} else if (l->sending == 2 && now - l->said >= (l->fast ? 225 : 450)) {
		port_wr(0x48, port_rd(0x48) & ~2u);
		lens_dma_stop(1);
		port_wr(0x30, port_rd(0x30) & ~0x100u);
		pin_set(WE_TALK, 0);
		l->sending = 3;
		l->said = now;
	} else if (l->sending == 3 && now - l->said >= 300) {
		l->sending = 0;
	}
	return l->sending;
}

static unsigned int two(const unsigned char *p) { return p[0] | p[1] << 8; }

static void lens_heard(struct lens *l, const unsigned char *m, unsigned int length)
{
	LENS_LOG("lens", m + 3, length - 6);
	const unsigned char *p = m + 6;

	if (m[3] == 2) {
		for (unsigned int i = 0; i < sizeof(l->reply); i++)
			l->reply[i] = i + 8 < length ? m[i + 5] : 0;
		l->answer = m[5];
	} else if (m[3] == 3 && m[5] == 2 && length >= 6 + 7 + 3) {	/* a report of the lens, not an answer. Sony's program writes no reply to it: while the lens runs it only counts, at a start it cuts the supply [1b00c6, 1afc24, 1b2fd8] */
		for (int i = 0; i < 7; i++)
			l->fault[i] = p[i];
		l->faults++;
		l->refused = 1;
	} else if (m[3] == 1 && m[5] == 5 && length >= 6 + 28 + 3) {
		l->aperture = two(p);
		l->distance = two(p + 20);
		l->focal = two(p + 24);
		l->focal_marked = two(p + 26);
		l->pictures++;
	} else if (m[3] == 1 && m[5] == 6 && length >= 6 + 11 + 3) {
		l->focus_flags = p[0];
		l->focus_moves = p[1];
		l->focus = two(p + 2);
		l->focus_far = two(p + 7);
		l->focus_near = two(p + 9);
	}
	if (m[3] == 1) {
		l->number = m[4];
		l->news = 1;
		l->heard = now_us();
	}
}

/* Takes what came [4b03bc]. Sony also switches the receiver off for this moment, but then a message that begins right now would lose its first bytes. */
static void lens_take(struct lens *l)
{
	unsigned int n = rd(LENS_DMA + 0x104) - LENS_IN, got = 0;

	if (pin_get(LENS_TALKS))
		return;
	if (!n && port_rd(0x18) & 0x10) {
		l->stale = 0;
		return;
	}
	n = rd(LENS_DMA + 0x104) - LENS_IN;
	if (n > LENS_IN_SIZE)
		n = 0;
	for (unsigned int k = 0; k < n; k += 4) {
		unsigned int w = rd(LENS_IN + k);

		for (unsigned int b = 0; b < 4 && k + b < n; b++)
			l->in[got++] = w >> 8 * b;
	}
	for (unsigned int k = 0; k < 64 && !(port_rd(0x18) & 0x10); k++)	/* the last bytes: the controller comes only for 16 at a time */
		l->in[got++] = port_rd(0);
	lens_dma_stop(0);
	lens_listen();

	for (unsigned int i = 0, length; i + 9 <= got; i += length) {	/* the lens is silent, so every message is complete */
		const unsigned char *m = l->in + i;
		unsigned int sum = 0;

		length = two(m + 1);
		if (m[0] == 0xf0 && length >= 9 && length <= got - i) {
			for (unsigned int k = 1; k < length - 3; k++)
				sum += m[k];
			if ((sum & 0xffff) == two(m + length - 3) && m[length - 1] == 0x55) {
				lens_heard(l, m, length);
				continue;
			}
		}
		l->bad += m[0] == 0xf0;
		length = 1;
	}
	if (l->stale)
		l->stale = l->news = 0;
}

static void lens_go(struct lens *l, enum lens_state to)
{
	l->state = to;
	l->since = now_us();
}

/* What Sony asks at a start without knowledge [1b3000, command 1]. The bytes are those that its builders make for this lens and this camera. Its order for lenses that know more: 3f, 32, 3d after 0b. */
enum { ASK_ABLE, ASK_INFO, ASK_FAST, ASK_0B, ASK_RANGE, ASK_09, ASK_0D, ASK_10, ASK_BEGIN, ASKS };
static const struct { unsigned char size, part[33]; } lens_asks[ASKS] = {
	{ 33, { 0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f } }, { 2, { 0x07 } }, { 2, { 0x0c, 2 } }, { 3, { 0x0b, 0x60 } }, { 9, { 0x08, 0xc2, 0xe1, 0, 0, 0, 0x0c, 0x62, 0x02 } },
	{ 5, { 0x09 } }, { 2, { 0x0d, 1 } }, { 2, { 0x10, 0x1f } }, { 17, { 0x0a, 0xff, 0x7f, 0, 0, 0, 0, 0, 0, 0x3f } },
};

static void lens_ask(struct lens *l, unsigned int what)
{
	unsigned char part[33];

	for (unsigned int i = 0; i < sizeof(part); i++)
		part[i] = lens_asks[what].part[i];
	if (what == ASK_10 && l->type == 2)
		part[1] = 0x3f;
	l->turn = what;
	lens_send(l, 2, 0, part, lens_asks[what].size);
	lens_go(l, LENS_ASK);
}

/* Starts again from the beginning, up to 4 times, each time with the supply cut before, as Sony does after a fault [1b2fe8, 1b3908]. Then the lens knows nothing and begins at the low speed. */
static void lens_again(struct lens *l)
{
	if (++l->tries > 4) {
		lens_park();
		lens_motor(0);
		lens_go(l, LENS_GONE);
		return;
	}
	lens_motor(0);
	pin_set(PIN_7_11, 1);
	lens_park();
	pin_set(WIRE_OUT, 0);
	l->sending = 0;
	lens_go(l, LENS_CUT);
}

static void lens_answered(struct lens *l)
{
	const unsigned char *r = l->reply;

	switch (l->turn) {
	case ASK_ABLE:
		for (unsigned int i = 0; i < sizeof(l->able); i++)
			l->able[i] = r[i];
		lens_ask(l, ASK_INFO);
		break;
	case ASK_INFO:
		l->type = r[1] & 3;
		l->id = two(r + 10);
		l->pin_7_11 = l->id != LENS_KIT && !(r[29] & 1);
		if (l->type != 1 && l->type != 2) {	/* Sony gives such a lens no power either */
			lens_again(l);
		} else if (r[2] & 2) {
			lens_ask(l, ASK_FAST);
		} else {
			lens_motor(l->type);
			lens_go(l, LENS_POWER);
		}
		break;
	case ASK_FAST:
		if (r[1] & 1) {
			pin_set(WE_TALK, 1);
			lens_go(l, LENS_FASTER);
		} else {
			lens_motor(l->type);
			lens_go(l, LENS_POWER);
		}
		break;
	case ASK_RANGE:
		l->widest = l->wide_open = two(r + 1);
		l->narrowest = two(r + 3);
		if (!l->wanted)
			l->wanted = l->widest;
		lens_ask(l, ASK_09);
		break;
	case ASK_BEGIN:
		l->heard = now_us();
		l->news = 0;
		lens_go(l, LENS_RUNS);
		break;
	default:
		if ((l->turn == ASK_09 && (r[8] || r[9])) || (l->turn == ASK_10 && r[1] & 1))	/* the lens reports a fault [1b1fac, 1b1d14] */
			lens_again(l);
		else
			lens_ask(l, l->turn + 1);
	}
}

/*
 * The aperture that is wide open at a focal length, in 256ths of a stop more than at the short end. What Sony's software asked for while the kit lens zoomed; the way back differs by up to 41 from the way out.
 * For another lens it stays that of the short end, and the lens opens as far as it can.
 */
static unsigned int lens_narrows(const struct lens *l)
{
	static const unsigned short focal[] = { 165, 180, 200, 230, 260, 300, 340, 370, 420, 485 }, more[] = { 0, 22, 56, 122, 166, 203, 281, 312, 331, 344 };

	if (l->id != LENS_KIT || l->focal <= focal[0])
		return 0;
	for (unsigned int i = 1; i < sizeof(focal) / sizeof(focal[0]); i++)
		if (l->focal < focal[i])
			return more[i - 1] + divide((more[i] - more[i - 1]) * (l->focal - focal[i - 1]), focal[i] - focal[i - 1]);
	return more[9];
}

/*
 * The zoom motor: an order with every picture while it runs, 1e, the end to go to (ffff long, 0000 short), the speed. A light push of the lever is 700 and a full one 1465, there is no other in the recording.
 * One order with speed 0 stops the lens on its way. At the end Sony's software just sends no more.
 */
static unsigned int lens_zoom_order(struct lens *l, unsigned char *p)
{
	unsigned int speed = l->zoom == 0 ? 0 : l->zoom == 1 || l->zoom == -1 ? 700 : 1465, end = l->zoom > 0 ? 0xffff : 0;

	l->zoom_still = l->focal == l->zoom_focal ? l->zoom_still + 1 : 0;
	l->zoom_focal = l->focal;
	if (l->zoom && (l->zoom_still > 25 || (l->id == LENS_KIT && (l->zoom > 0 ? l->focal >= 485 : l->focal <= 165)))) {	/* it is there */
		l->zooms = 0;
		return 0;
	}
	if (!l->zoom && !l->zooms)
		return 0;
	p[0] = 0x1e;
	p[1] = end; p[2] = end >> 8;
	p[3] = speed; p[4] = speed >> 8;
	l->zooms = l->zoom;
	return 5;
}

/* The camera's part of a picture. The values that are not explained are those of Sony's live view. */
static void lens_speak(struct lens *l, unsigned int sync_at)
{
	unsigned int us = (ticks() - sync_at) / 2;

	if (sync_at != l->sync) {
		l->lost += l->sync && l->turn < 2;	/* turn: how many of the two messages this picture has */
		l->sync = sync_at;
		l->turn = 0;
	}
	if (l->turn == 0 && l->news && us >= 8500 && us < 14000) {	/* Sony: 8500 to 9500 us after the sync, then 10000 to 11500 */
		l->widest = l->wide_open + lens_narrows(l);
		l->wanted = l->aim < l->widest ? l->widest : l->aim > l->narrowest ? l->narrowest : l->aim;
		unsigned char p[24] = { 0x03, 0x3f, 0x75, 0, l->wanted, l->wanted >> 8, l->wanted, l->wanted >> 8, 0x1c, 0, 0, 2, 0, 0, 2, 0, 3, 1, 0, 0, 0, 0x2f, 0x15, 0x16 };

		p[12] = p[13] = l->pictures & 1;
		lens_send(l, 1, l->number, p, 24);
		l->news = 0;
		l->turn = 1;
	} else if (l->turn == 1 && us >= 10000 && us < 16000) {
		unsigned char p[14 + 5 + LENS_ORDER] = { 0x04, 0, 0, 0x19, 0x83, 0, 0, 0x33, 0x1b, 0, 0, 0x31 };
		unsigned int n = 14 + lens_zoom_order(l, p + 14);

		for (unsigned int i = 0; i < l->order_size; i++)	/* [1967c8] */
			p[n++] = l->order[i];
		if (l->order_size) {
			l->order_at = now_us();
			l->focus_moves = 4;	/* that is what its next report will say */
		}
		lens_send(l, 1, l->number, p, n);
		l->order_size = 0;
		l->turn = 2;
	}
}

static void lens_begin(struct lens *l)
{
	for (unsigned int i = 0; i < sizeof(*l); i++)
		((unsigned char *)l)[i] = 0;
	lens_go(l, LENS_SLEEP);
}

/* Call this all the time, at least every ms while there are pictures or the lens starts. sync_at: ticks() at the last sync of the sensor (cycle.sync_at), 0 if live view rests. The longest call takes about 0.1 ms. */
static void lens_step(struct lens *l, unsigned int sync_at)
{
	static const unsigned char rest[17] = { 0x0a }, sleep[2] = { 0x16, 3 };	/* what Sony sent last in the recording. 16 01 is its other choice, for switching off */
	unsigned int us;

	if (l->state == LENS_NONE || l->state == LENS_GONE)
		return;
	us = now_us();
	if (us - l->stepped > 10000) {	/* the caller was away, for a photo. What waits here is old, and the lens did not go silent, nobody listened */
		l->stale = 1;
		l->heard = us;
	}
	l->stepped = us;
	if (pin_get(LENS_IS_THERE)) {	/* [4b053c] */
		if (l->state != LENS_SLEEP) {
			lens_park();
			lens_motor(0);
			pin_set(WIRE_OUT, 0);
		}
		if (l->state == LENS_CUT || l->state == LENS_BACK)
			(void)LENS_SUPPLY(1);
		l->sending = 0;
		lens_go(l, LENS_NONE);
		return;
	}
	if (l->sending && lens_sends(l))
		return;
	if (l->state == LENS_SLEEPS || l->state == LENS_ASK || l->state == LENS_RUNS)
		lens_take(l);
	us = now_us() - l->since;

	switch (l->state) {
	case LENS_SLEEP:	/* It may still be awake from before: say good night, as Sony does [1b37d4] */
		lens_open(l, !(l->tries & 1));
		l->cold = 0;
		lens_send(l, 2, 0, rest, 17);
		lens_go(l, LENS_SLEEPS);
		break;
	case LENS_SLEEPS:
		if (l->refused) {	/* it is awake and will not sleep: the wires would wait for ever */
			lens_again(l);
			break;
		}
		if (l->answer != l->asked && us < (l->asked == 0x0a || !l->polite ? 100000 : 1000000))	/* it answers when its tube is in. Without the motor's supply before that it stays where it is, and says nothing more */
			break;
		if (l->asked == 0x0a) {
			l->polite = l->answer == l->asked;
			lens_send(l, 2, 0, sleep, 2);
			lens_go(l, LENS_SLEEPS);
			break;
		}
		lens_motor(0);		/* [571cae] */
		pin_set(PIN_7_11, 1);
		lens_park();
		lens_go(l, LENS_PARKED);
		break;
	case LENS_PARKED:		/* [1b1c80]. Sony waits up to 30 s here, says so in its log and goes on */
		if (pin_get(WIRE_IN)) {	/* our own pull is down here: the lens holds it, so it is awake */
			if (us > 500000)
				lens_again(l);
			break;
		}
		pin_set(WIRE_OUT, 0);
		lens_go(l, LENS_REST);
		break;
	case LENS_REST:
		if (us < 30000)
			break;
		pin_set(WE_TALK, 1);	/* [1b1b4c] to LENS_KNOCKED: each side raises its wires in turn */
		lens_go(l, LENS_KNOCK);
		break;
	case LENS_KNOCK:
		if (!pin_get(LENS_TALKS))
			goto late;
		pin_set(WIRE_OUT, 1);
		lens_go(l, LENS_LINE);
		break;
	case LENS_LINE:
		if (!pin_get(WIRE_IN))
			goto late;
		lens_open(l, !l->cold && !(l->tries & 1));
		pin_set(WE_TALK, 0);
		lens_go(l, LENS_KNOCKED);
		break;
	case LENS_KNOCKED:
		if (pin_get(LENS_TALKS))
			goto late;
		lens_ask(l, ASK_ABLE);
		break;
	case LENS_ASK:
		if (l->answer == l->asked)
			lens_answered(l);
		else if (l->refused || us > 6000000)	/* measured: the 16-50 mm needs 2.9 to 3.1 s to drive out its tube */
			lens_again(l);
		break;
	case LENS_FASTER:		/* [1b1e18] */
		if (!pin_get(LENS_TALKS))
			goto late;
		lens_speed(l, 1);
		pin_set(WE_TALK, 0);
		lens_go(l, LENS_FASTER_END);
		break;
	case LENS_FASTER_END:
		if (pin_get(LENS_TALKS))
			goto late;
		lens_motor(l->type);	/* [1b1f10] */
		lens_go(l, LENS_POWER);
		break;
	case LENS_POWER:
		if (us < 15000)
			break;
		pin_set(PIN_7_11, l->pin_7_11);	/* [1b1704] */
		lens_ask(l, ASK_0B);
		break;
	case LENS_RUNS:
		if (!sync_at) {
			l->sync = 0;
			l->heard = now_us();
			break;
		}
		if (now_us() - l->heard > 1000000) {
			l->tries = 0;
			lens_again(l);
			break;
		}
		lens_speak(l, sync_at);
		break;
	case LENS_CUT:			/* [1b3abc]. The chip keeps it off for 0.12 s at least, then on for 0.1 s before it says so */
		if (us < 30000)
			break;
		if (us > 1000000) {	/* nobody can cut it */
			(void)LENS_SUPPLY(1);
			lens_go(l, LENS_SLEEP);
		} else if (LENS_SUPPLY(0) == 0) {
			lens_go(l, LENS_BACK);
		}
		break;
	case LENS_BACK:			/* [1b3ae2] */
		if (LENS_SUPPLY(1) == 1) {
			l->cold = 1;
			lens_go(l, LENS_REST);
		} else if (us > 1000000) {
			lens_again(l);
		}
		break;
	default:
		break;
	}
	return;
late:
	if (us > 2000000) {	/* Sony: 400 looks, 5 ms apart, then both wires low */
		lens_again(l);
	}
}

/*
 * The end: puts the lens to sleep with the words that every start begins with. The next start finds it asleep then, and does not have to cut its supply.
 * Live view rests. Call this after each lens_step() until it is not 0: 1: it sleeps. 2: it does not want to. 3: there is none. Then no lens_step() may follow.
 */
static int lens_leaves(struct lens *l)
{
	if (l->state == LENS_NONE || l->state == LENS_GONE)
		return 3;
	if (!l->leaves) {
		if (l->state == LENS_RUNS && !l->sending) {
			lens_begin(l);
			l->leaves = 1;
		}
		return 0;
	}
	return l->state == LENS_REST ? 1 : l->state == LENS_CUT ? 2 : 0;
}

/* How long the caller may sleep before the next step, in us */
static unsigned int lens_free(const struct lens *l, unsigned int sync_at)
{
	unsigned int us = (ticks() - sync_at) / 2;

	if (l->sending)
		return 50;
	if (l->state == LENS_RUNS && !sync_at)
		return 5000;	/* no pictures, so nobody says anything. Sony looks at the wires as often while it waits for a lens */
	if (l->state != LENS_RUNS)
		return 1000;
	return us < 8500 ? 8500 - us : us < 10000 && l->turn < 2 ? 10000 - us : 1000;
}

static int lens_stops(unsigned int aperture) { return ((int)aperture - 4096) * 3 / 2; }	/* to 384ths of a stop, light.h's unit */

/* The aperture from now on, in 384ths of a stop from f/1. The lens closes and opens it by itself, lens.aperture tells where it is. */
static void lens_aperture(struct lens *l, int stops)
{
	l->aim = 4096 + stops * 2 / 3;
}

/* Is there a part n that the lens knows? [1ada2c] */
static int lens_able(const struct lens *l, unsigned int n) { return l->able[(n - 1) / 8 + 1] >> ((n - 1) & 7) & 1; }

/* Focus orders go out with the next picture; a newer one replaces one that waits. They return 0 if this is not possible. how: 0 to a position, 4 by a number of steps [56fac6, 56fade]. */
static int lens_drive(struct lens *l, int value, unsigned int speed, unsigned int how)
{
	const unsigned char p[5] = { 0x1d, value, value >> 8, speed, how };

	if (l->state != LENS_RUNS || !lens_able(l, 0x1d))
		return 0;
	for (int i = 0; i < 5; i++)
		l->order[i] = p[i];
	l->order_size = 5;
	return 1;
}
static int lens_focus_to(struct lens *l, int position)
{
	if (!l->focus_near)
		return 0;
	return lens_drive(l, position < (int)l->focus_far ? (int)l->focus_far : position > (int)l->focus_near ? (int)l->focus_near : position, 0, 0);
}
static int lens_focus_by(struct lens *l, int steps) { return lens_drive(l, steps, 0, 4); }
static int lens_focus_stop(struct lens *l)
{
	if (l->state != LENS_RUNS || !lens_able(l, 0x1c))
		return 0;
	l->order[0] = 0x1c;
	l->order_size = 1;
	return 1;
}

/* The zoom from now on: 1 longer, -1 shorter, 2 and -2 fast, 0 stop. At the end it rests until it is told something else. */
static void lens_zoom(struct lens *l, int speed)
{
	if (l->state != LENS_RUNS || !lens_able(l, 0x1e) || speed == l->zoom)
		return;
	l->zoom = speed > 2 ? 2 : speed < -2 ? -2 : speed;
	l->zoom_still = 0;
}

/* NULL: one that this program has no name for, then id and focal length have to do */
static const char *lens_name(const struct lens *l) { return l->id == LENS_KIT ? "E PZ 16-50mm F3.5-5.6 OSS" : 0; }
