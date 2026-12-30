/*
 * A test of shutter.h and flash.h on a PC, with a CA that only exists here. It says what the real one said in the recording, and only when this side has done what it waits for.
 * shutter_test photo TIME APERTURE	prints every write: "address value", TIME in us, APERTURE as in light.h
 * shutter_test faults			the CA stops, refuses or lies at each place. Every time all pins have to be low again, and soon
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned int clock_us;
static unsigned int rd(unsigned int addr);
static void wr(unsigned int addr, unsigned int v);
static unsigned int now_us(void) { return clock_us++; }

static int quiet;
#define printf(...) (quiet ? 0 : printf(__VA_ARGS__))
#include "flash.h"
#undef printf

/* What this side has done, and where the CA is */
static unsigned int pin_out[16], port[32], buffer[32], sent[32], busy_until, light_from, light_to, dark_said, raised[PINS], longest[PINS];
static int step, header, done, talk, loud, wrong, selected, clocked;	/* clocked: the port has its clock. On the camera nothing works without it */
/* A fault: the CA is silent from this step on (0 to 9), never begins (10), never ends (11), sends another header at a step (20 to 29), the port never ends (30), reports an error (31), the CA refuses (32), is still in a photo (33), or waits for the second idle message (34) */
static int fault = -1;
/* How long the CA needs after a transfer: until its pin goes low, and until it is ready and the pin is high again. A CA that looks ready but is not counts as wrong. */
static unsigned int turn_low, turn_ready;

static int is_high(int pin) { return !!(pin_out[(shutter_pin[pin].bank >> 8) & 15] & shutter_pin[pin].bit); }

static int light(void)
{
	return light_from && clock_us >= light_from && fault != 10 && !(light_to && clock_us >= light_to && fault != 11);
}

/* Does the CA have a message now, and is it ready for it? */
static int ca_wants(void)
{
	if (step >= CA_STEPS || step == fault || (busy_until && clock_us - busy_until < turn_ready))
		return 0;
	if (step <= CA_DEFOCUS)
		return is_high(S2REQ);
	if (step == CA_LIGHT_END)
		return dark_said && clock_us >= dark_said && fault != 10;
	return is_high(READS) && !light();
}

static unsigned int rd(unsigned int addr)
{
	unsigned int v = 0;

	clock_us++;
	wrong += addr >= CA_PORT && addr < CA_BUFFER + CA_PIECE && clocked != 3;
	if (addr == PIN_BANK(3) + PIN_IN)
		v = (step || header || fault == 33 ? CA_RELEASE : 0) | 1u << 26;	/* the other bits as read on the camera */
	else if (addr == PIN_BANK(0) + PIN_IN)
		v = (light() ? CA_LIGHT : 0) | (ca_wants() || fault == 34 || (busy_until && clock_us < busy_until + turn_low) ? CA_WANTS : 0) | (0x6d0f & ~CA_WANTS);
	else if (addr >= CA_BUFFER && addr < CA_BUFFER + CA_PIECE)
		v = buffer[(addr - CA_BUFFER) / 4];
	else if (addr == CA_PORT)
		v = port[0] | (clock_us < busy_until || fault == 30 ? CA_BUSY : 0) | (fault == 31 ? CA_WRONG : 0);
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

	if (!selected || (!done && !ca_wants()))	/* it asks for a message, not for each piece */
		wrong++;
	if (!header) {
		b[0] = 0xf0, b[1] = ca_steps[step].kind, b[2] = ca_steps[step].number, b[3] = ca_steps[step].way, b[4] = ca_steps[step].size, b[5] = ca_steps[step].size >> 8;
		if (fault == 20 + step)
			b[2] ^= 1;
		wrong += size != 8 || port[1] >> 28 != BOTH;
		header = 1;
		done = 0;
	} else {
		if (step == CA_START)
			b[0] = fault == 32, b[1] = 0x40;
		wrong += port[1] >> 28 != ca_steps[step].way || (int)size != (ca_steps[step].size - done < CA_PIECE ? ca_steps[step].size - done : CA_PIECE);
		if (step == CA_SETTING)
			memcpy(sent, buffer, 24);
		done += size;
		if (done >= ca_steps[step].size)
			header = done = 0, step++;
	}
	if (port[1] >> 28 & GET)
		memcpy(buffer, b, sizeof(b));
	busy_until = clock_us + size * 5 / 4 + 8;
	port[2] = (size - 1) << 24;
}

static void wr(unsigned int addr, unsigned int v)
{
	int bank = addr >> 8 & 15, was_wanted = is_high(S2REQ), was_reading = is_high(READS);

	clock_us++;
	if (loud)
		printf("%08x %x\n", addr, v);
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
	if (fault < 0 && light() && ((was_wanted && !is_high(S2REQ) && step <= CA_LIGHT_END) || (!was_reading && is_high(READS))))
		wrong++;	/* the light is cut short, or the sensor is read while it is still open */
	if (is_high(READY) && !light_from) {	/* the times of the recording */
		light_from = clock_us + 350;
		dark_said = light_from + 7130 + talk + 700;
	}
	if (light_from && step > CA_LIGHT_END && !is_high(S2REQ) && !light_to)
		light_to = clock_us + 3900;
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
	step = header = done = wrong = 0;
	talk = time;
	if (shutter_set(s, time, aperture))
		return 2;
	return shutter_begin(s) || shutter_light(s) || shutter_read(s) || (clock_us += 67000, shutter_end(s));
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

	ca_state(f);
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

int main(int n, char **arg)
{
	static struct shutter s;
	static const unsigned int turns[][2] = { { 5, 60 }, { 0, 2 }, { 130, 190 }, { 400, 480 }, { 700, 990 }, { 0, 5000 } };
	int bad = 0;

	turn_low = turns[0][0], turn_ready = turns[0][1];

	if (n == 4 && !strcmp(arg[1], "photo")) {
		loud = 1;
		bad = run(&s, atoi(arg[2]), atoi(arg[3]));
		return bad || wrong || s.high || step != CA_STEPS;
	}
	quiet = 1;
	/* every time that the app can ask for, and some that it cannot */
	for (unsigned int t = SHUTTER_LEAST; t <= SHUTTER_MOST; t += t / 7 + 1) {
		int r = run(&s, t, 4 * STOP), code = sent[0] >> 16;
		double want = 4096 + 256 * (__builtin_log2(1e6 / t)), off = code - want;

		if (r || wrong || s.high || step != CA_STEPS || off > 2 || off < -2 || sent[1] % 65536 != 0x1400) {
			printf("time %u: result %d, wrong %d, pins %x, step %d, code %x for %.1f\n", t, r, wrong, s.high, step, code, want);
			bad++;
		}
	}
	for (unsigned int i = 0; i < sizeof(turns) / sizeof(*turns); i++) {
		turn_low = turns[i][0], turn_ready = turns[i][1];
		if (run(&s, 6207, 1536) || wrong || s.high || step != CA_STEPS)
			printf("a CA that turns its pin after %u and %u us: wrong %d, step %d\n", turn_low, turn_ready, wrong, step), bad++;
	}
	turn_low = turns[0][0], turn_ready = turns[0][1];
	if (run(&s, 243, 1536) != 2 || run(&s, SHUTTER_MOST + 1, 1536) != 2 || run(&s, 0, 1536) != 2 || run(&s, 1000, -1) != 2)
		printf("a time or aperture outside the limits is accepted\n"), bad++;
	if (state_bad())
		printf("the state frames are read wrong\n"), bad++;
	for (fault = 0; fault <= 34; fault++) {
		if (fault > 11 && fault < 20)
			continue;
		int r = run(&s, 6207, 1536), high = is_high(S2REQ) | is_high(READY) << 1 | is_high(READS) << 2;

		if (r != 1 || high || !(pin_out[5] & CA_SELECT) || port[0] != 0x18000000 || port[4]) {
			printf("fault %d: result %d, pins %x, select %x, port %x %x\n", fault, r, high, pin_out[5], port[0], port[4]);
			bad++;
		}
		if (fault > 32 && (longest[S2REQ] || busy_until))
			printf("fault %d: a photo begins although the CA is not at rest\n", fault), bad++;
		for (int pin = 0; pin < PINS; pin++)
			if (longest[pin] > shutter_pin[pin].most + 6207 + 100)
				printf("fault %d: pin %d was high for %u us\n", fault, pin, longest[pin]), bad++;
	}
	printf(bad ? "%d bad\n" : "times, limits and faults: good\n", bad);
	return !!bad;
}
