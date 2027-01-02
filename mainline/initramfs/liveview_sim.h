#pragma once
/*
 * A pretend camera for testing view.c and photo.c on a PC: frames_sim.h for the sensor and the capture chain, and here the screen, the raw engine's correction, the scaler with the output unit, and the shutter button.
 * Memory is a file (MEM) with Sony's lists in it. A write that Sony's software does not make ends the test, and so does work at a time when the real units would clash.
 * PRESS=MS,MS: the shutter button is pressed at these times, for 300 ms each. HELD: it is pressed from the start. NOFIX, NOCOLOUR: these units never finish.
 * LIGHT=US: the small colour picture is as bright as the one in the memory when the sensor gets this much light, and changes with its square root. Without it the light changes nothing.
 * WHITE=RED,BLUE: the scene is as grey as in the memory with these gains, and has more red or blue with higher ones.
 * A full-size photo is only its order here: the capture at a time when live view rests, and live view may touch nothing before the way back is over. The waits in its lists end when they did in the recording, only the syncs are those of this camera.
 * No correction while the first pass over the raw picture runs, and none before the end of back.ops. The developed picture is in the memory from the start. NOPHOTO, NODEVELOP, NOBACK: the capture, the development, the way back fails.
 * REFUSE=PHOTO,WAIT: in this full-size photo the so many-th wait of the capture never ends, both counted from 1. In shutter.ops and follow.ops the waits 1 and 2 come before the light, 3 and 4 between light and dark, 5 is the start of the picture's frame, 6 bit 24 of 0xf302042c, and from 8 on the lines are read.
 * WRONG: these two rules do not count, to see whether tools/still_overlap.py finds it.
 * TRACE=FILE: all writes, for tools/still_overlap.py: time in us, what it belongs to (0 live view, 1 capture, 10 development, 20 way back, 21 its end), bytes, address, value.
 */
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#define rd sim_rd
#define wr sim_wr
#include "frames_sim.h"
#undef rd
#undef wr
#ifdef SIM_CA	/* overlap_test.c has the power chip, too, and its own rd and wr for both */
#define rd view_rd
#define wr view_wr
#endif
#include "colour.h"
#define FIX_US		3300
#define COLOUR_US	3600

static unsigned int fix_from, fix_until, colour_until, reader_until, reader_frame, fixed_of[2], next_picture = 1, picture_in[2], list_at, starts, colours, scaler_reads, link_out, link_in, link_of[2] /* the output unit's, the scaler's */, photo_step, after_photo, measuring /* 1: the first pass of a development runs, 2: it is over */, no_correction;

static unsigned int *memory(unsigned int a)
{
	static char *lists;

	if (!lists)
		lists = mmap(0, 0x100000, PROT_READ | PROT_WRITE, MAP_SHARED, open(MEM, O_RDWR), 0x96100000);
	return (unsigned int *)(lists + a - 0x96100000);
}

static int listed(const unsigned int (*list)[2], unsigned int n, unsigned int a, unsigned int v)
{
	for (unsigned int i = 0; i < n; i++)
		if (list[i][0] == a && list[i][1] == v)
			return 1;
	return 0;
}
#define LISTED(l) listed(l, sizeof(l) / sizeof(l[0]), a, v)

static int pressed(void)
{
	char *s = (getenv)("PRESS");

	if (getenv("HELD"))
		return 1;
	for (; s && *s; s = strchr(s, ',') ? strchr(s, ',') + 1 : 0) {
		unsigned int at = atoi(s) * 1000;

		if (t >= at && t < at + 300000)
			return 1;
	}
	return 0;
}

static void sim_expose(void)
{
	static unsigned char *now, was[640 * 360 * 2];
	unsigned int percent = 0;

	if (!getenv("LIGHT") || !sensor_light_us)
		return;
	if (!now) {
		now = mmap(0, sizeof(was), PROT_READ | PROT_WRITE, MAP_SHARED, open(MEM, O_RDWR), 0x93022000);
		memcpy(was, now, sizeof(was));
	}
	while (percent * percent / 100 * atoi(getenv("LIGHT")) / 100 < sensor_light_us) percent++;
	if (getenv("WHITE")) {
		int red = atoi(getenv("WHITE")), blue = atoi(strchr(getenv("WHITE"), ',') + 1), r = *reg(0xf3014200) & 0xffff, b = *reg(0xf3014204) >> 16;

		for (unsigned int i = 0; r && i < sizeof(was); i += 4) {
			int y = was[i + 1], u = was[i] + (b - blue) * y / blue / 4, v = was[i + 2] + (r - red) * y / red / 3;

			now[i] = u < 0 ? 0 : u > 255 ? 255 : u;
			now[i + 2] = v < 0 ? 0 : v > 255 ? 255 : v;
		}
	}
	for (unsigned int i = 1; i < sizeof(was); i += 2) now[i] = was[i] * percent > 25500 ? 255 : was[i] * percent / 100;
}

static unsigned int rd(unsigned int a)
{
	static unsigned int seen;

	if (written != seen && writer == 3) {	/* a raw picture is complete */
		seen = written;
		picture_in[*reg(0xf38812a0) == 0x14cd9000] = next_picture++;
	}
	if (fix_until && t >= fix_until && !getenv("NOFIX")) {
		fix_until = 0;
		if (*reg(0xf3881008) & 0xf000)	/* the camera shows only what is enabled */
			*reg(0xf3881000) |= 0x1000;
	}
	if (colour_until && t >= colour_until && !getenv("NOCOLOUR")) {
		colour_until = 0;
		*reg(0xf3040004) |= 2;
		sim_expose();
	}
	if (reader_until && t >= reader_until) {
		reader_until = 0;
		*reg(0xf3441200) = 2;
	}
	switch (a) {
	case 0xf3402098: return now_us() / 20000;
	case 0xf2910010: return pressed() ? 2 : 0x2002;
	case 0xf0103030: return 1;
	case 0xf3441200: return *reg(a) ? *reg(a) : 2;
	case 0xf3441224: return 1024;
	case 0xf3441228: return 128;
	case 0xf344122c: return 683;
	case 0xf3441320: return 0x92ec0000;
	case 0xf38812a0: return *reg(a) ? *reg(a) : 0x14a28800;
	}
	return a >= 0x96100000 && a < 0x96200000 ? *memory(a) : sim_rd(a);
}

/* Walk the list like the DMA channel does. Returns which raw picture goes where. */
static void fix(void)
{
	unsigned int e = list_at - 16, from = 0, to = 0, strips = 0, n = 0;

	for (; e; e = *memory(e + 8), n++) {
		if (e < 0x96100000 || e >= 0x96200000 || n > 65) FAIL("list leads to %x", e);
		if (*memory(e + 4) != 0xf388b000) continue;
		if (!strips++) { from = memory(*memory(e))[1]; to = memory(*memory(e))[6]; }
	}
	if (n != 66 || strips != 16) FAIL("list with %u entries, %u strips", n, strips);
	if ((from != 0x14a28800 && from != 0x14cd9000) || (to != 0x14bd1000 && to != 0x14e82000)) FAIL("correct %x to %x", from, to);
	if (writer == 2) FAIL("correction started while a raw picture is written");
	if (measuring == 1 && !getenv("WRONG")) FAIL("correction started during the first pass of a development");
	if (no_correction) FAIL("correction started before its engine is set up");
	fix_from = picture_in[from == 0x14cd9000];
	if (!fix_from) FAIL("corrects a buffer without a picture");
	fixed_of[to == 0x14e82000] = fix_from;
	fix_until = !after_photo ? t + FIX_US : (t < next_sync - 20000 + 950 ? next_sync - 20000 : next_sync) + 950 + FIX_US; after_photo = 0; starts++;	/* the first one after a photo waits for the next frame pulse */
}

static void sim_trace(unsigned int what, unsigned int size, unsigned int a, unsigned int v)
{
	static FILE *f;

	if (!getenv("TRACE"))
		return;
	if (!f)
		f = fopen(getenv("TRACE"), "w");
	fprintf(f, "%u %u %u %x %x\n", t, what, size, a, v);
	fflush(f);	/* other processes may start from here */
}

/* A register that this camera knows already, or 0. The lists have thousands of others. */
static unsigned int *known(unsigned int a)
{
	for (unsigned int n = 0, i = (a >> 2) * 2654435761u >> 19; n < 8192 && reg_a[i]; n++, i = (i + 1) % 8192)
		if (reg_a[i] == a)
			return &reg_v[i];
	return 0;
}

static unsigned int captures, waits_over;	/* full-size photos, and the waits of the last one that came to their end */

static int refused(void)
{
	const char *s = getenv("REFUSE");

	return s && strtoul(s, 0, 10) == captures && strtoul(strchr(s, ',') + 1, 0, 10) == waits_over + 1;
}

static unsigned int raw_is_in;	/* a bit for each place (ring.h) that a capture wrote its raw picture to */

/* A write of a list. what: its first mark. left: how many entries the list has from this one on */
static void sim_op_write(unsigned int what, unsigned int size, unsigned int a, unsigned int v, unsigned int left)
{
	static unsigned int rest;	/* entries that the development still has */

	if (what == 1 && a == 0xf30023a0)
		raw_is_in |= 1u << (v - 0x97800000) / 0xc00000;
	if (what == 10 && a == 0xf3102220 && !(raw_is_in >> (v - 0x97800000) / 0xc00000 & 1)) FAIL("the development reads %x, where no photo went", v);

	if (what == 10 && left > rest) {
		if (photo_step == 1) FAIL("development before the capture is over");
		measuring = 0;
	}
	if (what == 10)
		rest = left;
	if (what == 1 && !photo_step) {
		if (measuring == 1) FAIL("a photo while the first pass over the last one runs");
		if (fix_until || colour_until || writer == 2 || *reg(0xfc0a2210)) FAIL("a photo while live view works");
		photo_step = no_correction = 1;
		captures++;
		waits_over = 0;
	}
	if (what == 10 && fix_until && a == 0xf3100810 && !measuring && !getenv("WRONG")) FAIL("the first pass begins while a picture is corrected");
	if (what == 20 && !photo_step) FAIL("back without a photo");
	if (what == 21 && measuring == 1 && !getenv("WRONG")) FAIL("the engine for the correction is set up during the first pass");
	sim_trace(what, size, a, v);
	if (a == 0xf3c30008 || a == 0xf3120048) {
		*reg(a == 0xf3120048 ? a : 0xf3c30004) &= ~v;
	} else if (a == 0xfc0a1110 && v & 1) {
		*reg(a) |= 1;
	} else if (a == 0xf3881008 && known(a)) {
		*known(a) = v;
	} else if (what == 10 && a == 0xf3100810 && v == 1 && !measuring) {
		measuring = 1;
	} else if (what == 10 && a == 0xf3100048 && v == 0x2000000) {
		measuring = 2;
	} else if (what == 20 && a == 0xfc088800 && v == 2) {
		every_start = 1;
	}
	if (what == 1 && left <= 2) photo_step = 2;
	if (what == 20 && left == 1) { photo_step = 0; after_photo = 1; *reg(0xf3881008) = 0xf0; }
	if (what == 21 && left <= 2) no_correction = 0;
}

/* Is the wait over? It is asked when it was in the recording. */
static int sim_op_true(unsigned int what, unsigned int a, unsigned int v, int set)
{
	if (a == 0xf3c30004)
		return ((*reg(a) & v) != 0) == set;
	if (what == 1 && (getenv("NOPHOTO") || refused()))
		return 0;
	waits_over += what == 1;
	return !(what == 10 && getenv("NODEVELOP")) && !(what == 20 && getenv("NOBACK"));
}

static void wr(unsigned int a, unsigned int v)
{
	if (photo_step) FAIL("live view writes %x before it has its settings again", a);
	sim_trace(0, 4, a, v);
	if ((a == 0xf3041200 || a == 0xf30b1280) && v >> 16 < 4) {	/* the recorded list has link 1. Any will do, still_overlap.py knows whether it is free */
		link_of[a == 0xf30b1280] = v >> 16;
		v = (v & 0xffff) | 0x10000;
	}
	if (a >= 0x96100000 && a < 0x96200000) {
		if (fix_until) FAIL("list changed while it is used");
		*memory(a) = v;
	} else if (a == 0x94ad1800) {
		if (v != 0xa0a0a0a0) FAIL("fill word %x", v);
	} else if (a == 0xf3441220) {
		if (v != 0x94bd1000 && v != 0x94e82000) FAIL("screen shows %x", v);
		if (!fixed_of[v == 0x94e82000]) FAIL("screen shows a buffer without a picture");
		*reg(a) = v;
	} else if (a == 0xf3441200) {
		if (v != 3) FAIL("reader = %x", v);
		if (t / 20000 == reader_frame) FAIL("reader started twice in a frame");
		reader_frame = t / 20000; reader_until = t + 15000; *reg(a) = 3;
	} else if (a == 0xf3881000 && v == 0xf000) {
		if (fix_until) FAIL("correction acknowledged while it runs");
		*reg(a) &= ~0xf000u;
	} else if (a == 0xf3880034 && v == 0x100) {
	} else if (a == 0xf0103100) { if (v != 0x94ad1800) FAIL("DMA starts from %x", v);
	} else if (a == 0xf0103108) { list_at = v;
	} else if (a == 0xf0103110) {
		if (v != 0x100c800 && v != 0x100c801) FAIL("DMA setting %x", v);
		if (v & 1) { if (fix_until) FAIL("correction started twice"); fix(); }
	} else if (a == 0xf3881008) { if (v & ~0xf0f0u) FAIL("interrupts %x", v); *reg(a) = v;
	} else if (LISTED(colour_fix)) { *reg(a) = v;
	} else if (a == 0xf30b1220) {
		if (v != 0x14bd1000 && v != 0x14e82000) FAIL("scaler reads %x", v);
		scaler_reads = v; *reg(a) = v; if (!fixed_of[v == 0x14e82000]) FAIL("scaler reads a buffer without a picture");
	} else if (a >> 8 == 0xf34000 || a >> 8 == 0xf34001 || a >> 8 == 0xf34002 || a >> 8 == 0xf34003) {
		if (!((a & ~0x210u) == 0xf3400064 && v == 0x15) && !LISTED(colour_clock_on) && !LISTED(colour_clock_off) && !LISTED(colour_open_b)) FAIL("clock %x = %x", a, v);
		if (colour_until) FAIL("clock changed while the colour picture is made");
		if (a == 0xf3400110 || a == 0xf3400310) link_in = 1;
	} else if ((a >> 16 == 0xf30b || a >> 16 == 0xf304) && (LISTED(colour_clock_off) || LISTED(colour_open_b) || LISTED(colour_scale_b) || LISTED(colour_output) || a == 0xf3040004 || (a == 0xf30b1000 && v == 0xf0) || (a == 0xf30b0034 && v == 1))) {
		if (!link_in && !(a == 0xf3040100 && !v)) FAIL("output unit used without its clock");	/* the camera took that one write without it, four times */
		if (a == 0xf3040004) { *reg(a) &= ~v; return; }
		if (a == 0xf30b0034 && v == 1 && colour_until) { if (!getenv("NOCOLOUR")) FAIL("scaler acknowledged while it works"); colour_until = 0; }	/* the way out for a stuck unit, as on the camera in take24 */
		if (LISTED(colour_scale_b) && fix_until) FAIL("scaler started while its picture is corrected");
		if (a == 0xf3040110) link_out = 1;
		*reg(a) = v;
		if (a == colour_scale_b[sizeof(colour_scale_b) / 8 - 1][0] && v == colour_scale_b[sizeof(colour_scale_b) / 8 - 1][1]) {
			if (!link_out || !scaler_reads) FAIL("scaler started without its output or picture");
			if (link_of[0] != link_of[1]) FAIL("the scaler sends to link %u, the output unit listens to link %u", link_of[1], link_of[0]);
			colour_until = t + COLOUR_US; colours++; link_out = scaler_reads = 0;
			fprintf(stderr, "sim: colour picture %u of raw picture %u, on the screen: %u\n", colours, fixed_of[*reg(0xf30b1220) == 0x14e82000], fixed_of[rd(0xf3441220) == 0x94e82000]);
		}
	} else if (a >> 8 == 0xf34021 && (LISTED(colour_open_b) || LISTED(colour_scale_b) || LISTED(colour_output))) { *reg(a) = v;
	} else {
		sim_wr(a, v);
	}
}
