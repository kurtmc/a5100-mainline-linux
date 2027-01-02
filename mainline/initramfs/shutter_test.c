/*
 * A test of shutter.h and flash.h on a PC, with a CA that only exists here. It says what the real one said in the recording, and only when this side has done what it waits for.
 * shutter_test photo TIME APERTURE [PRE MAIN]	prints every write: "address value", TIME in us, APERTURE as in light.h. With the flash: how strong the pre-flash and the flash are
 * shutter_test faults			the CA stops, refuses or lies at each place. Every time all pins have to be low again, and soon
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned int clock_us;
static void (*wr_seen)(unsigned int addr, unsigned int v);	/* for overlap_test.c */
static unsigned int rd(unsigned int addr);
static void wr(unsigned int addr, unsigned int v);
static unsigned int now_us(void) { return clock_us++; }

static int quiet;
#define printf(...) (quiet ? 0 : printf(__VA_ARGS__))
#include "flash.h"
#undef printf

/* What this side has done, and where the CA is */
static unsigned int pin_out[16], port[32], buffer[32], sent[32], busy_until, light_from, light_to, dark_said, raised[PINS], longest[PINS];
static int step, header, done, flash, pre_on, signalled, fired, latched, missed, talk, loud, wrong, selected, clocked;	/* clocked: the port has its clock. On the camera nothing works without it */
/* The order of the messages, without the flash and with it */
static const unsigned char orders[2][CA_STEPS] = { { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 }, { 0, 1, CA_PRE_START, CA_PRE_LEVEL, CA_PRE_ON, CA_MAIN_LEVEL, 2, 3, 4, 5, 6, 7, 8, 9 } };
#define LAST	(flash ? CA_STEPS : CA_PLAIN)
/* A fault: the CA is silent from this step on (0 to 13), sends another header at a step (OTHER + 0 to 13), or one of the others. */
enum { SILENT, OTHER = 20, NEVER_BEGINS = 40, NEVER_ENDS, PORT_STAYS, PORT_ERROR, REFUSES, IN_A_PHOTO, SECOND_IDLE, FAULTS,
	/* These are for the flash only. The CA has asked for the flash too often lately, or it is down: it says nothing and does not fire. It does not get the signal: it goes on after 300 ms. */
	NO_FIRE, NO_SIGNAL };
static int fault = -1;
/* The questions for the state while the light falls in. asks: how many, or -1: as many as the real CA has. ask_pause: us between two of them. ask_late: the last one comes so long after the light's time. ask_lie: what is wrong in the header of the last one. */
enum { LIE_NUMBER = 1, LIE_WAY, LIE_SIZE, LIE_SILENT /* a good header, and then nothing */ };
static int asks = -1, ask_lie;
static unsigned int ask_pause = CA_PERIOD, ask_late, ask_at, asks_now, questions, states;
static unsigned char state_first[2 * CA_PIECE];
static unsigned int unit[4], levels[2], signals, last_half, light_at, flash_pre = 26, flash_main = 22, stall, stall_after, frame;
/* How long the CA needs after a transfer: until its pin goes low, and until it is ready and the pin is high again. A CA that looks ready but is not counts as wrong. */
static unsigned int turn_low, turn_ready;

static int is_high(int pin) { return !!(pin_out[(shutter_pin[pin].bank >> 8) & 15] & shutter_pin[pin].bit); }

static int light(void)
{
	return light_from && clock_us >= light_from && fault != NEVER_BEGINS && !(light_to && clock_us >= light_to && fault != NEVER_ENDS);
}

/* As the program of the real CA counts them (0x1936c), for a time in us */
static unsigned int asks_of(unsigned int time)
{
	unsigned int n = time / CA_PERIOD;

	return time <= 62500 || n <= 2 ? 0 : n - 2 + (time % CA_PERIOD >= 10000);
}

/* Which message is the CA's next one? */
static int ca_next(void)
{
	int n = orders[flash][step < LAST ? step : 0];

	return n == CA_LIGHT_END && questions < asks_now ? CA_STATE : n;
}

/* Does the CA have a message now, and is it ready for it? */
static int ca_wants(void)
{
	int n = ca_next();

	if (step >= LAST || step == fault || (busy_until && clock_us - busy_until < turn_ready))
		return 0;
	if (n == CA_MAIN_LEVEL && !header && !signalled)	/* it waits for the signal of the pre-flash */
		return clock_us - pre_on > 300000 && (missed = 1);
	if (n <= CA_DEFOCUS || n >= CA_PLAIN)
		return is_high(S2REQ);
	if (n == CA_STATE && questions < asks_now)
		return dark_said && clock_us >= ask_at && !(header && ask_lie == LIE_SILENT);
	if (n == CA_LIGHT_END)
		return dark_said && clock_us >= dark_said && fault != NEVER_BEGINS;
	return is_high(READS) && !light();
}

static unsigned int rd(unsigned int addr)
{
	unsigned int v = 0;

	clock_us++;
	wrong += addr >= CA_PORT && addr < CA_BUFFER + CA_PIECE && clocked != 3;
	if (addr == PIN_BANK(3) + PIN_IN)
		v = (step || header || fault == IN_A_PHOTO ? CA_RELEASE : 0) | 1u << 26;	/* the other bits as read on the camera */
	else if (addr == PIN_BANK(0) + PIN_IN)
		v = (light() ? CA_LIGHT : 0) | (ca_wants() || fault == SECOND_IDLE || (busy_until && clock_us < busy_until + turn_low) ? CA_WANTS : 0) | (0x6d0f & ~CA_WANTS);
	else if (addr >= CA_BUFFER && addr < CA_BUFFER + CA_PIECE)
		v = buffer[(addr - CA_BUFFER) / 4];
	else if (addr == CA_PORT)
		v = port[0] | (clock_us < busy_until || fault == PORT_STAYS ? CA_BUSY : 0) | (fault == PORT_ERROR ? CA_WRONG : 0);
	else if (addr > CA_PORT && addr < CA_BUFFER)
		v = port[(addr - CA_PORT) / 4 & 31];
	else if (addr == 0xf2a30030)
		v = clocked == 3 ? 0x8000000 : 0;
	else
		wrong++;
	return v;
}

static void ca_talks(void)
{
	unsigned char b[CA_PIECE] = { 0 };
	unsigned int size = (port[3] >> 24) + 1;
	int n = ca_next(), asking = n == CA_STATE && questions < asks_now, state = n == CA_STATE || n == CA_STATE_2, lie = asking && questions + 1 == asks_now ? ask_lie : 0;

	if (!selected || (!done && !ca_wants()))	/* it asks for a message, not for each piece */
		wrong++;
	if (!header) {
		b[0] = 0xf0, b[1] = ca_steps[n].kind, b[2] = ca_steps[n].number, b[3] = ca_steps[n].way, b[4] = ca_steps[n].size, b[5] = ca_steps[n].size >> 8;
		if (fault == OTHER + step)
			b[2] ^= 1;
		b[2] ^= lie == LIE_NUMBER;
		b[3] ^= lie == LIE_WAY;
		b[4] ^= lie == LIE_SIZE;
		wrong += size != 8 || port[1] >> 28 != BOTH;
		header = 1;
		done = 0;
	} else {
		if (n == CA_START)
			b[0] = fault == REFUSES, b[1] = 0x40;
		wrong += port[1] >> 28 != ca_steps[n].way || (int)size != (ca_steps[n].size - done < CA_PIECE ? ca_steps[n].size - done : CA_PIECE);
		if (n == CA_SETTING)
			memcpy(sent, buffer, 24);
		if (n == CA_PRE_LEVEL) {
			const unsigned char *in = (const unsigned char *)buffer;

			wrong += in[0] || in[1] != in[2] || in[1] != in[3] || in[1] > 128;
			levels[0] = in[1];
		}
		if (n == CA_MAIN_LEVEL) {
			const unsigned char *in = (const unsigned char *)buffer;

			wrong += in[0] || in[2] || in[3] || in[8] || in[9] != 11 || in[1] > 128 || memcmp(in + 4, (const unsigned char *)sent + 2, 4);
			levels[1] = in[1];
		}
		if (state && done)
			wrong += !(buffer[12] & FLASH_MAY_CHARGE) == !!flash;
		if (state && !states)
			memcpy(state_first + done, buffer, CA_PIECE);
		else if (state)		/* the last ones are compared with the recording */
			wrong += !!memcmp(state_first + done, buffer, CA_PIECE);
		done += size;
		states += state && done >= ca_steps[n].size;
		if (done >= ca_steps[n].size && asking) {
			header = done = 0;
			if (++questions < asks_now)
				ask_at += ask_pause;
			if (questions + 1 == asks_now && ask_late)
				ask_at = light_from + 7130 + talk + ask_late;
			if (dark_said < clock_us + 700)
				dark_said = clock_us + 700;
		} else if (done >= ca_steps[n].size) {
			header = done = 0, step++;
			if (n == CA_PRE_ON)
				pre_on = clock_us;
		}
	}
	if (port[1] >> 28 & GET)
		memcpy(buffer, b, sizeof(b));
	busy_until = clock_us + size * 5 / 4 + 8;
	port[2] = (size - 1) << 24;
}

static void wr(unsigned int addr, unsigned int v)
{
	int n = orders[flash][step < LAST ? step : 0], bank = addr >> 8 & 15, was_wanted = is_high(S2REQ), was_reading = is_high(READS);

	clock_us++;
	if (loud)
		printf("%08x %x\n", addr, v);
	if (wr_seen)
		wr_seen(addr, v);
	wrong += addr >= CA_PORT && addr < CA_BUFFER + CA_PIECE && clocked != 3;
	if (addr == 0xf2a300b4 && v == 0x4000) {
		clocked |= 1;
	} else if ((addr == 0xf2a30034 || addr == 0xf2a30038) && v == 0x8000000) {
		clocked = (clocked & 1) | (addr == 0xf2a30034) << 1;
	} else if (addr >= CA_BUFFER && addr < CA_BUFFER + CA_PIECE) {
		buffer[(addr - CA_BUFFER) / 4] = v;
	} else if (addr >= CA_PORT && addr < CA_BUFFER) {
		port[(addr - CA_PORT) / 4] = v;
		if (addr == CA_PORT && v & CA_BUSY) {
			port[0] &= ~CA_BUSY;
			ca_talks();
		}
	} else if (addr >> 12 == 0xf2910 && (addr & 0xff) == PIN_HIGH) {
		pin_out[bank] |= v;
	} else if (addr >> 12 == 0xf2910 && (addr & 0xff) == PIN_LOW) {
		pin_out[bank] &= ~v;
	} else if (addr >= SIGNAL && addr < SIGNAL + 16) {
		unit[(addr - SIGNAL) / 4] = v;
	} else if ((addr & ~0x2050u) >> 8 != 0xf29105) {
		wrong++;
	}
	if (selected && pin_out[5] & CA_SELECT && done && fault < 0)	/* let go in the middle of a message */
		wrong++;
	selected = !(pin_out[5] & CA_SELECT);
	for (int pin = 0; pin < PINS; pin++) {
		if (is_high(pin) && !raised[pin])
			raised[pin] = clock_us;
		if (raised[pin] && clock_us - raised[pin] > longest[pin])
			longest[pin] = clock_us - raised[pin];
		if (!is_high(pin))
			raised[pin] = 0;
	}
	if (fault < 0 && light() && ((was_wanted && !is_high(S2REQ) && (n <= CA_LIGHT_END || n >= CA_PLAIN)) || (!was_reading && is_high(READS))))
		wrong++;	/* the light is cut short, or the sensor is read while it is still open */
	if (is_high(READY) && !light_from) {	/* the times of the recording */
		light_from = clock_us + 350;
		dark_said = light_from + 7130 + talk + 700;
		ask_at = light_from + 7130 + (asks_now == 1 && ask_late ? talk + ask_late : ask_pause + 9000);
	}
	if (light_from && n > CA_LIGHT_END && n < CA_PLAIN && !is_high(S2REQ) && !light_to)
		light_to = clock_us + 3900;
}

/* Live view: a sync every 20 ms, and the sync unit takes what was written at the next one. The signal comes at the end of the frame after that. */
static void live(struct shutter *s, struct signal *wire)
{
	clock_us += 40;
	for (; frame < clock_us / SIGNAL_FRAME; frame++) {	/* the end of this one */
		if (latched)
			signals++, last_half = frame & 1, light_at = latched & 0xffff;
		if (latched && pre_on && !signalled && fault != NO_SIGNAL && frame * SIGNAL_FRAME + SIGNAL_FROM - pre_on <= 300000) {
			signalled = 1;
			fired = fault != NO_FIRE;
		}
		latched = (unit[0] & 0x1001) == 0x1001 && unit[1] == 0x7114 && unit[3] > unit[2] ? unit[2] | (unit[3] - unit[2]) << 16 : 0;
	}
	if (signal_step(wire, clock_us / SIGNAL_FRAME & 1, clock_us % SIGNAL_FRAME + stall) == SIGNAL_ON && stall_after)
		clock_us += stall_after, stall_after = 0;
	ca_look(s);
}

/* The part before the photo, as serve.c does it: the messages, the signal, and then the level. -1 if the CA has let this side down. */
static int before(struct shutter *s, unsigned int pre, unsigned int level)
{
	struct signal wire = { 0 };
	int r;

	if (shutter_flash(s, pre))
		return 2;
	signal_off();
	while ((r = shutter_flash_step(s)) > 0)
		;
	if (r)
		return -1;
	for (unsigned int begin = clock_us; wire.state != SIGNAL_OVER && clock_us - begin < 200000;)
		live(s, &wire);
	if (wire.state == SIGNAL_ON)
		signal_off();
	for (int i = 0; i < 1200; i++)	/* live view looks at the light */
		live(s, &wire);
	if (level > LEVEL_MOST)
		s->level = level;	/* what must never happen */
	else
		shutter_level(s, level);
	return 0;
}

static int talks(struct shutter *s)
{
	int r;

	while ((r = shutter_talk(s)) > 0)
		;
	return r;
}

/* The picture is read meanwhile. No call may take longer than the longest message, about 0.6 ms: the units that write the picture need their answers. */
static int reads(struct shutter *s, unsigned int us)
{
	unsigned int begin = clock_us, from = begin;
	int r;

	while ((r = shutter_talk(s)) > 0) {
		wrong += clock_us - from > 1200;	/* every access counts as 1 us here, that is slower than the camera */
		from = clock_us;
	}
	if (clock_us - begin < us)
		clock_us = begin + us;
	return r;
}

/* The picture is lost after so many steps, and shutter_finish() has to say the rest. The first four are the calls up to shutter_read(), each one behind them asks once whether the CA has something to say. -1: a good photo */
static int lost = -1;

static int loses(struct shutter *s)
{
	int r = 0;

	for (int i = 0; i < lost && !r; i++)
		r = i == 0 ? talks(s) : i == 1 ? shutter_light(s) : i == 2 ? shutter_dark(s) : i == 3 ? shutter_read(s) : shutter_talk(s) < 0;
	while (!r && (r = shutter_finish(s)) > 0)
		r = 0;
	return !!r;
}

static int run(struct shutter *s, unsigned int time, int aperture)
{
	memset(pin_out, 0, sizeof(pin_out));
	memset(port, 0, sizeof(port));
	memset(raised, 0, sizeof(raised));
	memset(longest, 0, sizeof(longest));
	port[0] = 0x18000000, port[2] = 0x7f000000, port[3] = 0x7f000000;	/* the last message before the photo had 128 bytes */
	pin_out[5] = CA_SELECT;
	clock_us = 1000;
	busy_until = light_from = light_to = dark_said = 0;
	step = header = done = wrong = pre_on = signalled = fired = latched = missed = signals = light_at = 0;
	questions = states = 0;
	asks_now = asks < 0 ? asks_of(time) : (unsigned int)asks;
	levels[0] = levels[1] = ~0u;
	frame = 0;
	memset(unit, 0, sizeof(unit));
	talk = time;
	if (shutter_set(s, time, aperture))
		return 2;
	if (flash && (step = 0, before(s, flash_pre, flash_main)))
		return 1;
	if (lost >= 0)
		return shutter_begin(s) || loses(s);
	return shutter_begin(s) || talks(s) || shutter_light(s) || shutter_dark(s) || shutter_read(s) || reads(s, 67000) || shutter_end(s);
}

static void seal(unsigned char *f)
{
	unsigned int sum = ca_sum(f);

	f[CA_PIECE - 2] = sum;
	f[CA_PIECE - 1] = sum >> 8;
}

/* The reader of the state frames: right on the recorded frame, and never outside of a broken one */
static int state_bad(void)
{
	unsigned char f[2 * CA_PIECE], *g = malloc(CA_PIECE);	/* the sanitizer sees the end of g */
	const unsigned char *d;
	int bad = 0;

	ca_state(f, 1);
	d = state_entry(f + CA_PIECE, STATE_FLASH, 12);
	bad += !d || d[0] != 7 || d[1] != 0x80 || flash_allowed(f + CA_PIECE) != 1 || ca_sum(f + CA_PIECE) != 0x3191 || ca_sum(f) != 0x05d9;	/* the sums of the recording */
	ca_state(f, 0);
	d = state_entry(f + CA_PIECE, STATE_FLASH, 12);
	bad += !d || d[0] != 7 || d[6] != 0x28 || d[9] != 0x6b;
	bad += flash_allowed(f + CA_PIECE) != 0 || flash_charger(f + CA_PIECE) != -1 || state_entry(f, STATE_FLASH, 1) || state_entry(f + CA_PIECE, STATE_FLASH, 13);
	f[CA_PIECE + 48] |= FLASH_MAY_CHARGE;
	bad += flash_allowed(f + CA_PIECE) != -1;	/* the sum is wrong now */
	seal(f + CA_PIECE);
	bad += flash_allowed(f + CA_PIECE) != 1;
	/* a frame as the CA has it: the entries 0, 1, 2, 3, 0x0a, 0x0b, 0x10 */
	memset(f, 0, CA_PIECE);
	f[0] = 0x30, f[2] = 96;
	for (int i = 4, k = 0; k < 7; k++) {
		static const unsigned char parts[7][2] = { { 0, 4 }, { 1, 4 }, { 2, 4 }, { 3, 4 }, { 0x0a, 32 }, { STATE_CHARGER, 16 }, { 0x10, 4 } };

		f[i] = parts[k][0], f[i + 1] = parts[k][1];
		if (f[i] == STATE_CHARGER)
			f[i + 4 + 12] = FLASH_CHARGES;
		i += 4 + parts[k][1];
	}
	seal(f);
	bad += flash_charger(f) != FLASH_CHARGES || state_entry(f, 0x10, 4) != f + 96 || flash_allowed(f) != 0;	/* its entry 0x0a is another one, with 32 bytes */
	for (int k = 0; k < 300000; k++) {
		for (int i = 0; i < CA_PIECE; i++)
			g[i] = rand() % 3 ? rand() % 20 : rand();
		g[0] = 0x30;
		seal(g);
		for (int number = 0; number < 32; number++)
			if ((d = state_entry(g, number, 13)) && d + 13 > g + CA_PIECE - 2)
				bad++;
	}
	free(g);
	return bad;
}

/* Photos with the flash. In every one the pre-flash fires once at most, no level is above 128, and the signal comes once, just before the picture is read. */
static int flash_bad(struct shutter *s)
{
	int bad = 0;

	flash = 1;
	for (unsigned int level = 0; level <= 128; level++) {
		flash_pre = 128 - level, flash_main = level;
		if (run(s, 9702, 1536) || wrong || s->high || step != LAST || !fired || missed || levels[0] != flash_pre || levels[1] != level || signals != 1 || last_half != 0 || light_at != 0xaec5) {
			printf("levels %u %u: wrong %d, step %d, fired %d, sent %u %u, %u signals in half %u\n", flash_pre, level, wrong, step, fired, levels[0], levels[1], signals, last_half);
			bad++;
		}
	}
	/* a level that must not exist */
	flash_pre = 26;
	for (unsigned int level = 129; level < 256; level += level < 144 ? 15 : 37) {
		flash_main = level;
		if (run(s, 9702, 1536) || wrong || levels[1] != 0)
			printf("the level %u becomes %u\n", level, levels[1]), bad++;
	}
	flash_main = 22;
	shutter_set(s, 9702, 1536);
	if (!shutter_flash(s, 129) || !shutter_level(s, 129) || !shutter_level(s, ~0u))
		printf("a level above 128 is accepted\n"), bad++;
	/* the second curtain would cover a part of the picture */
	if (run(s, FLASH_LEAST - 1, 1536) != 1 || step || longest[S2REQ])
		printf("a photo with the flash and too little time begins\n"), bad++;
	/* long ones */
	for (unsigned int t = FLASH_LEAST; t <= 2000000; t += t * 2)
		if (run(s, t, 1536) || wrong || step != LAST || s->high)
			printf("flash and %u us: wrong %d, step %d\n", t, wrong, step), bad++;
	/* this side comes late, up to more than a picture */
	for (unsigned int late = 0; late < 70000; late += 2300) {
		stall_after = late;
		if (run(s, 9702, 1536) || wrong || step != LAST || !fired || missed || unit[1] & 0x10 || signals < 1 || signals > 1 + late / SIGNAL_FRAME)
			printf("%u us late: wrong %d, step %d, fired %d, %u signals\n", late, wrong, step, fired, signals), bad++;
	}
	stall_after = 0;
	/* the CA does not fire, or gets no signal: the talk goes on to its end all the same */
	for (fault = NO_FIRE; fault <= NO_SIGNAL; fault++)
		if (run(s, 9702, 1536) || wrong || step != LAST || fired || missed != (fault == NO_SIGNAL) || s->high)
			printf("no pre-flash, %d: wrong %d, step %d, fired %d\n", fault, wrong, step, fired), bad++;
	/* live view does not run, so there is no sync */
	fault = -1;
	stall = SIGNAL_FRAME;
	if (run(s, 9702, 1536) || wrong || step != LAST || fired || signals || unit[1] & 0x10)
		printf("without live view: wrong %d, step %d, fired %d, %u signals\n", wrong, step, fired, signals), bad++;
	stall = 0;
	/* forgotten or refused steps: no photo begins */
	flash = 0;
	run(s, 9702, 1536);
	shutter_set(s, 9702, 1536);
	shutter_flash(s, 26);
	step = 0;
	stall = clock_us;
	if (shutter_begin(s) != -1 || shutter_talk(s) || step || clock_us - stall > 100)	/* at once, not after waiting for the CA */
		printf("a photo with the flash begins without its first messages\n"), bad++;
	stall = 0;
	return bad;
}

/* The CA asks for the state during the light: as often as it should, too often, late, or for something else. A photo is good or all pins are low again soon. */
static int asks_bad(struct shutter *s)
{
	static const struct { unsigned int time; int asks; unsigned int pause, late; int lie, good; } cases[] = {
		{ 500000, 0, CA_PERIOD, 0, 0, 1 }, { 500000, 1, CA_PERIOD, 0, 0, 1 }, { 500000, 8, CA_PERIOD, 0, 0, 1 }, { 30000000, 598, CA_PERIOD, 0, 0, 1 },
		{ 500000, 12, 35000, 0, 0, 1 }, { 500000, 13, 35000, 0, 0, 0 }, { 500000, 1000000, 6000, 0, 0, 0 }, { 30000000, 1000000, CA_PERIOD, 0, 0, 0 },	/* as often as the limit, once more, and without an end */
		{ 62500, 1, 20000, 0, 0, 0 },		/* in a time without questions */
		{ 500000, 1, CA_PERIOD, 300000, 0, 1 }, { 500000, 8, CA_PERIOD, 300000, 0, 1 }, { 500000, 1, CA_PERIOD, 1100000, 0, 0 }, { 500000, 8, CA_PERIOD, 1100000, 0, 0 },
		{ 500000, 1, CA_PERIOD, 0, LIE_NUMBER, 0 }, { 500000, 8, CA_PERIOD, 0, LIE_NUMBER, 0 }, { 500000, 8, CA_PERIOD, 0, LIE_WAY, 0 }, { 500000, 8, CA_PERIOD, 0, LIE_SIZE, 0 }, { 500000, 8, CA_PERIOD, 0, LIE_SILENT, 0 },
	};
	int bad = 0;

	for (unsigned int i = 0; i < 2 * sizeof(cases) / sizeof(*cases); i++) {
		unsigned int c = i / 2, time = cases[c].time;

		flash = i & 1;
		asks = cases[c].asks, ask_pause = cases[c].pause, ask_late = cases[c].late, ask_lie = cases[c].lie;
		int r = run(s, time, 1536), high = is_high(S2REQ) | is_high(READY) << 1 | is_high(READS) << 2;

		if (cases[c].good ? r || wrong || step != LAST || questions != asks_now || s->states != asks_now || states != asks_now + 2 : r != 1 || step >= LAST)
			printf("%u us, case %u, flash %d: result %d, wrong %d, step %d, %u of %u questions answered\n", time, c, flash, r, wrong, step, questions, asks_now), bad++;
		if (high || s->high || !(pin_out[5] & CA_SELECT) || port[0] != 0x18000000 || port[4])
			printf("%u us, case %u, flash %d: pins %x, port %x %x\n", time, c, flash, high, port[0], port[4]), bad++;
		for (int pin = 0; pin < PINS; pin++)
			if (longest[pin] > shutter_pin[pin].most + time + 100)
				printf("%u us, case %u: pin %d was high for %u us\n", time, c, pin, longest[pin]), bad++;
	}
	flash = 0, asks = -1, ask_pause = CA_PERIOD, ask_late = ask_lie = 0;
	return bad;
}

static unsigned int writes;	/* a sum of all writes in their order */
static void wr_sum(unsigned int addr, unsigned int v) { writes = ((writes ^ addr) * 16777619 ^ v) * 16777619; }

/* A talk whose picture is lost has the same writes in the same order as a good one, which tools/shutter_check.py compares with the recordings, and the sensor's pin is high for the recorded time. If the CA is silent meanwhile, all pins are low again soon. */
static int lost_bad(struct shutter *s)
{
	static const int places[] = { 0, 1, 2, 3, 4, 300, 3000, 30000 };
	static const unsigned int times[] = { 244, 6207, 500000 };
	int bad = 0;

	wr_seen = wr_sum;
	for (int i = 0; i < 6; i++) {
		unsigned int good;

		flash = i & 1;
		if (flash && times[i / 2] < FLASH_LEAST)
			continue;
		lost = -1;
		writes = 0;
		bad += !!run(s, times[i / 2], 1536);
		good = writes;
		for (unsigned int k = 0; k < sizeof(places) / sizeof(*places); k++) {
			lost = places[k];
			writes = 0;
			if (run(s, times[i / 2], 1536) || wrong || step != LAST || s->high || writes != good || longest[READS] < SHUTTER_READS || longest[READS] > SHUTTER_READS + 1000)
				printf("%u us, flash %d, the picture is lost after step %d: wrong %d, message %d, pins %x, the writes are %s, the sensor's pin was high for %u us\n", times[i / 2], flash, lost, wrong, step, s->high, writes == good ? "the same" : "others", longest[READS]), bad++;
			for (fault = lost ? CA_CAPTURE : CA_START; fault < CA_PLAIN; fault++)	/* only after the picture was lost */
				if (lost < 5 && (run(s, times[i / 2], 1536) != 1 || is_high(S2REQ) || is_high(READY) || is_high(READS) || clock_us > 3 * times[i / 2] + 3000000))
					printf("%u us, flash %d, the picture is lost after step %d, and the CA is silent from %d on: pins %x after %u us\n", times[i / 2], flash, lost, fault, s->high, clock_us), bad++;
			fault = -1;
		}
	}
	wr_seen = 0;
	lost = -1;
	flash = 0;
	return bad;
}

int main(int n, char **arg)
{
	static struct shutter s;
	static const unsigned int turns[][2] = { { 5, 60 }, { 0, 2 }, { 130, 190 }, { 400, 480 }, { 700, 990 }, { 0, 5000 } };
	int bad = 0;

	turn_low = turns[0][0], turn_ready = turns[0][1];

	if ((n == 4 || n == 6) && !strcmp(arg[1], "photo")) {
		loud = 1;
		if (n == 6)
			flash = 1, flash_pre = atoi(arg[4]), flash_main = atoi(arg[5]);
		bad = run(&s, atoi(arg[2]), atoi(arg[3]));
		return bad || wrong || s.high || step != LAST;
	}
	quiet = 1;
	/* every time that the app can ask for, and some that it cannot */
	for (unsigned int t = SHUTTER_LEAST; t <= SHUTTER_MOST; t += t / 7 + 1) {
		int r = run(&s, t, 4 * STOP), code = sent[0] >> 16;
		double want = 4096 + 256 * (__builtin_log2(1e6 / t)), off = code - want;

		if (r || wrong || s.high || step != LAST || questions != asks_of(t) || off > 2 || off < -2 || sent[1] % 65536 != 0x1400) {
			printf("time %u: result %d, wrong %d, pins %x, step %d, code %x for %.1f\n", t, r, wrong, s.high, step, code, want);
			bad++;
		}
	}
	for (unsigned int i = 0; i < sizeof(turns) / sizeof(*turns); i++) {
		turn_low = turns[i][0], turn_ready = turns[i][1];
		if (run(&s, 6207, 1536) || wrong || s.high || step != LAST)
			printf("a CA that turns its pin after %u and %u us: wrong %d, step %d\n", turn_low, turn_ready, wrong, step), bad++;
	}
	turn_low = turns[0][0], turn_ready = turns[0][1];
	if (run(&s, 243, 1536) != 2 || run(&s, SHUTTER_MOST + 1, 1536) != 2 || run(&s, 0, 1536) != 2 || run(&s, 1000, -1) != 2)
		printf("a time or aperture outside the limits is accepted\n"), bad++;
	if (state_bad())
		printf("the state frames are read wrong\n"), bad++;
	bad += flash_bad(&s);
	bad += asks_bad(&s);
	bad += lost_bad(&s);
	for (int k = 0; k < 2 * FAULTS; k++) {
		fault = k % FAULTS;
		flash = k / FAULTS;
		if (fault >= OTHER ? fault >= OTHER + LAST && fault < NEVER_BEGINS : fault >= LAST)
			continue;
		int r = run(&s, 6207, 1536), high = is_high(S2REQ) | is_high(READY) << 1 | is_high(READS) << 2;

		if (r != 1 || high || !(pin_out[5] & CA_SELECT) || port[0] != 0x18000000 || port[4]) {
			printf("flash %d, fault %d: result %d, pins %x, select %x, port %x %x\n", flash, fault, r, high, pin_out[5], port[0], port[4]);
			bad++;
		}
		if (fault == REFUSES && flash && step != 1)
			printf("the CA refuses, and the flash is asked for all the same\n"), bad++;
		if (flash && unit[1] & 0x10)
			printf("fault %d: the signal stays on\n", fault), bad++;
		if (fault >= IN_A_PHOTO && (longest[S2REQ] || busy_until))
			printf("fault %d: a photo begins although the CA is not at rest\n", fault), bad++;
		for (int pin = 0; pin < PINS; pin++)
			if (longest[pin] > shutter_pin[pin].most + 6207 + 100)
				printf("fault %d: pin %d was high for %u us\n", fault, pin, longest[pin]), bad++;
	}
	printf(bad ? "%d bad\n" : "times, limits and faults: good\n", bad);
	return !!bad;
}
