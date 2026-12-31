#pragma once
/*
 * A pretend lens with its serial port, DMA controller, pins and wires, for testing lens.h on a PC. Its answers are messages that a 16-50 mm lens sent to Sony's program, from a copy of the camera's memory,
 * without the bytes that could belong to this one lens. What the messages mean is measured, how the lens behaves is partly a guess: when it speaks after a sync, how fast it moves, and after how long it gives up.
 * A write that Sony's program does not make ends the test, and so does a message that is cut off, comes at the wrong time or has the wrong number.
 * STUCK: measured on the camera an hour after Sony's program had gone. The lens is awake at the high speed, sends nothing by itself, answers each message with the same report (class 3, part 02), holds its wire high and does not hear the knock. Here only a cut of its supply helps; that is Sony's way too, but not measured yet. A lens in live view gets stuck when the camera is silent for a second (the time is a guess).
 * TWICE: the first cut does not help. NOCUT: nobody can switch the supply.
 * AWAKE: it still listens at the high speed when the test begins, SLOW: a start works only at 750000 baud, LOG: prints every register write and every message of the camera, DEAF: it never answers, NOLENS, NOISE=N: every Nth of its messages in live view is damaged, FAULT: it reports one at the start.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define LENS_SIMULATE
#define SIM_MEMORY 0x90fd0000u
#define FAIL(...) do { fprintf(stderr, "sim: at %u us: ", now / 10); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); exit(3); } while (0)

static unsigned int now, accesses;	/* 0.1 us */
static int port_clocked;	/* the port has its clock. Without it an access can stop the whole chip, so no test may do that. It is off at the start: nobody knows what ran before */
static unsigned int moving;	/* until then the DMA controller reads the port, 16 bytes in 30 us because the memory is busy */
static unsigned int pins_out[16], pins_plain[16], memory[1024], dma[2][5], port[64], fifo[32], fifo_from, fifo_count, clock_busy;
static struct { unsigned char byte[256]; unsigned int size, begin, next, at; int talks; } out[8];	/* what the lens says, one after another */
static unsigned int out_first, out_count;
static unsigned char body[600];
static unsigned int body_size, body_from, body_until;
static enum { OFF, RISES, RAISED, LINE, PORT, LISTENS, RUNS, FASTER, FASTER_PORT, STUCK } lens = OFF;
static unsigned int lens_fast, lens_talks, lens_line, event_at, sim_sync, syncs, silent, order, talk_until;
static unsigned int sim_number = 0xa9, sim_aperture = 0x13c5, sim_wanted = 0x13bd, sim_focus = 0x4042, sim_target = 0x4042, sim_moves, sim_starts, sim_sleeps, sim_03, sim_04, sim_said, motor_at, sim_cuts, sim_new /* since it had no supply: only the low speed until 0c */, supply = 1, supply_at, sim_away;	/* sim_away: the program under test does not look, bytes may get lost */
static unsigned int sim_zoom, sim_zoom_end, sim_zooms, sim_zoom_stops, sim_focal = 1650;	/* 1/100 mm */
#define SIM_FAR 0x3ef4
#define SIM_NEAR 0x42c6

static const unsigned char real_05[96] = {
	0xc5, 0x13, 0xc5, 0x13, 0x00, 0x08, 0x00, 0x00, 0x07, 0x32, 0x00, 0x32, 0x00, 0x97, 0x01, 0x97, 0x01, 0x00, 0x00, 0x00, 0xbb, 0x01, 0x9c, 0xbd, 0xa5, 0x00, 0xa0, 0x00, 0x00, 0x01, 0x00, 0x00,
	0xa0, 0xe8, 0x6b, 0x49, 0x20, 0x10, [62] = 0x01, [66] = 0x30, 0x03, [77] = 0x15, 0x16,
};
static const unsigned char real_06[39] = {
	0x82, 0x00, 0x42, 0x40, 0x2b, 0x10, 0x70, 0xf4, 0x3e, 0xc6, 0x42, 0xd3, 0x00, 0x16, 0x00, 0x1f, 0x3b, 0x3b, 0x6e, 0x07, 0x41, 0x40, 0x00, 0x40, 0x27, 0x00, 0xfe, 0x01,
};
static const unsigned char real_01[32] = { 0xff, 0x9f, 0xff, 0x7d, 0xee, 0x60, 0x08 }, real_07[34] = { 0x01, 0x03, 0x20, 0x01, 0x00, 0x09, 0x01, 0x12, 0xa0, 0x19, 0x80 }, real_08[201] = { 0xbd, 0x13, 0x00, 0x19, 0x04, 0x00, 0x00, 0x80, 0x11, 0x14 };

static int option(const char *name) { return getenv(name) ? (*getenv(name) ? atoi(getenv(name)) : 1) : 0; }
static unsigned int byte_time(unsigned int fast) { return fast ? 67 : 133; }

static void sim_say(unsigned int class, unsigned int number, unsigned int part, const unsigned char *data, unsigned int size, unsigned int after)
{
	unsigned int length = size + 9, sum = 0, slot = (out_first + out_count) % 8, begin = now + after;
	unsigned char *b = out[slot].byte;

	if (out_count == 8)
		FAIL("too many messages at once");
	if ((int)(talk_until + 500 - begin) > 0)
		begin = talk_until + 500;
	b[0] = 0xf0; b[1] = length; b[2] = length >> 8; b[3] = class; b[4] = number; b[5] = part;
	memcpy(b + 6, data, size);
	for (unsigned int i = 1; i < length - 3; i++)
		sum += b[i];
	b[length - 3] = sum; b[length - 2] = sum >> 8; b[length - 1] = 0x55;
	if (option("NOISE") && lens == RUNS && ++sim_said % option("NOISE") == 0)
		b[7] ^= 0x10;
	out[slot].size = length; out[slot].begin = begin; out[slot].next = 0; out[slot].at = begin + 200;
	talk_until = begin + 200 + length * byte_time(lens_fast) + 100;
	out_count++;
}

static void sim_die(void) { lens = OFF; lens_talks = lens_line = 0; out_count = 0; }

/* A complete message of the camera, when it lowers its wire */
static void sim_hears(void)
{
	const unsigned char *b = body, *p = body + 6;
	unsigned int length = b[1] | b[2] << 8, sum = 0;
	unsigned char data[256] = { 0 };

	if (body_size < 9 || b[0] != 0xf0 || length > body_size || body_size - length > 3 || b[length - 1] != 0x55)
		FAIL("no message: %u bytes, length %u", body_size, length);
	for (unsigned int i = 1; i < length - 3; i++)
		sum += b[i];
	if ((sum & 0xffff) != (b[length - 3] | (unsigned)b[length - 2] << 8))
		FAIL("wrong sum");
	if (option("LOG")) {
		printf("message");
		for (unsigned int i = 0; i < length; i++) printf(" %02x", b[i]);
		printf("\n");
	}
	if (now < body_until)
		FAIL("cut off: the last bytes are still on their way");
	if (option("DEAF") || lens < LISTENS)
		return;
	if (lens == STUCK) {
		static const unsigned char report[7] = { 0xff, 0xff, 0x02, 0x00, 0x00, 0x03, 0x3f };

		sim_say(3, 0, 2, report, 7, 10000);
		return;
	}
	if (b[3] == 2) {
		static const unsigned char asks[] = { 0x01, 0x07, 0x0c, 0x0b, 0x08, 0x09, 0x0d, 0x10, 0x0a };

		if (b[4])
			FAIL("number %u in a question", b[4]);
		if (b[5] == 0x16 && (p[0] == 3 || p[0] == 1)) { sim_say(2, 0, 0x16, data, 1, 3000); order = 99; return; }
		if (b[5] == 0x0a && !p[0] && !p[8]) { sim_say(2, 0, 0x0a, data, 16, 3000); lens = LISTENS; return; }
		if (order >= sizeof(asks) || b[5] != asks[order])
			FAIL("question %02x instead of %02x", b[5], order < sizeof(asks) ? asks[order] : 0);
		if (b[5] == 0x0b && (!motor_at || now - motor_at < 150000 || !(pins_out[3] >> 26 & 1) || pins_out[3] >> 24 & 1 || pins_out[7] >> 11 & 1))
			FAIL("the motor has no supply yet");
		order++;
		switch (b[5]) {
		case 0x01: sim_say(2, 0, 1, real_01, 32, 4000); break;
		case 0x07: sim_say(2, 0, 7, real_07, 34, 4000); break;
		case 0x08: sim_say(2, 0, 8, real_08, 201, 4000); break;
		case 0x0c: if (p[0] != 2) FAIL("which speed?"); data[0] = 1; sim_say(2, 0, 0x0c, data, 1, 4000); lens = FASTER; break;
		case 0x0b: data[0] = 0x60; data[1] = 0x20; sim_say(2, 0, 0x0b, data, 2, 4000); break;
		case 0x09: data[0] = 0x10; data[8] = option("FAULT"); sim_say(2, 0, 9, data, 11, 4000); break;
		case 0x0d: if (p[0] != 1) FAIL("0d %02x", p[0]); data[0] = 1; sim_say(2, 0, 0x0d, data, 1, 4000); break;
		case 0x10: if (p[0] != 0x1f) FAIL("10 %02x", p[0]); sim_say(2, 0, 0x10, data, 1, 4000); break;
		case 0x0a: if (p[0] != 0xff || p[8] != 0x3f) FAIL("0a %02x %02x", p[0], p[8]); sim_say(2, 0, 0x0a, p, 16, 4000); lens = RUNS; silent = 0; sim_starts++; break;
		}
		return;
	}
	if (b[3] != 1 || lens != RUNS)
		FAIL("class %u while the lens %s", b[3], lens == RUNS ? "runs" : "waits for questions");
	if (b[4] != sim_number)
		FAIL("number %02x instead of %02x", b[4], sim_number);
	unsigned int since = (body_from - sim_sync) / 10;
	if (b[5] == 3) {
		if (since < 8500 || since > 9600)
			FAIL("03 begins %u us after the sync", since);
		if (length != 32 || p[3] != p[5] || p[4] != p[6])
			FAIL("03 of %u bytes, apertures %02x%02x and %02x%02x", length, p[4], p[3], p[6], p[5]);
		sim_wanted = p[3] | p[4] << 8;
		if (sim_wanted < 0x13bd || sim_wanted > 0x1900)
			FAIL("aperture %x", sim_wanted);
		sim_03++;
	} else if (b[5] == 4) {
		if (since < 10000 || since > 11600)
			FAIL("04 begins %u us after the sync", since);
		if (length > 22) {
			p += 13;
			if (*p == 0x1e) {	/* as recorded: ffff or 0000, and 700, 1465 or 0 */
				unsigned int end = p[1] | p[2] << 8, speed = p[3] | p[4] << 8;
				if ((end != 0 && end != 0xffff) || (speed != 700 && speed != 1465 && speed) || (!speed && (end || !sim_zoom)))
					FAIL("zoom to %x with speed %u", end, speed);
				sim_zoom = speed; sim_zoom_end = end; sim_zooms++; sim_zoom_stops += !speed;
				p += 5; length -= 5;
				if (length == 22) goto zoomed;
			}
			if (*p == 0x1d && length == 27) {
				int v = (short)(p[1] | p[2] << 8);
				if (p[3] || (p[4] && p[4] != 4))
					FAIL("focus order %02x %02x", p[3], p[4]);
				sim_target = p[4] ? sim_focus + v : (unsigned)v;
				if (sim_target < SIM_FAR) sim_target = SIM_FAR;
				if (sim_target > SIM_NEAR) sim_target = SIM_NEAR;
				sim_moves++;
			} else if (*p == 0x1c && length == 23) {
				sim_target = sim_focus;
			} else {
				FAIL("part %02x behind 04, %u bytes in all", *p, length);
			}
		}
zoomed:
		sim_04++; silent = 0;
	} else {
		FAIL("part %02x", b[5]);
	}
}

static void sim_picture(void)
{
	unsigned char b[96];
	int left = sim_target - sim_focus;

	if (lens != RUNS)
		return;
	if (silent++ > 50) { sim_sleeps++; lens = STUCK; return; }
	sim_number = sim_number >= 0xef ? 0 : sim_number + 1;
	sim_focus += left > 90 ? 90 : left < -90 ? -90 : left;	/* the real one was quicker, 568 steps in 31 ms, and says at once where it goes to */
	if (sim_aperture < (sim_wanted < 0x13c5 ? 0x13c5 : sim_wanted)) sim_aperture += 21;	/* a real lens moved 21 in a picture */
	if (sim_aperture > (sim_wanted < 0x13c5 ? 0x13c5 : sim_wanted)) sim_aperture = sim_wanted < 0x13c5 ? 0x13c5 : sim_wanted;
	if (sim_zoom) {	/* the real one took 135 pictures from end to end with 700 and 64 with 1465 */
		unsigned int step = sim_zoom == 700 ? 24 : 50;
		sim_focal = sim_zoom_end ? (sim_focal + step > 4850 ? 4850 : sim_focal + step) : sim_focal < 1650 + step ? 1650 : sim_focal - step;
	}
	memcpy(b, real_05, 96);
	b[24] = sim_focal / 10; b[25] = sim_focal / 10 >> 8;
	b[0] = b[2] = sim_aperture; b[1] = b[3] = sim_aperture >> 8;
	sim_say(1, sim_number, 5, b, 96, 15000);
	memcpy(b, real_06, 39);
	b[1] = left ? 4 : 0;	/* it moves */
	b[2] = b[20] = sim_focus; b[3] = b[21] = sim_focus >> 8;
	b[0] = 0x82 | (sim_focus == SIM_FAR ? 0x10 : 0) | (sim_focus == SIM_NEAR ? 8 : 0);
	sim_say(1, sim_number, 6, b, 39, 15000);
}

static void sim_time(unsigned int amount)
{
	for (; amount; amount--) {
		int we_talk = pins_out[5] >> 4 & 1, wire = pins_plain[2] >> 11 & 1 ? pins_out[2] >> 11 & 1 : 1;

		now++;
		if (syncs && now - sim_sync >= 200000) { sim_sync += 200000; sim_picture(); }
		if (clock_busy) clock_busy--;
		if (dma[1][4] & 1 && now >= dma[1][2]) dma[1][4] &= ~1u;	/* dma[..][2] is the time of its end here */
		if (event_at && now >= event_at) {
			event_at = 0;
			if (lens == RISES) { lens = RAISED; lens_talks = 1; }
			else if (lens == RAISED) { lens = LINE; lens_line = 1; }
			else if (lens == LINE) { lens = LISTENS; lens_talks = 0; order = 0; }
			else if (lens == FASTER) { lens = FASTER_PORT; lens_talks = 1; }
			else if (lens == FASTER_PORT) { lens = LISTENS; lens_talks = 0; lens_fast = 1; sim_new = 0; }
		}
		if (!event_at && !option("DEAF")) {
			if (lens == OFF && supply == 1 && we_talk && !wire && pins_plain[2] >> 11 & 1) { lens = RISES; event_at = now + 10000; }
			else if (lens == RAISED && wire) event_at = now + 500;
			else if (lens == LINE && !we_talk && !(pins_plain[2] >> 11 & 1)) { event_at = now + 3200; lens_fast = !option("SLOW") && !sim_new && port[0x24 / 4] == 2; }
			else if (lens == FASTER && we_talk && !out_count) event_at = now + 10000;
			else if (lens == FASTER_PORT && !we_talk) event_at = now + 3200;
		}
		if (out_count && now >= out[out_first].begin) {
			unsigned int i = out_first;

			lens_talks = 1;
			if (out[i].next < out[i].size && now >= out[i].at) {
				if (port[0x30 / 4] & 0x200) {
					if (fifo_count == 32 && !sim_away) FAIL("a byte of the lens is lost");
					if (fifo_count < 32) fifo[(fifo_from + fifo_count++) % 32] = port[0x24 / 4] == (lens_fast ? 2 : 4) ? out[i].byte[out[i].next] : 0x81;
				}
				out[i].next++; out[i].at += byte_time(lens_fast);
			} else if (out[i].next == out[i].size && now >= out[i].at + 50) {
				lens_talks = 0; out_first = (out_first + 1) % 8; out_count--;
				if (order == 99 && !out_count) { sim_die(); order = 0; }
			}
		}
		if (fifo_count >= 16 && dma[0][4] & 1 && !(dma[0][4] & 0x40000) && port[0x48 / 4] & 1) {
			moving = now + 300;
			unsigned int left = dma[0][3] & 0xfff;

			for (int k = 0; k < 16; k++, dma[0][1]++, fifo_count--, fifo_from = (fifo_from + 1) % 32)
				((unsigned char *)memory)[dma[0][1] - SIM_MEMORY] = fifo[fifo_from];
			dma[0][3] = (dma[0][3] & ~0xfffu) | (left - 16);
			if (left == 16) dma[0][4] &= ~1u;
		}
	}
}

static unsigned int rd(unsigned int a)
{
	accesses++;
	sim_time(2);
	if (a >= SIM_MEMORY && a < SIM_MEMORY + 4096) return memory[(a - SIM_MEMORY) / 4];
	if (a == 0xf2910010) return (option("NOLENS") ? 1u << 9 : 0) | lens_talks << 5;
	if (a == 0xf2910210) return pins_plain[2] >> 10 & 1 ? lens_line << 10 : 0;	/* measured: low while the port has the pin */
	if (a == 0xf2a31030) return clock_busy != 0;
	if (a == 0xf0102030) return 1;
	if (a >= 0xf0102100 && a < 0xf0102134 && (a & 31) < 20) return dma[a >> 5 & 1][(a & 31) / 4] | (a == 0xf0102110 && now < moving ? 0x20000 : 0);
	if (a == 0xf2a30060) return port_clocked << 24;
	FAIL("read of %08x", a);
}

static void wr(unsigned int a, unsigned int v)
{
	static const unsigned int plain[][2] = {	/* what 4b048c, 4b06c0, 4b0560, 4b0860 and 4b0650 write, apart from the DMA controller and the port */
		{ 0xf2912248, 0x800 }, { 0xf2912254, 0x800 }, { 0xf2912204, 0x800 }, { 0xf2912248, 0x400 }, { 0xf2912254, 0x400 }, { 0xf2912214, 0x400 }, { 0xf2912244, 0x800 }, { 0xf2912258, 0x800 }, { 0xf2912258, 0x400 },
		{ 0xf2910228, 0x800 }, { 0xf2910224, 0x400 }, { 0xf2910204, 0x800 }, { 0xf2910208, 0x400 },
		{ 0xf2a30068, 0x1000000 }, { 0xf2a300a8, 0x400 }, { 0xf2a31180, 0xf }, { 0xf2a31030, 1 }, { 0xf2a300a4, 0x400 }, { 0xf2a30044, 0x200 }, { 0xf2a30064, 0x1000000 },
	}, levels[][2] = { { 0x5, 1 << 4 }, { 0x2, 1 << 11 }, { 0x3, 1 << 24 }, { 0x3, 1 << 26 }, { 0x7, 1 << 11 } };
	unsigned int bank = a >> 8 & 15, reg = a & 255;

	accesses++;
	sim_time(2);
	if (option("LOG") && a >> 28 == 15) printf("w32 %08x %x\n", a, v);
	if (a >= SIM_MEMORY && a < SIM_MEMORY + 4096) { memory[(a - SIM_MEMORY) / 4] = v; return; }
	if (a >> 12 == 0xf2910 && (reg == 0x44 || reg == 0x48)) {
		unsigned int i = 0;

		while (i < 5 && (levels[i][0] != bank || levels[i][1] != v)) i++;
		if (i == 5) FAIL("pin %u, bits %x", bank, v);
		if (reg == 0x44) pins_out[bank] |= v; else pins_out[bank] &= ~v;
		if (bank == 3) motor_at = pins_out[3] ? now : 0;
		if (bank == 5 && reg == 0x44) { body_size = 0; body_from = now; }
		if (bank == 5 && reg == 0x48 && body_size) {
			if (port[0x30 / 4] & 0x100) FAIL("the sender is still on");
			if (port[0x24 / 4] == (lens_fast ? 2 : 4) || lens == STUCK) sim_hears();
			body_size = 0;
		}
		return;
	}
	if (a >> 12 == 0xf2910 && bank == 2 && (reg == 0x34 || reg == 0x38) && (v == 0x800 || v == 0x400)) { if (reg == 0x34) pins_plain[2] |= v; else pins_plain[2] &= ~v; return; }
	if (a == 0xf0102030) { if (v != 1) FAIL("DMA main switch %x", v); return; }
	if (a == 0xf0102008 || a == 0xf0102010) { if (v != 1 && v != 2) FAIL("DMA acknowledge %x", v); return; }
	if (a >= 0xf0102100 && a < 0xf0102134 && (a & 31) < 20) {
		unsigned int c = a >> 5 & 1, r = (a & 31) / 4, base = c ? 0x100cb40 : 0x100d018;

		if (r == 4) {
			v &= ~0x20000u;
			if ((v & ~0x4c001u) != (base & ~0xc001u) && v) FAIL("DMA channel %u set up as %x", c, v);
			if (v & 1 && !(v & 0x40000)) {
				if (v != (base | 1) || dma[c][4] & 1) FAIL("DMA channel %u started with %x, was %x", c, v, dma[c][4]);
				if (c) {
					unsigned int bytes = (dma[1][3] & 0xfff) * 4, last;

					if (dma[1][3] >> 12 != 0x96099 || dma[1][0] != SIM_MEMORY || dma[1][1] != 0xf2001000) FAIL("sends from %x to %x, %x", dma[1][0], dma[1][1], dma[1][3]);
					if (!(pins_out[5] >> 4 & 1) || !(port[0x30 / 4] & 0x101)) FAIL("sends without its wire or port");
					if (pins_plain[2] & 0x800) FAIL("the pin is not the port's");
					memcpy(body, memory, bytes); body_size = bytes;
					last = bytes > 32 ? bytes - 32 : 0;
					dma[1][2] = now + 20 + last * byte_time(port[0x24 / 4] == 2);
					body_until = now + 20 + bytes * byte_time(port[0x24 / 4] == 2);
				} else if (dma[0][0] != 0xf2001000 || dma[0][1] != SIM_MEMORY + 0x400 || dma[0][3] != 0x9940b200) FAIL("receives from %x to %x, %x", dma[0][0], dma[0][1], dma[0][3]);
			}
		} else if (r == 2) {
			if (v) FAIL("DMA list %x", v);
			return;
		} else if (r != 3 && dma[c][4] & 1) FAIL("DMA channel %u changed while it runs", c);
		dma[c][r] = v;
		return;
	}
	for (unsigned int i = 0; i < sizeof(plain) / 8; i++)
		if (plain[i][0] == a && plain[i][1] == v) { if (a == 0xf2a31030) clock_busy = getenv("CLOCK") ? atoi(getenv("CLOCK")) : 30; 
			if (a == 0xf2a30068 && port_clocked && now < moving) FAIL("the port loses its clock while the DMA controller reads it");
			if (a == 0xf2a30064 || a == 0xf2a30068) port_clocked = a == 0xf2a30064;
			return;
		}
	FAIL("write of %x to %08x", v, a);
}

static unsigned int port_rd(unsigned int r)
{
	unsigned int v;

	accesses++;
	sim_time(2);
	if (!port_clocked || clock_busy) FAIL("read of the port at %02x without its clock", r);
	if (r == 0x18) return fifo_count ? 0x80 : 0x90;
	if (r) return port[r / 4];
	if (!fifo_count) FAIL("read of the empty port");
	v = fifo[fifo_from]; fifo_from = (fifo_from + 1) % 32; fifo_count--;
	return v;
}

static void port_wr(unsigned int r, unsigned int v)
{
	int fine = r == 0x24 ? v == 2 || v == 4 : r == 0x28 || r == 0x38 ? !v : r == 0x2c ? v == 0x60 || v == 0x70 : r == 0x34 ? v == 0x12 : r == 0x1c ? v == 0xffff : r == 0x44 ? v == 0xff2 : r == 0x48 ? v < 4 : r == 0x30 ? !(v & ~0x301u) : 0;

	accesses++;
	sim_time(2);
	if (!port_clocked || clock_busy) FAIL("write to the port at %02x without its clock", r);
	if (option("LOG")) printf("w16 %08x %x\n", 0xf2001000 + r, v);
	if (!fine) FAIL("port register %x = %x", r, v);
	if (r == 0x30 && port[r / 4] & 0x100 && !(v & 0x100) && body_size && now < body_until) FAIL("the sender goes off before the last byte");
	if (r == 0x2c && v == 0x60) fifo_count = 0;
	port[r / 4] = v;
}

/* The power chip, as its program does it: off at once and for 0.12 s at least, on 0.1 s before it says so. Its reply is a cycle of 20 ms old. */
static int sim_supply(int on)
{
	static unsigned int off_at, on_at, asked_at, asked = 1;

	if (option("NOCUT"))
		return -1;
	if ((unsigned)on != asked) { asked = on; asked_at = now; }
	if (now - asked_at < 200000)
		return supply;
	if (!asked && supply) {
		if (pins_out[5] >> 4 & 1 || pins_out[2] >> 11 & 1 || pins_out[3] & 5 << 24 || (pins_plain[2] & 0xc00) != 0xc00 || port[0x30 / 4] & 1)
			FAIL("the supply goes off while the camera still drives a wire or the motor");
		supply = 0; supply_at = off_at = now; on_at = 0; sim_cuts++;
		if (!option("TWICE") || sim_cuts > 1) { sim_die(); sim_new = 1; lens_fast = 0; event_at = 0; order = 0; }
	}
	if (asked && !supply && now - off_at >= 1200000) {
		if (!on_at) on_at = now;
		if (now - on_at >= 1000000) supply = 1;
	}
	return supply;
}
#define LENS_SUPPLY sim_supply

static unsigned int now_us(void) { return now / 10; }
#define usleep(us) (now += (us) * 10, clock_busy -= clock_busy > (us) ? (us) : clock_busy)
static unsigned int ticks(void) { return now / 5; }
