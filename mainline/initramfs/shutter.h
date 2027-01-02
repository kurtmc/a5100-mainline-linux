#pragma once
/*
 * The mechanical shutter. Its magnets hang on the power chip, which this file calls CA as Sony does, and no pin of this chip moves them. A photo is a talk: three pins say how far
 * this side is, two inputs say how far the CA is, and messages go over a serial port. The CA gets the time and the aperture in one of them, sets the lens, waits for this side,
 * lets the second curtain run and says when it is dark. The first curtain is electronic, it belongs to the list of the picture units and not to this file.
 * All writes and their order are from the two photos of a recording, tools/shutter_check.py compares them.
 * Measured on a camera, against photos of equal light with the electronic curtains: within 5% from 1/160 to 1/2000 s, 1/4000 s is 10% too bright at the top and 26% at the bottom.
 * From 0.1 to 8 s nine photos on a camera had the brightness of live view, and the CA asked for CA_STATE as often as ca_light_end() expects at most.
 * If a talk breaks off, the CA resets this chip after 29 s, and the camera starts Sony's software. It took a minute when the CA waited for CA_STATE during the light.
 *
 *	shutter_begin(&s)	the photo is wanted
 *	shutter_talk(&s)	the talk before the light, 7 ms, one message for each call. Sony's software stops live view meanwhile
 *	  then the front curtain's table and "wait for the outside signal" (0xf3120208 = 0, 0xf3120258 = 1), as recorded
 *	shutter_light(&s)	returns when the light's time is over and the second curtain runs
 *	  then the curtain off (0xfc0a1b80 = 0) and the setup of the picture
 *	shutter_dark(&s)	returns when the second curtain has closed
 *	  then the picture's frame, at once
 *	shutter_read(&s)
 *	shutter_talk(&s)	the talk after the light, 18 ms, while the lines are read
 *	  until all lines are read
 *	shutter_end(&s)		only now, the CA probably opens the shutter again after it
 *
 * If the picture is lost anywhere on this way, the CA has to hear the rest all the same. Nothing was recorded that ends a talk earlier:
 *	shutter_finish(&s)	instead of all that is still to come, until it returns 0
 *
 * A photo with the built-in flash has four messages more. They come before shutter_begin, while live view still runs, because live view measures the light of the pre-flash:
 *	shutter_flash(&s, PRE)	after shutter_set. PRE: how strong the pre-flash is
 *	shutter_flash_step(&s)	one message each time. 1: call it again, 0: the CA waits for the signal from the sync unit now (flash.h), 300 ms at most, and then fires the pre-flash
 *	shutter_level(&s, MAIN)	how strong the flash is that lights the photo
 *	  then shutter_begin and so on. Once shutter_flash_step has gone past CA_PRE_START the photo has to be taken, or the CA keeps old levels for the next one.
 *
 * Each returns 0, or -1 after it has let go of all pins. shutter_talk() returns 1 as long as there is more to say. Then no other of them may follow, and the curtain has to be switched off. The includer has rd(), wr() and now_us().
 * The two idle messages of front.h go over the same port. None of them may run from shutter_begin on, until shutter_rested() says 1 again, also after a -1.
 */
#include "light.h"

#define CA_PORT		0xf2405600
#define CA_BUFFER	0xf2405700
#define CA_PIECE	128
#define CA_BUSY		0x20000000	/* the port clears it at the end */
#define CA_WRONG	0x02000000
#define CA_GAP		150		/* us between two messages. Sony's shortest is 122 */
#define CA_TURN		1000		/* us. The CA lowers CA_WANTS after each transfer until it is ready for the next. If that was too short to be seen, it is over by now */
#define PIN_BANK(n)	(0xf2910000 + ((n) << 8))
#define PIN_IN		0x10
#define PIN_OUT		0x40
#define PIN_HIGH	0x44
#define PIN_LOW		0x48
#define CA_SELECT	(1u << 14)	/* 5.14, low while the port talks */
#define CA_WANTS	(1u << 12)	/* 0.12, high if the CA has a message, and again for what its header named. At rest it is low, between front.h's two messages high */
#define CA_RELEASE	(1u << 17)	/* 3.17, high while the CA is busy with a photo. Sony's log calls it InRel */
#define CA_LIGHT	(1u << 16)	/* 0.16, high from before the light until the second curtain has closed */

#define SHUTTER_LEAST	244		/* us, 1/4000 s as photographers count it */
#define SHUTTER_MOST	30000000
#define SHUTTER_PROVED	8000000		/* us. Longer ones are tried on a PC only */
static unsigned int shutter_longest = SHUTTER_PROVED;	/* photos with more light than that have the electronic shutter */
#define SHUTTER_TV(tv)	(4096 + 256 * (tv))	/* 1/2^tv s */
#define SHUTTER_READS	67000		/* us. So long the sensor was read in all three recorded photos */
#define CA_PERIOD	50000		/* us from one CA_STATE to the next while the light falls in */

/* How long a pin may stay high, in us and without the time of the light. The CA gives up after 29 s by itself. */
enum { S2REQ, READY, READS, PINS };
static const struct { unsigned int bank, bit, most; } shutter_pin[PINS] = {
	{ PIN_BANK(10), 1u << 3, 1000000 },	/* the photo is wanted. Sony: 23 ms at 1/160 s. If it goes low in a time over 1/16 s, the light ends there */
	{ PIN_BANK(7), 1u << 15, 1000000 },	/* the sensor is ready for the light. Sony: 24 ms */
	{ PIN_BANK(7), 1u << 13, 300000 },	/* the sensor is being read. Sony: 67 ms */
};

/* What the CA says or asks for, in this order. Its program has these in a table at 0x28bd8, tools/shutter_check.py compares them. */
enum { CA_START, CA_SETTING, CA_LENS, CA_PUPIL, CA_DEFOCUS, CA_LIGHT_END, CA_CAPTURE, CA_STATE, CA_STATE_2, CA_BALANCE, CA_PLAIN, CA_PRE_START = CA_PLAIN, CA_PRE_LEVEL, CA_PRE_ON, CA_MAIN_LEVEL, CA_STEPS };
enum { GET = 1, SEND, BOTH };	/* as the port counts them */
static const struct { unsigned char kind, number, way; unsigned short size; } ca_steps[CA_STEPS] = {
	{ 3, 0, GET, 7 }, { 3, 1, SEND, 22 }, { 3, 2, GET, 75 }, { 3, 10, GET, 2 }, { 3, 11, SEND, 210 },
	{ 3, 3, GET, 2 }, { 3, 5, GET, 336 }, { 5, 4, BOTH, 256 }, { 5, 4, BOTH, 256 }, { 3, 12, GET, 6 },
	{ 3, 6, GET, 16 }, { 3, 7, SEND, 4 }, { 3, 9, GET, 2 }, { 3, 8, SEND, 10 },	/* only with the flash, between CA_SETTING and CA_LENS */
};
static const unsigned char flash_order[] = { CA_START, CA_SETTING, CA_PRE_START, CA_PRE_LEVEL, CA_PRE_ON };

/* How strong the flash is: 8 to a stop, more is more light, 16 is the zero of Sony's scale. The computation in Sony's program ends at 0 and 128. Never more: the CA would empty the whole capacitor in one pulse of 10 ms. */
#define LEVEL_MOST	128
#define LEVEL_SONY	26		/* of the pre-flash in all four recorded photos */
#define FLASH_LEAST	6207		/* us. With less time the second curtain covers a part of the picture when the flash fires */

struct shutter {
	unsigned int time;		/* us */
	unsigned short tv, av;		/* for the CA */
	unsigned char got[CA_STEPS][336];
	unsigned int since[PINS], high;	/* the pins that are high, and from when on */
	unsigned int last;		/* the end of the last transfer */
	int turned;			/* CA_WANTS was low since then */
	int flash;			/* 0: none, 1: with the flash, 2: and the CA has its first messages */
	unsigned int asked;		/* how many of flash_order are done */
	unsigned char pre, level;
	unsigned int states;		/* how often the CA has asked for the state during the light */
	int next, until, named;		/* shutter_talk: the message that comes now, and the last one. -1: it has nothing to say. named: the CA has said what it wants */
	unsigned int light, dark;	/* when the light began and when the second curtain had closed, now_us() */
};

/* time in us. aperture as in light.h, it has to be one that the lens has. */
static int shutter_set(struct shutter *s, unsigned int time, int aperture)
{
	int tv;

	if (time < SHUTTER_LEAST || time > SHUTTER_MOST || aperture < 0 || aperture > 10 * STOP)
		return -1;
	*s = (struct shutter){ .time = time, .next = -1 };
	tv = ((stops(1000000) - stops(time)) * 43691 + 32768) >> 16;	/* 256 to a stop, not 384 */
	s->tv = SHUTTER_TV(0) + tv > SHUTTER_TV(12) ? SHUTTER_TV(12) : SHUTTER_TV(0) + tv;	/* never 0, that would hold the shutter open */
	s->av = 4096 + ((aperture * 43691 + 32768) >> 16);
	return 0;
}

/* Makes a photo of shutter_set() one with the flash. */
static int shutter_flash(struct shutter *s, unsigned int pre)
{
	if (s->time < FLASH_LEAST || pre > LEVEL_MOST)
		return -1;
	s->flash = 1;
	s->asked = 0;
	s->pre = pre;
	s->level = 0;		/* the least, until shutter_level says more */
	return 0;
}

static int shutter_level(struct shutter *s, unsigned int level)
{
	if (level > LEVEL_MOST)
		return -1;
	s->level = level;
	return 0;
}

/* The only place where a level goes into a message. The talk has to go on whatever happens, so a wrong one becomes the least. */
static void ca_level(unsigned char *out, unsigned int level)
{
	*out = level <= LEVEL_MOST ? level : 0;
}

static void shutter_pin_set(struct shutter *s, int pin, int high)
{
	wr(shutter_pin[pin].bank + (high ? PIN_HIGH : PIN_LOW), shutter_pin[pin].bit);
	s->since[pin] = now_us();
	s->high = (s->high & ~(1u << pin)) | (unsigned int)high << pin;
}

/* The port has a clock during a transfer only. Without it nothing is sent, and what is read means nothing. */
static void ca_clock(int on)
{
	if (on) {
		wr(0xf2a300b4, 0x4000);
		wr(0xf2a30034, 0x8000000);
		(void)rd(0xf2a30030);	/* it is on */
	} else {
		(void)rd(CA_PORT);	/* the port has everything */
		wr(0xf2a30038, 0x8000000);
	}
}

/* Safe at any time, also twice */
static void shutter_let_go(struct shutter *s)
{
	for (int pin = 0; pin < PINS; pin++)
		shutter_pin_set(s, pin, 0);
	wr(PIN_BANK(5) + PIN_HIGH, CA_SELECT);
	ca_clock(1);
	wr(CA_PORT, 0x98000000);
	wr(CA_PORT, 0x18000000);
	wr(CA_PORT + 0x10, 0);
	ca_clock(0);
}

static int shutter_failed(struct shutter *s, const char *what, unsigned int a, unsigned int b)
{
	printf("shutter: %s, %x %x\n", what, a, b);
	shutter_let_go(s);
	return -1;
}

static int shutter_pins(struct shutter *s, unsigned int now)
{
	for (int pin = 0; pin < PINS; pin++)
		if (s->high >> pin & 1 && now - s->since[pin] > shutter_pin[pin].most + (pin == READS ? 0 : s->time))
			return shutter_failed(s, "a pin was high for too long", pin, now - s->since[pin]);
	return 0;
}

/* Wait until some bits of a register are all set or all clear. */
static int shutter_wait(struct shutter *s, const char *what, unsigned int at, unsigned int bits, int set, unsigned int most)
{
	unsigned int from = now_us(), v, t;

	while (((v = rd(at)) & bits) != (set ? bits : 0)) {
		t = now_us();
		if (shutter_pins(s, t))
			return -1;
		if (t - from > most)
			return shutter_failed(s, what, at, v);
	}
	return 0;
}

static void ca_look(struct shutter *s)
{
	if (!(rd(PIN_BANK(0) + PIN_IN) & CA_WANTS))
		s->turned = 1;
}

/* One message, in pieces of 128 bytes. The CA stays selected until the last one has ended. */
static int ca_message(struct shutter *s, int way, const unsigned char *out, unsigned char *in, unsigned int size)
{
	static const unsigned int setup[][2] = {
		{ 0x14, 0x2000000 }, { 0x18, 0 }, { 0x1c, 0x6000000 }, { 0x20, 0 }, { 0x24, 0x1000000 }, { 0x28, 0 }, { 0x2c, 0 }, { 0x30, 0x1000000 }, { 0x34, 0 }, { 0x38, 0 }, { 0x3c, 0 }, { 0x10, 0x1000000 },
	};
	unsigned int pins = PIN_BANK(5), piece, v;

	/* Sony takes the rising edge. A high pin alone can still be the one of the message before. */
	while (now_us() - s->last < (s->turned ? CA_GAP : CA_TURN))
		ca_look(s);
	if (shutter_wait(s, "the CA has no message", PIN_BANK(0) + PIN_IN, CA_WANTS, 1, s->high >> READY & 1 ? s->time + 500000 : s->flash ? 500000 : 200000))	/* it waits up to 300 ms for the signal of the pre-flash */
		return -1;
	wr(pins + 0x34, CA_SELECT);	/* a plain pin, an output */
	wr(pins + 0x04, CA_SELECT);
	wr(pins + 0x28, CA_SELECT);
	wr(pins + 0x2048, CA_SELECT);
	wr(pins + 0x2054, CA_SELECT);
	ca_clock(1);
	wr(CA_PORT, 0x98000000);
	wr(CA_PORT, 0x58000000);
	wr(CA_PORT + 0x4c, 0);
	wr(CA_PORT, 0x18000000);
	wr(CA_PORT + 0x04, 0);
	wr(CA_PORT + 0x08, rd(CA_PORT + 0x08) & 0xff000000);	/* Sony writes the last size back here, one too small in the second. Both get their value below */
	wr(CA_PORT + 0x0c, (rd(CA_PORT + 0x0c) & 0xff000000) - 0x1000000);
	for (unsigned int i = 0; i < sizeof(setup) / sizeof(*setup); i++)
		wr(CA_PORT + setup[i][0], setup[i][1]);
	for (; size; size -= piece, out += piece, in += piece) {
		piece = size < CA_PIECE ? size : CA_PIECE;
		wr(CA_PORT + 0x08, 0);
		if (way & SEND) {
			wr(CA_PORT + 0x08, 0);
			for (unsigned int i = 0; i < piece; i += 4) {
				v = 0;
				for (unsigned int k = 0; k < 4 && i + k < piece; k++)
					v |= (unsigned int)out[i + k] << 8 * k;
				wr(CA_BUFFER + i, v);
			}
		}
		wr(pins + PIN_LOW, CA_SELECT);
		wr(CA_PORT, 0x98000000);
		wr(CA_PORT, 0x58000000);
		wr(CA_PORT + 0x04, (unsigned int)way << 28);
		wr(CA_PORT + 0x0c, (piece - 1) << 24);
		wr(CA_PORT + 0x40, 0xff000000);
		wr(CA_PORT, 0x38000000);
		if (shutter_wait(s, "the port does not end", CA_PORT, CA_BUSY, 0, 10000))
			return -1;
		v = rd(CA_PORT);
		if (v & CA_WRONG)
			return shutter_failed(s, "the port reports an error", v, size);
		s->turned = 0;
		ca_look(s);
		wr(CA_PORT, 0x98000000);
		for (unsigned int i = 0; way & GET && i < piece; i++)
			in[i] = rd(CA_BUFFER + (i & ~3u)) >> 8 * (i & 3);
	}
	wr(pins + PIN_HIGH, CA_SELECT);
	wr(CA_PORT, 0x18000000);
	wr(CA_PORT + 0x10, 0);
	ca_clock(0);
	s->last = now_us();
	return 0;
}

/* The sum of a state frame, over all but its last two bytes */
static unsigned int ca_sum(const unsigned char *frame)
{
	unsigned int sum = 0xffff;

	for (int i = 0; i < CA_PIECE - 2; i++) {
		sum ^= (unsigned int)frame[i] << 8;
		for (int k = 0; k < 8; k++)
			sum = (sum << 1 ^ (sum & 0x8000 ? 0x1021 : 0)) & 0xffff;
	}
	return sum;
}

/* The state that this side sends after a photo, in two frames, as it was in the recordings: without the flash, and with it up. That one lets the CA charge it again. flash.h says what is in it. */
static void ca_state(unsigned char *out, int flash)
{
	static const unsigned char parts[3][64] = {
		{ [0] = 0x21, [49] = 0x02, [51] = 0xff, [52] = 0x01, [61] = 0x01 },
		{ 0x31, 0, 60, 0,	0x03, 12, 0, 0, 7, 1, 1, 0, 6, 0, 0, 0, 1, 1, 2, 0,	0x06, 4, 0, 0, 4, 0, 0x65, 2,	0x08, 12, 0, 0, 7, 0, 0, 0, 0, 0, 0x28, 0x28, 0x48, 0x6b, 0, 0,
			0x0a, 8, 0, 0, 0, 0x21, 0, 0, 0, 0, 0, 0,	0x12, 4, 0, 0, 1, 1, 1, 0x35 },
		{ 0x31, 0, 60, 0,	0x03, 12, 0, 0, 0, 1, 1, 0, 6, 0, 0, 0, 1, 1, 2, 0,	0x06, 4, 0, 0, 4, 0, 0x84, 2,	0x08, 12, 0, 0, 7, 0x80, 0, 0, 0, 0, 0x28, 0x3e, 0x58, 0x66, 0, 0,
			0x0a, 8, 0, 0, 4, 0x21, 0, 0, 0, 0, 0, 0,	0x12, 4, 0, 0, 1, 1, 1, 0x35 },
	};

	for (int n = 0; n < 2; n++, out += CA_PIECE) {
		unsigned int sum;

		for (int i = 0; i < CA_PIECE - 2; i++)
			out[i] = i < 64 ? parts[n && flash ? 2 : n][i] : 0;
		sum = ca_sum(out);
		out[CA_PIECE - 2] = sum;
		out[CA_PIECE - 1] = sum >> 8;
	}
}

static int ca_is(const unsigned char *head, int n)
{
	return head[0] == 0xf0 && head[1] == ca_steps[n].kind && head[2] == ca_steps[n].number && head[3] == ca_steps[n].way && (head[4] | head[5] << 8) == ca_steps[n].size;
}

/* The CA leads: it names a message in 8 bytes, then the message goes one way or the other. Only the one that has to come now is answered, or another one that may come first. Returns which it was. */
static int ca_named(struct shutter *s, int n, int other)
{
	static const unsigned char out[8];
	unsigned char head[8] = { 0 };

	if (ca_message(s, BOTH, out, head, 8))
		return -1;
	if (ca_is(head, n))
		return n;
	if (ca_is(head, other))
		return other;
	return shutter_failed(s, "the CA wants something else", n, (unsigned int)head[0] << 24 | head[1] << 16 | head[2] << 8 | head[3]);
}

static int ca_answer(struct shutter *s, int n)
{
	unsigned char out[336] = { 0 };
	int way = ca_steps[n].way;

	if (n == CA_SETTING) {
		static const unsigned char setting[22] = { [1] = 2 /* the first curtain is electronic */, [7] = 26, [10] = 0xc5, 0x0e, [13] = 0x40, [19] = 0x90 };

		for (int i = 0; i < 22; i++)
			out[i] = setting[i];
		if (s->flash)
			out[1] = 0x96;	/* and the flash fires */
		out[2] = s->tv;
		out[3] = s->tv >> 8;
		out[4] = s->av;
		out[5] = s->av >> 8;
	} else if (n == CA_PRE_LEVEL) {
		for (int i = 1; i < 4; i++)	/* for the built-in flash and two on the shoe, which this camera does not have */
			ca_level(out + i, s->pre);
	} else if (n == CA_MAIN_LEVEL) {
		ca_level(out + 1, s->level);
		out[4] = s->tv;
		out[5] = s->tv >> 8;
		out[6] = s->av;
		out[7] = s->av >> 8;
		out[9] = 11;	/* as recorded, the same in all four photos. Probably how much of the light is not from the flash */
	} else if (way == BOTH) {
		ca_state(out, s->flash);
	}
	return ca_message(s, way, out, s->got[n], ca_steps[n].size);
}

static int ca_step(struct shutter *s, int n)
{
	return ca_named(s, n, n) < 0 ? -1 : ca_answer(s, n);
}

/* 1 if the CA is at rest: then the idle messages may run, or a photo may begin. Sony waits for the same after a photo, it took 160 ms from the last message. */
static int shutter_rested(void)
{
	return !(rd(PIN_BANK(0) + PIN_IN) & (CA_LIGHT | CA_WANTS)) && !(rd(PIN_BANK(3) + PIN_IN) & CA_RELEASE);
}

static int shutter_wanted(struct shutter *s)
{
	if (s->tv < SHUTTER_TV(-5) || s->tv > SHUTTER_TV(12) || s->av < 4096)
		return shutter_failed(s, "no time or aperture", s->tv, s->av);
	if (!shutter_rested())
		return shutter_failed(s, "the CA is not at rest", rd(PIN_BANK(0) + PIN_IN), rd(PIN_BANK(3) + PIN_IN));
	s->last = now_us();
	s->turned = 1;
	shutter_pin_set(s, S2REQ, 1);
	return 0;
}

static int shutter_flash_step(struct shutter *s)
{
	if (s->flash == 1) {
		if (shutter_wanted(s))
			return -1;
		s->flash = 2;
	}
	if (ca_step(s, flash_order[s->asked]))
		return -1;
	if (!s->asked && s->got[CA_START][0])	/* now, while nothing has begun */
		return shutter_failed(s, "the CA refuses", s->got[CA_START][0], 0);
	return ++s->asked < sizeof(flash_order);
}

/* From now on shutter_talk() has these messages to say. */
static void shutter_says(struct shutter *s, int next, int until)
{
	s->next = next;
	s->until = until;
	s->named = 0;
}

static int shutter_begin(struct shutter *s)
{
	if (s->flash && (s->flash != 2 || s->asked != sizeof(flash_order)))
		return shutter_failed(s, "the flash is not prepared", s->flash, s->asked);
	if (!s->flash && shutter_wanted(s))
		return -1;
	shutter_says(s, s->flash ? CA_MAIN_LEVEL : CA_START, CA_DEFOCUS);
	return 0;
}

/* Goes on with the talk if the CA is ready for the next message, which takes up to 0.6 ms. Never waits for the CA. */
static int shutter_talk(struct shutter *s)
{
	unsigned int now;
	int said;

	if (s->next < 0)
		return 0;
	ca_look(s);
	now = now_us();
	if (now - s->last < (s->turned ? CA_GAP : CA_TURN) || !(rd(PIN_BANK(0) + PIN_IN) & CA_WANTS)) {
		if (shutter_pins(s, now))
			return -1;
		return now - s->last < 500000 ? 1 : shutter_failed(s, "the CA has no message", s->next, s->named);
	}
	if (!s->named) {
		s->named = 1;
		return ca_named(s, s->next, s->next) < 0 ? -1 : 1;
	}
	s->named = 0;
	said = s->next;
	if (ca_answer(s, said))
		return -1;
	s->next = said == s->until ? -1 : said == CA_MAIN_LEVEL ? CA_LENS : said + 1;
	if (said == CA_DEFOCUS && s->got[CA_START][0])
		return shutter_failed(s, "the CA refuses", s->got[CA_START][0], 0);
	return s->next >= 0;
}

/*
 * In a time over 1/16 s the CA asks for the state while the light falls in, and waits for the answer without a limit (its program at 0x191c6). Sony's software answers with the frames that it sends after the photo, too.
 * It asks time / CA_PERIOD - 1 times at most, and not at all below 150 ms. The limit here is a bit higher, because its time is not exactly ours. The limits of the pins end a talk that takes too long.
 */
static int ca_light_end(struct shutter *s, unsigned int most)
{
	int n;

	while ((n = ca_named(s, CA_LIGHT_END, s->states < most ? CA_STATE : CA_LIGHT_END)) == CA_STATE) {
		if (ca_answer(s, n))
			return -1;
		s->states++;
	}
	return n < 0 ? -1 : ca_answer(s, n);
}

static int shutter_light(struct shutter *s)
{
	unsigned int most = s->tv < SHUTTER_TV(4) ? s->time / CA_PERIOD + 2 : 0;
	int failed;

	shutter_pin_set(s, READY, 1);
	failed = shutter_wait(s, "the CA does not begin", PIN_BANK(0) + PIN_IN, CA_LIGHT, 1, 500000);
	s->light = now_us();
	failed = failed || ca_light_end(s, most);
	if (!failed)
		shutter_pin_set(s, S2REQ, 0);
	if (most)
		printf("shutter: the CA asked for the state %u times in %u us of light\n", s->states, s->time);
	return failed ? -1 : 0;
}

static int shutter_dark(struct shutter *s)
{
	int failed = shutter_wait(s, "the CA does not end", PIN_BANK(0) + PIN_IN, CA_LIGHT, 0, 200000);

	s->dark = now_us();
	return failed;
}

static int shutter_read(struct shutter *s)
{
	shutter_pin_set(s, READS, 1);
	shutter_pin_set(s, READY, 0);
	s->last = now_us();	/* the CA has 0.5 s from here for its next message */
	shutter_says(s, CA_CAPTURE, CA_BALANCE);
	return 0;
}

static int shutter_end(struct shutter *s)
{
	if (s->next >= 0)
		return shutter_failed(s, "the talk is not over", s->next, s->named);
	shutter_pin_set(s, READS, 0);
	return 0;
}

/* Goes on with a talk whose picture is lost, from wherever it is: the pins that are high say how far that is. The CA hears and sees the same as in a good photo, so the light falls in for its time and the lines have theirs.
 * Returns 1 as long as there is more, and 0 if nothing is left to say, also after shutter_failed(): what the CA waits for then is not known. */
static int shutter_finish(struct shutter *s)
{
	if (!s->high)
		return 0;
	if (s->next >= 0)
		return shutter_talk(s) < 0 ? -1 : 1;
	if (s->high >> S2REQ & 1)
		return shutter_light(s) ? -1 : 1;
	if (s->high >> READY & 1)
		return shutter_dark(s) || shutter_read(s) ? -1 : 1;
	return now_us() - s->since[READS] < SHUTTER_READS ? 1 : shutter_end(s);
}
