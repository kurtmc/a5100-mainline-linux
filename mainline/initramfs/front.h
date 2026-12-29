#pragma once
/*
 * The camera's front and power controller (Sony calls it Darwin), on serial port 3, and the control wheel, which is a counter in the processor. Shared by helpers under mainline, the kernel driver front-cxd90014.c and tools/front_test.py.
 * The includer has rd() and wr() for 32 bit registers, rd16() and wr16() for 16 bit ones, and front_wait(MICROSECONDS).
 *
 * Every 20 ms Sony's camera program sends two messages of 128 bytes, 1 ms apart, and gets 128 bytes back at the same time. What comes back was made ready after the message before it:
 *   message 21 brings reply 20 (buttons, battery, clock), message 31 brings reply 30.
 * The controller only makes reply 20 ready after a message 31. Message 21 alone brings reply 30 for ever, without buttons (its firmware, dfac and e000). So both are sent, always as a pair.
 * During a photo Sony's software also sends messages of other lengths over this port, with the same select pin. What they talk to is not known.
 * Both messages are exactly the ones that Sony sends when nothing changes, 144 times in a recording of live view (build/live/still1). The one request in them is that the lens has power. The only other
 * message here is 31 without that: Sony sends it to restart a lens that is stuck (1b1694, 1b1656). Never send anything else: other messages switch the camera off, restart it or write to the controller's memory.
 * While a photo is taken with the mechanical shutter (shutter.h) nothing of this may be sent.
 */
#define FRONT_PORT	0xf2405600
#define FRONT_DATA	0xf2405700
#define FRONT_BUSY	0x20000000	/* starts a transfer, 0 again when it is over */
#define FRONT_PINS	0xf2910500
#define FRONT_PULLS	0xf2912500
#define FRONT_CLOCKS	0xf2a30000
#define FRONT_SELECT	0x4000		/* pin 5.14, low during a transfer */
#define FRONT_WORDS	32

/* The last two bytes are the checksum. */
static const unsigned int front_ask[FRONT_WORDS] = { [0] = 0x21, [12] = 0xff000200, [13] = 0x1, [15] = 0x100, [31] = 0x05d90000 };
static const unsigned int front_second[FRONT_WORDS] = {
	0x003c0031, 0x00000c03, 0x00010107, 0x00000006, 0x00020101, 0x00000406, 0x02650000, 0x00000c08,
	0x00000007, 0x28280000, 0x00006b48, 0x0000080a, 0x00002100, 0x00000000, 0x00000412, 0x35010101,
	[31] = 0xad7b0000,
};

#define FRONT_LENS	12		/* the word with byte 49: bit 5 the request counts, bit 0 the lens gets power */
#define FRONT_LENS_OFF	0x00002000	/* this word, and the checksum that belongs to it */
#define FRONT_LENS_SUM	0x3c740000

/* Port settings, in Sony's order. They are written before every transfer. */
static const unsigned int front_setup[][2] = {
	{ FRONT_PINS + 0x34, 0x4000 }, { FRONT_PINS + 0x04, 0x4000 }, { FRONT_PINS + 0x28, 0x4000 }, { FRONT_PULLS + 0x48, 0x4000 }, { FRONT_PULLS + 0x54, 0x4000 },
	{ FRONT_CLOCKS + 0xb4, 0x4000 }, { FRONT_CLOCKS + 0x34, 0x08000000 },
	{ FRONT_PORT, 0x98000000 }, { FRONT_PORT, 0x58000000 }, { FRONT_PORT + 0x4c, 0 }, { FRONT_PORT, 0x18000000 },
	{ FRONT_PORT + 0x04, 0 }, { FRONT_PORT + 0x08, 0x7f000000 }, { FRONT_PORT + 0x0c, 0x7e000000 }, { FRONT_PORT + 0x14, 0x02000000 },
	{ FRONT_PORT + 0x18, 0 }, { FRONT_PORT + 0x1c, 0x06000000 }, { FRONT_PORT + 0x20, 0 }, { FRONT_PORT + 0x24, 0x01000000 },
	{ FRONT_PORT + 0x28, 0 }, { FRONT_PORT + 0x2c, 0 }, { FRONT_PORT + 0x30, 0x01000000 }, { FRONT_PORT + 0x34, 0 },
	{ FRONT_PORT + 0x38, 0 }, { FRONT_PORT + 0x3c, 0 }, { FRONT_PORT + 0x10, 0x01000000 }, { FRONT_PORT + 0x08, 0 }, { FRONT_PORT + 0x08, 0 },
};
static const unsigned int front_go[][2] = {
	{ FRONT_PORT, 0x98000000 }, { FRONT_PORT, 0x58000000 }, { FRONT_PORT + 0x04, 0x30000000 }, { FRONT_PORT + 0x0c, 0x7f000000 }, { FRONT_PORT + 0x40, 0xff000000 },
	{ FRONT_PORT, 0x38000000 },
};

static unsigned int front_sum(const unsigned int *words)
{
	unsigned int sum = 0xffff;

	for (unsigned int i = 0; i < 126; i++) {
		sum ^= (words[i / 4] >> 8 * (i % 4) & 255) << 8;
		for (unsigned int bit = 0; bit < 8; bit++)
			sum = (sum << 1 ^ (sum & 0x8000 ? 0x1021 : 0)) & 0xffff;
	}
	return sum;
}

/* One transfer. Returns 0, or -1 if the port was busy or did not finish. */
static int front_transfer(const unsigned int *message, unsigned int *reply)
{
	unsigned int i, left = 100;

	/* Without its clock the port must not be read. */
	if ((rd(FRONT_CLOCKS + 0xb0) & 0x4000) && (rd(FRONT_CLOCKS + 0x30) & 0x08000000) && (rd(FRONT_PORT) & FRONT_BUSY))
		return -1;
	for (i = 0; i < sizeof(front_setup) / sizeof(front_setup[0]); i++) {
		wr(front_setup[i][0], front_setup[i][1]);
		if (front_setup[i][0] == FRONT_CLOCKS + 0x34)
			(void)rd(FRONT_CLOCKS + 0x30);	/* the clock is on */
	}
	for (i = 0; i < FRONT_WORDS; i++)
		wr(FRONT_DATA + 4 * i, message[i]);
	wr(FRONT_PINS + 0x48, FRONT_SELECT);
	front_wait(16);
	for (i = 0; i < sizeof(front_go) / sizeof(front_go[0]); i++)
		wr(front_go[i][0], front_go[i][1]);
	front_wait(160);
	while ((rd(FRONT_PORT) & FRONT_BUSY) && --left)
		front_wait(20);
	for (i = 0; i < FRONT_WORDS; i++)
		reply[i] = rd(FRONT_DATA + 4 * i);
	wr(FRONT_PORT, 0x98000000);
	front_wait(15);
	wr(FRONT_PINS + 0x44, FRONT_SELECT);
	wr(FRONT_PORT, 0x18000000);
	wr(FRONT_PORT + 0x10, 0);
	(void)rd(FRONT_PORT);	/* the port has everything */
	wr(FRONT_CLOCKS + 0x38, 0x08000000);	/* the clock is only on during a transfer */
	return left ? 0 : -1;
}

struct front_state {
	unsigned char power, play, menu, flash;	/* 1 = pressed, flash: 1 = up */
	unsigned char percent;			/* of the battery */
	unsigned char source;			/* 1 = battery, 2 = other, 0 = none */
	signed char lens;			/* whether the lens has power, -1 = not known. In reply 30 */
};

static unsigned int front_byte(const unsigned int *words, unsigned int i) { return words[i / 4] >> 8 * (i % 4) & 255; }

/* Returns 0, -2 for a wrong checksum, or -3 for another kind of reply. The controller answers with kind 10 in update mode. */
static int front_read(const unsigned int *reply, struct front_state *s)
{
	unsigned int keys = front_byte(reply, 28), more = front_byte(reply, 29);

	if (front_sum(reply) != reply[31] >> 16)
		return -2;
	if (front_byte(reply, 0) != 0x20)
		return -3;
	s->power = !(keys & 1);
	s->play = keys >> 1 & 1;
	s->menu = keys >> 2 & 1;
	s->flash = !(more & 2);
	s->percent = front_byte(reply, 61);
	s->source = front_byte(reply, 56) >> 4 & 3;
	return 0;
}

/* The two messages of one cycle. lens: whether it shall have power, always 1 except for a short time to restart it. The state is the one after the cycle before, so call it every 20 ms like Sony, or twice for a fresh one. */
static int front_cycle(struct front_state *s, int lens)
{
	unsigned int reply[FRONT_WORDS], second[FRONT_WORDS], send[FRONT_WORDS];
	int bad = front_transfer(front_ask, reply);

	for (unsigned int i = 0; i < FRONT_WORDS; i++)
		send[i] = front_second[i];
	if (!lens) {
		send[FRONT_LENS] = (send[FRONT_LENS] & 0xffff00ff) | FRONT_LENS_OFF;
		send[FRONT_WORDS - 1] = FRONT_LENS_SUM;
	}
	front_wait(900);
	if (front_transfer(send, second) || bad)
		return -1;
	s->lens = front_sum(second) == second[31] >> 16 && front_byte(second, 0) == 0x30 && front_byte(second, 35) & 2 ? front_byte(second, 35) & 1 : -1;
	return front_read(reply, s);
}

/* The control wheel: timer channel 0 counts its two signals, 4 counts for each step (settings 01060000 to 0106000e). Which direction counts up is not known yet. */
#define WHEEL		0xf2404000
#define WHEEL_COUNT	(WHEEL + 0x14)
#define WHEEL_RUN	(WHEEL + 0x2c)
#define WHEEL_STEP	4

static int wheel_clocked(void) { return (rd(FRONT_CLOCKS + 0xb0) & 0x20) && (rd(FRONT_CLOCKS + 0x30) & 0x20000); }

/* Sony's start (4de75e), only if the counter does not run already. Returns 1 if it ran. */
static int wheel_start(void)
{
	static const unsigned short list[][2] = { { 0x00, 0 }, { 0x04, 4 }, { 0x08, 0 }, { 0x18, 0xffff }, { 0x1c, 0xffff }, { 0x10, 1 }, { 0x28, 0x3f }, { 0x0c, 0 }, { 0x10, 1 }, { 0x28, 0x3f }, { 0x14, 0 } };

	if (!wheel_clocked()) {
		wr(FRONT_CLOCKS + 0xb4, 0x20);
		wr(FRONT_CLOCKS + 0x34, 0x20000);
	}
	if (rd16(WHEEL_RUN) & 1)
		return 1;
	for (unsigned int i = 0; i < sizeof(list) / sizeof(list[0]); i++)
		if (list[i][0] == 0x10)
			rd16(WHEEL + 0x10);
		else
			wr16(WHEEL + list[i][0], list[i][1]);
	wr16(WHEEL_RUN, rd16(WHEEL_RUN) | 1);
	return 0;
}

/* Whole steps since the last call. *last is the count they were taken from: it keeps the part of a step that is left over. */
static int wheel_steps(unsigned short count, unsigned short *last)
{
	int steps = (short)(count - *last) / WHEEL_STEP;

	*last += steps * WHEEL_STEP;
	return steps;
}
