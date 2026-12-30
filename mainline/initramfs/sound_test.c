/*
 * A test of sound.h on a PC with the pretend hardware of sound_sim.h.
 * sound_test order	prints every write as "address value", in parts, for tools/av_sound.py check, which has the same from Sony's software
 * sound_test faults	each thing that can go wrong: no register without its clock, no chip selected afterwards, and an end
 * gcc -Wall -Wextra -Wno-unused-function -o build/sound_test mainline/initramfs/sound_test.c && build/sound_test faults
 */
#include <stdio.h>
#include <string.h>

static int quiet;
#define SIM_WRITES(addr, value) (quiet ? 0 : printf("%08x %x\n", addr, value))
#include "sound_sim.h"
static unsigned long long clock_us;
static unsigned long long sim_us(void) { return clock_us; }
static short memory[0x20000];
static short *sim_memory(unsigned int addr) { return memory + (addr - 0x8a000000) / 2; }
static void sound_wait(unsigned int us) { clock_us += us; }
#include "sound.h"

static int codec_step(void)
{
	int bad = codec_send();

	sound_wait(SOUND_FRAME);
	return bad;
}

#define RING	0x8a000000
#define RING2	0x8a020000	/* av_sound.py gives Sony's software the same */
#define BYTES	0x10000
static void part(const char *name)
{
	if (!quiet)
		printf("= %s\n", name);
}

static void order(void)
{
	part("start"); sound_clock_on(); sound_start();
	part("play"); sound_play_way();
	part("play start"); sound_play(RING2, BYTES, RING2); sound_wait(SOUND_FRAME); sound_play_on();
	part("off"); sound_off();
	part("record"); sound_record(RING, BYTES); sound_wait(SOUND_FRAME);
	part("record play"); sound_play(RING, BYTES, RING); sound_wait(SOUND_FRAME); sound_play_on();
	part("record off"); sound_off();
	part("clock off"); sound_clock_off();
	part("codec speaker"); codec_now[0xf] = 0x27; codec_speaker_on(0); codec_speaker_off();
	part("codec mic"); codec_mic_on(); codec_mic_off();
	part("codec mic first"); codec_mic_on(); codec_speaker_on(0); codec_speaker_off(); codec_mic_off();
	part("codec speaker first"); codec_speaker_on(0); codec_mic_on(); codec_mic_off(); codec_speaker_off();
	part("codec both"); codec_speaker_on(0); codec_mic_on(); codec_speaker_off(); codec_mic_off();
	part("codec volume");
	for (int i = 0; i < CODEC_VOLUMES; i++) {
		codec_now[0xf] = codec_volumes[i];
		codec_step();
	}
}

static int bad;
static void check(int ok, const char *what)
{
	printf("%s %s\n", ok ? "good" : "BAD ", what);
	bad += !ok;
}

static void faults(void)
{
	unsigned int bursts;

	quiet = 1;
	order();
	check(!sim.wrong && !sim_clocked(), "everything once: no register without its clock, and off at the end");
	check((sim.plain[1] & 0xc) == 0xc && (sim.plain[5] & 0x40) && !(sim.port[4] >> 24), "no chip is selected afterwards");
	check(!memcmp(sim.codec, codec_now, 0x30), "the codec chip has what this side thinks it has");
	sim.plain[1] = 8;	/* the screen's pin belongs to the port */
	codec_step();
	check((sim.plain[1] & 0xc) == 8, "the screen's select pin is as it was");

	sim.fault = SIM_NO_PLL;
	check(sound_clock_found() == -1, "a PLL that doesn't run is seen");
	sim.fault = SIM_PORT_BUSY;
	bursts = sim.bursts;
	check(codec_send() == -1 && sim.bursts == bursts, "nothing is sent while the port is busy");
	sim.fault = SIM_PORT_STUCK;
	check(codec_speaker_on(0) == -1 && codec_speaker_off() == -1 && codec_now[4] == 0x1e && !codec_speaker_runs(), "a port that doesn't end is reported, and off is still sent");
	check((sim.plain[1] & 8) && !(sim.port[4] >> 24), "and no chip stays selected");
	sim.fault = SIM_FINE;
	sound_clock_on();
	sound_start();
	sound_play_way();
	sound_play(RING, BYTES, RING);
	sim.fault = SIM_RING_STUCK;
	check(sound_off() == -1 && sim_clocked(), "a ring that doesn't end is reported, the clock stays");
	sim.fault = SIM_FINE;
	check(!sound_off(), "it can be stopped later");
	sound_clock_off();
	check(!sim.wrong, "still nothing without its clock");

	check(sound_clock_found() == 0, "the clock is seen to be off");
	sim.divider = 0x100;
	sound_clock_on();
	check(rd(0xf3400148) == 0x114, "the divider reads back what the real one does");
	check(sound_clock_found() == 1, "the clock is seen to be on");
}

int main(int argc, char **argv)
{
	sim.plain[1] = 0xc;	/* between two transfers all three are plain pins */
	sim.plain[5] = 0x40;
	if (argc > 1 && !strcmp(argv[1], "order"))
		order();
	else
		faults();
	return bad != 0;
}
