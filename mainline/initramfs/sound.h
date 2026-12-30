#pragma once
/*
 * The sound of the ILCE-5100: the audio block in the processor (0xf3420000) and the codec chip behind it, which has the amplifiers of the speaker and of the two microphones. Used by
 * mainline/drivers/sound-cxd90014.c and tested by sound_test.c.
 * The includer has rd() and wr() for 32 bit registers and sound_wait(MICROSECONDS), which may sleep.
 *
 * Every write here is one of Sony's camera program, in its order. tools/av_sound.py runs that program and compares. The numbers in brackets are offsets in av-cam.bin.
 * Sony's software does one step per picture of the display, 50 times a second, so SOUND_FRAME is the time between two steps.
 *
 * Never read or write the block while its clock is off: that stops the whole processor.
 */
#define SOUND_FRAME	20000
#define SOUND_BLOCK	0xf3420000
#define SOUND_GATES	0xf3400100	/* +0x40 clock gates, +0x48 divider with a mask in the upper half, +0x240 resets. +4 clears */
#define SOUND_GATES_ON	0x515
#define SOUND_PLL	0xf2a20000	/* +0x20 its gate for the sound (+4 sets, +8 clears), +0x1004 bit 0: it runs */
#define SOUND_ARB	0xf2804000	/* order of the ways to memory: +0xc8 reads, +0x1ac writes */
#define SOUND_SYNC	0xf340214c
#define SOUND_PINS	0xf2910000
#define SOUND_PORT	0xf2405200	/* serial port 1. The screen's panel is on it, too */
#define SOUND_PORT_CLOCK 0xf2a30000

/* The rings that the block reads and writes in memory */
#define SOUND_RECORD	0
#define SOUND_PLAY	1
#define SOUND_RING(n)	(SOUND_BLOCK + 0x1000 + 0x400 * (n))	/* +0 address, +4 size, +0xc where to begin, +0x14 where it is, +0x18 where to stop, +0x1c busy, +0x30 order, +0x2c do it */

struct sound_write { unsigned short at; unsigned int value; };
#include "sound_lists.h"
#define SOUND_WRITE(list) sound_write(list, sizeof(list) / sizeof(*(list)))

static void sound_write(const struct sound_write *w, unsigned int count)
{
	for (; count--; w++)
		wr(SOUND_BLOCK + w->at, w->value);
}

static void sound_set(unsigned int at, unsigned int value) { wr(SOUND_BLOCK + at, value); }

static void sound_five(unsigned int addr)
{
	static const unsigned short bits[] = { 0x1, 0x4, 0x10, 0x100, 0x400 };

	for (unsigned int i = 0; i < 5; i++)
		wr(addr, bits[i]);
}

/* (5df4cc) */
static void sound_clock_off(void)
{
	sound_five(SOUND_GATES + 0x44);
	sound_five(SOUND_GATES + 0x244);
	wr(SOUND_PLL + 0x28, 1);
}

/*
 * 1: the clock is on, as Sony's software leaves it. Then it stays on for ever and sound_start() is not needed: Sony's software switches it on once, and nothing was found in it that switches
 * it off (3c2dd8 would, but nobody calls it). Whether anything else in the processor needs it is not known. 0: it is off. -1: the PLL that feeds it does not run. Sony's software starts it, this doesn't.
 * The PLL's register may be read before it runs: Sony's code that starts it waits for this bit (3cdc76), after a 1 to SOUND_PLL + 0x1010 that nothing takes back. That 1 is there because the camera always comes from a normal start of Sony's software.
 * Never read the gate's own register, SOUND_PLL + 0x20: Sony's code reads only +0x24 and +0x28, after it wrote them (3cd5b4), so nothing shows that it is safe.
 */
static int sound_clock_found(void)
{
	if (!(rd(SOUND_PLL + 0x1004) & 1))
		return -1;
	return rd(SOUND_GATES + 0x40) == SOUND_GATES_ON && rd(SOUND_GATES + 0x240) == SOUND_GATES_ON;
}

/* (3c2f08) From off. sound_start() has to follow. */
static void sound_clock_on(void)
{
	wr(SOUND_ARB + 0xc8, rd(SOUND_ARB + 0xc8) & 8);
	wr(SOUND_ARB + 0x1ac, rd(SOUND_ARB + 0x1ac) & 8);
	wr(SOUND_SYNC, 0x21);
	sound_clock_off();
	wr(SOUND_GATES + 0x48, 0x3c0014);	/* bits 2 to 5 become 0x14. It reads back 0x114 */
	wr(SOUND_PLL + 0x24, 1);
	sound_five(SOUND_GATES + 0x240);
	sound_five(SOUND_GATES + 0x40);
	(void)rd(SOUND_GATES + 0x40);	/* the clock is on */
}

static void sound_start(void) { SOUND_WRITE(sound_start_list); }

/* The way from memory to the speaker (3c1ac8, order 0x101 with 3). Silent until sound_play(). */
static void sound_play_way(void) { SOUND_WRITE(sound_play_list); }

/* Plays the ring from BEGIN on. All three are multiples of 64, the address is physical. sound_play_on() has to follow a frame later. */
static void sound_play(unsigned int ring, unsigned int size, unsigned int begin)
{
	wr(SOUND_RING(SOUND_PLAY), ring);
	wr(SOUND_RING(SOUND_PLAY) + 0x04, size);
	wr(SOUND_RING(SOUND_PLAY) + 0x0c, begin);
	sound_set(0x0c10, 0x30001);
	sound_set(0x3c04, 1);
	wr(SOUND_RING(SOUND_PLAY) + 0x30, 0x7c);
	wr(SOUND_RING(SOUND_PLAY) + 0x18, 0xc0000000);	/* an address that never comes */
	wr(SOUND_RING(SOUND_PLAY) + 0x2c, 1);
	wr(SOUND_RING(SOUND_PLAY) + 0x38, 1);
}

static void sound_play_on(void) { sound_set(0x0c10, 1); }

/*
 * Records from both microphones into the ring, and opens a way from the play ring to the speaker around the mixer, which has no time for it now (order 0x101 with 2, microphones 3).
 * Sony plays what it records. Here sound_play() may play another ring. The lists are written as often as Sony does it.
 */
static void sound_record(unsigned int ring, unsigned int size)
{
	SOUND_WRITE(sound_clear_list);
	SOUND_WRITE(sound_mic_list);
	SOUND_WRITE(sound_level_list);
	wr(SOUND_RING(SOUND_RECORD), ring);
	wr(SOUND_RING(SOUND_RECORD) + 0x04, size);
	wr(SOUND_RING(SOUND_RECORD) + 0x0c, ring);
	SOUND_WRITE(sound_mic_list);
	SOUND_WRITE(sound_mic_list);
	sound_set(0x2098, 0x7e);
	sound_set(0x209c, 0x02);
	sound_set(0x2220, 0);
	sound_set(0x221c, 0x1600000);
	sound_set(0x0c3c, 0xa);		/* speaker: from the play ring */
	sound_set(0x3c10, 1);
	sound_set(0x0c30, 4);		/* record ring: from the microphones */
	sound_set(0x3c00, 1);
	wr(SOUND_RING(SOUND_RECORD) + 0x30, 0x7c);
	wr(SOUND_RING(SOUND_RECORD) + 0x2c, 1);
	wr(SOUND_RING(SOUND_RECORD) + 0x38, 1);
	sound_set(0x2c00, 0x11);
	sound_set(0x0c38, 1);
	sound_set(0x0c3c, 0xa);
	wr(SOUND_RING(SOUND_PLAY), ring);
	wr(SOUND_RING(SOUND_PLAY) + 0x04, size);
	wr(SOUND_RING(SOUND_PLAY) + 0x0c, ring);
	sound_set(0x0c10, 0x30000);
	sound_set(0x0c20, 1);
}

/* Stops one ring and leaves the rest as it is. The two writes are the ones of sound_off(). */
static void sound_stop(unsigned int ring)
{
	wr(SOUND_RING(ring) + 0x30, 0xc);
	wr(SOUND_RING(ring) + 0x2c, 1);
}

/* Waits until a ring has ended. -1: it doesn't. */
static int sound_ended(unsigned int ring)
{
	for (unsigned int left = 10; rd(SOUND_RING(ring) + 0x1c) & 3; sound_wait(SOUND_FRAME))
		if (!left--)
			return -1;
	return 0;
}

/* Everything stops, whatever it was (order 0x101 with 0). -1: a ring does not end. Then the clock must stay on. */
static int sound_off(void)
{
	static const unsigned short ways[] = { 0x0c30, 0x0c34, 0x0c38, 0x0c3c, 0x0c40, 0x0c44, 0x0c48, 0x0c4c, 0x0c54 };
	static const unsigned short ends[] = { 0x3c10, 0x3c00, 0x3c04, 0x3c08, 0x3c28, 0x3c24, 0x3c18 };
	unsigned int i, bit;

	sound_set(0x3c00, 1);
	sound_set(0x3c04, 1);
	sound_set(0x3c08, 1);
	for (i = 0; i < 3; i++)
		wr(SOUND_RING(i) + 0x30, 0xc);
	for (i = 0; i < 3; i++)
		wr(SOUND_RING(i) + 0x2c, 1);
	sound_set(0x0c20, 0);
	sound_set(0x0c24, 0);
	for (bit = 16; bit < 18; bit++) {
		sound_set(0x0c10, rd(SOUND_BLOCK + 0x0c10) & ~(1u << bit));
		sound_set(0x0c14, rd(SOUND_BLOCK + 0x0c14) & ~(1u << bit));
	}
	for (i = 0; i < sizeof(ways) / sizeof(*ways); i++)
		sound_set(ways[i], 0);
	for (bit = 0; bit < 2; bit++)
		sound_set(0x2c00, rd(SOUND_BLOCK + 0x2c00) & ~(1u << bit));
	for (bit = 0; bit < 3; bit++)
		sound_set(0x2c14, rd(SOUND_BLOCK + 0x2c14) & ~(1u << bit));
	for (bit = 0; bit < 3; bit++)
		sound_set(0x2c10, rd(SOUND_BLOCK + 0x2c10) & ~(1u << bit));
	sound_set(0x3004, 0);
	sound_set(0x3008, 1);
	sound_wait(SOUND_FRAME);
	sound_set(0x0c10, 0);
	sound_set(0x0c14, 0);
	if (sound_ended(0) || sound_ended(1) || sound_ended(2))
		return -1;
	sound_wait(SOUND_FRAME);
	for (i = 0; i < sizeof(ends) / sizeof(*ends); i++)
		sound_set(ends[i], 0);
	return 0;
}

/*
 * The codec chip. It only listens: 2 bytes with its select pin low, 0x80 + register and value. Sony's software sends all registers again with every frame, this only when one has changed.
 * What the registers do is known from what Sony changes: 0x00 supplies, 0x01 converters (2 microphones, 0xc speaker), 0x04 bit 3 the speaker is silent, 0x08 and 0x0a microphones, 0x0e way
 * of the sound, 0x0f volume. Register 1 is sent twice, first with bit 6 if a converter runs.
 */
#define CODEC_COUNT	44
static const unsigned char codec_order[CODEC_COUNT] = {
	0x00, 0x01, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x12, 0x13, 0x17, 0x18, 0x19, 0x1a,
	0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x01,
};
/* As they are while nothing sounds, except the volume */
static unsigned char codec_now[0x30] = {
	[0x00] = 0x40, [0x03] = 0x01, [0x04] = 0x1e, [0x05] = 0x25, [0x06] = 0x18, [0x08] = 0x10, [0x0e] = 0x20, [0x0f] = 0x04 /* codec_volumes[CODEC_VOLUME_FIRST] */, [0x10] = 0x25, [0x12] = 0x02,
};
#define CODEC_MIC	0x02
#define CODEC_SPEAKER	0x0c
#define CODEC_VOLUMES	16
#define CODEC_VOLUME_FIRST 1	/* the quietest that is not silence. Sony's software had the loudest in every recording */
static const unsigned char codec_volumes[CODEC_VOLUMES] = { 0x00, 0x04, 0x0d, 0x11, 0x16, 0x1b, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27 };	/* (5ac7c) */

static int codec_speaker_runs(void) { return codec_now[0x01] & CODEC_SPEAKER; }
static int codec_mic_runs(void) { return codec_now[0x01] & CODEC_MIC; }

static void sound_port_go(unsigned int bits) { wr(SOUND_PORT, rd(SOUND_PORT) | bits); }

/* All registers of the chip in one transfer (42acf4). Nobody else may use the port meanwhile. -1: the port is busy or doesn't end. */
static int codec_send(void)
{
	static const struct { unsigned char at, value; } setup[] = {
		{ 0x4c, 0 }, { 0x00, 0x1c }, { 0x04, 0x41 }, { 0x08, 0 }, { 0x0c, 0xff }, { 0x14, 0x05 }, { 0x18, 0 }, { 0x1c, 0 }, { 0x20, 0 }, { 0x24, 0 }, { 0x28, 0 }, { 0x2c, 0 },
		{ 0x30, 0 }, { 0x34, 0 }, { 0x38, 0 }, { 0x3c, 0 }, { 0x44, 0 }, { 0x48, 0 }, { 0x10, 0x01 }, { 0x08, 0 }, { 0x08, 0 },
	};
	unsigned int i, word = 0, left = 50, screen;

	/* Without its clock the port must not be read. */
	if ((rd(SOUND_PORT_CLOCK + 0xb0) & 0x1000) && (rd(SOUND_PORT_CLOCK + 0x30) & 0x02000000) && (rd(SOUND_PORT) & 0x22000000))
		return -1;
	/* Pins 5.6, 1.2 and 1.3 select the chips on this port. As plain pins they select nothing. */
	screen = !(rd(SOUND_PINS + 0x130) & 4);
	wr(SOUND_PINS + 0x534, 0x40);
	wr(SOUND_PINS + 0x134, 4);
	wr(SOUND_PINS + 0x134, 8);
	wr(SOUND_PINS + 0x138, 8);
	wr(SOUND_PORT_CLOCK + 0xb4, 0x1000);
	wr(SOUND_PORT_CLOCK + 0x34, 0x02000000);
	(void)rd(SOUND_PORT_CLOCK + 0x30);	/* the clock is on. The display driver needs it, too, so it stays on */
	sound_port_go(0x80000000);
	sound_port_go(0x40000000);
	for (i = 0; i < sizeof(setup) / sizeof(*setup); i++)
		wr(SOUND_PORT + setup[i].at, (unsigned int)setup[i].value << 24);
	for (i = 0; i < CODEC_COUNT; i++) {
		unsigned int reg = codec_order[i], value = codec_now[reg];

		if (i == 1 && value)
			value |= 0x40;
		word |= (0x80 | reg | value << 8) << 16 * (i & 1);
		if (i & 1) {
			wr(SOUND_PORT + 0x100 + 2 * (i - 1), word);
			word = 0;
		}
	}
	sound_port_go(0x80000000);
	sound_port_go(0x40000000);
	wr(SOUND_PORT + 0x04, 0x61000000);
	wr(SOUND_PORT + 0x0c, 0x01000000);
	wr(SOUND_PORT + 0x40, (CODEC_COUNT - 1) << 24);
	sound_port_go(0x20000000);
	do	/* 176 us */
		sound_wait(200);
	while ((rd(SOUND_PORT) & 0x22000000) && --left);
	wr(SOUND_PINS + 0x534, 0x40);
	wr(SOUND_PINS + 0x134, 4);
	wr(SOUND_PINS + 0x134, 8);
	wr(SOUND_PORT, rd(SOUND_PORT) & ~0x20000000);
	wr(SOUND_PORT + 0x10, 0);
	if (screen)
		wr(SOUND_PINS + 0x138, 4);	/* as it was */
	return left ? 0 : -1;
}

/* The steps of the speaker and of the microphones (command 2 and 0 of 56188), one per frame. codec_step() sends, waits and returns 0 or -1. The sound has to wait 6 frames after the last one (290e2). */
#define CODEC_SETTLE	6
static int codec_step(void);

static void codec_silent(int silent) { codec_now[0x04] = silent ? 0x1e : 0x16; }

static int codec_speaker_on(int silent)
{
	codec_now[0x00] |= 0x60;
	codec_now[0x0e] = 0x24;
	if (codec_step())
		return -1;
	codec_now[0x01] |= CODEC_SPEAKER;
	if (codec_step())
		return -1;
	if (silent)
		return 0;
	codec_silent(0);
	return codec_step();
}

/* Silent first, so that nothing cracks. It goes on after a failure: off is always right. */
static int codec_speaker_off(void)
{
	int bad;

	codec_silent(1);
	if (!codec_mic_runs())
		codec_now[0x0e] = 0x20;
	bad = codec_step();
	codec_now[0x01] &= ~CODEC_SPEAKER;
	if (!codec_mic_runs())
		codec_now[0x00] = 0x40;
	return codec_step() | bad;
}

static int codec_mic_on(void)
{
	codec_now[0x00] = 0x70;
	codec_now[0x01] |= CODEC_MIC;
	codec_now[0x08] = 0x50;
	codec_now[0x0a] = 0x08;
	codec_now[0x0e] = 0x28;
	return codec_step();
}

static int codec_mic_off(void)
{
	codec_now[0x00] = codec_speaker_runs() ? 0x60 : 0x40;
	codec_now[0x01] &= ~CODEC_MIC;
	codec_now[0x08] = 0x10;
	codec_now[0x0a] = 0;
	if (!codec_speaker_runs())
		codec_now[0x0e] = 0x20;
	return codec_step();
}
