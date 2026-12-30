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
 * messages here are 31 without that: Sony sends it to restart a lens that is stuck (1b1694, 1b1656), and the two of message 31 for a flash that is up (below). Never send anything else: other messages switch the
 * camera off, restart it or write to the controller's memory.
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

/*
 * The same message as Sony sends it while the flash is up (build/live/still2, message 21 stays as it is), and what allows the controller to charge the flash. It charges by itself, and stops by itself when it is full,
 * after 3 to 30 s, or when this bit is gone.
 * Sony sets the bit when the shutter button is half pressed, not when the flash comes up, and takes it away 40 to 60 ms after the controller said "full" behind the photo. The longest time in a recording is 2.48 s
 * (build/live/states1). Here it never lasts longer than FRONT_CHARGE_MOST, and then there is a pause.
 */
static const unsigned int front_second_up[FRONT_WORDS] = {
	0x003c0031, 0x00000c03, 0x00010100, 0x00000006, 0x00020101, 0x00000406, 0x02840000, 0x00000c08,
	0x00008007, 0x3e280000, 0x00006658, 0x0000080a, 0x00002100, 0x00000000, 0x00000412, 0x35010101,
	[31] = 0xf6710000,
};
#define FRONT_POWER	12		/* the word with byte 48: bit 2 the flash may charge */
#define FRONT_CHARGE	0x00000004
#define FRONT_CHARGE_SUM 0xa4530000	/* the checksum with it */
enum { FRONT_CHARGE_MOST = 5000, FRONT_CHARGE_PAUSE = 1000 };	/* ms */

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
	/* What the controller says about the flash, in reply 30. It only looks at the flash while messages for a flash that is up come, otherwise it always says "ready". */
	unsigned char charger;			/* FRONT_OFF .. */
	unsigned char ready;			/* a photo with the flash may begin */
	unsigned char wrong;			/* it met an error. It does not charge any more until the camera is switched off and on (cd30, d06e, cda2) */
	unsigned int blocks, photo;		/* its entries 02, what a photo has to wait for, and 10, bit 8: a photo is on */
};
enum { FRONT_OFF, FRONT_FULL, FRONT_CHARGES, FRONT_UNKNOWN };	/* entry 0b, byte 12 (ce9c) */
enum { FRONT_NOT_READY = 0x02, FRONT_WRONG = 0x40 };		/* in entry 02 (1bb64, cd30) */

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

/* Where the data of an entry { number, size, 0, 0, data } begins in reply 30, or 0 */
static unsigned int front_entry(const unsigned int *reply, unsigned int number, unsigned int least)
{
	unsigned int end = 4 + front_byte(reply, 2);

	for (unsigned int i = 4; end <= 126 && i + 4 <= end && front_byte(reply, i + 1); i += 4 + front_byte(reply, i + 1))
		if (front_byte(reply, i) == number)
			return front_byte(reply, i + 1) >= least && i + 4 + front_byte(reply, i + 1) <= end ? i + 4 : 0;
	return 0;
}

static void front_read_flash(const unsigned int *reply, struct front_state *s)
{
	int good = front_sum(reply) == reply[31] >> 16 && front_byte(reply, 0) == 0x30;
	unsigned int blocks = good ? front_entry(reply, 0x02, 4) : 0, charger = good ? front_entry(reply, 0x0b, 13) : 0, photo = good ? front_entry(reply, 0x10, 4) : 0, is;

	s->blocks = s->photo = ~0u;
	s->ready = s->wrong = 0;
	s->charger = FRONT_UNKNOWN;
	if (!blocks || !charger || !photo)
		return;
	s->blocks = reply[blocks / 4];
	s->photo = reply[photo / 4];
	s->ready = !(s->blocks & (FRONT_NOT_READY | FRONT_WRONG));
	s->wrong = !!(s->blocks & FRONT_WRONG);
	is = front_byte(reply, charger + 12) & 3;
	s->charger = is == 1 ? FRONT_FULL : is == 2 ? FRONT_CHARGES : is ? FRONT_UNKNOWN : FRONT_OFF;
}

enum { FLASH_REST, FLASH_UP, FLASH_CHARGE, FLASH_KEEP };	/* which message 31: as if there was no flash, for one that is up, and that one with the permission to charge. KEEP: like UP if the answer just before says that the flash is up, otherwise like REST */

/* What is wanted for the flash, and since when. ms: any clock */
struct front_flash {
	unsigned int want, since, ended;
	unsigned int pause;			/* 1: the time ran out at "ended" */
};

/* Returns 0, or -1 if it is too early after the last time that ran out. A second FLASH_CHARGE makes the time no longer. */
static int front_flash_want(struct front_flash *f, unsigned int want, unsigned int ms)
{
	if (want == FLASH_CHARGE && f->want != FLASH_CHARGE) {
		if (f->pause && ms - f->ended < FRONT_CHARGE_PAUSE)
			return -1;
		f->since = ms;
		f->pause = 0;
	}
	f->want = want;
	return 0;
}

/* Which message comes next. The permission ends for good with the flash down, with an error, or when the time is over. Without power for the lens the flash is not mentioned: Sony's software was never seen to do that. "known": s is from the cycle before. */
static unsigned int front_flash_next(struct front_flash *f, const struct front_state *s, int known, unsigned int ms)
{
	if (f->want == FLASH_CHARGE && (!known || !s->flash || s->wrong))
		f->want = FLASH_UP;
	if (f->want == FLASH_CHARGE && ms - f->since >= FRONT_CHARGE_MOST) {
		f->want = FLASH_UP;
		f->ended = ms;
		f->pause = 1;
	}
	return known && s->flash && s->lens == 1 ? f->want : FLASH_REST;
}

/* The two messages of one cycle. lens: whether it shall have power, always 1 except for a short time to restart it. flash: FLASH_. The state is the one after the cycle before, so call it every 20 ms like Sony, or twice for a fresh one. */
static int front_cycle(struct front_state *s, int lens, unsigned int flash)
{
	unsigned int reply[FRONT_WORDS], second[FRONT_WORDS], send[FRONT_WORDS];
	int bad = front_transfer(front_ask, reply);

	if (flash == FLASH_KEEP)
		flash = !bad && !front_read(reply, s) && s->flash ? FLASH_UP : FLASH_REST;
	for (unsigned int i = 0; i < FRONT_WORDS; i++)
		send[i] = lens && flash ? front_second_up[i] : front_second[i];
	if (lens && flash == FLASH_CHARGE) {
		send[FRONT_POWER] |= FRONT_CHARGE;
		send[FRONT_WORDS - 1] = FRONT_CHARGE_SUM;
	}
	if (!lens) {
		send[FRONT_LENS] = (send[FRONT_LENS] & 0xffff00ff) | FRONT_LENS_OFF;
		send[FRONT_WORDS - 1] = FRONT_LENS_SUM;
	}
	front_wait(900);
	if (front_transfer(send, second) || bad)
		return -1;
	s->lens = front_sum(second) == second[31] >> 16 && front_byte(second, 0) == 0x30 && front_byte(second, 35) & 2 ? front_byte(second, 35) & 1 : -1;
	front_read_flash(second, s);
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
