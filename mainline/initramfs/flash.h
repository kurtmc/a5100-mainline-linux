#pragma once
/*
 * The built-in flash, as far as it is traced in Sony's software: the state messages, and the signal for the pre-flash. The permission to charge is in front.h, the talk about a photo in shutter.h.
 * The power chip (the CA, see shutter.h) does all the work: it charges the capacitor, measures its voltage, and gives the fire pulse when the shutter is fully open. This side only allows it.
 * Both sides send their state in frames of 128 bytes: a kind, 0, the size of the entries, 0, then entries { number, size, 0, 0, data }, and a sum in the last two bytes.
 *
 * This side, entry 0x0a, byte 0, bit 2: the CA may charge. It stops when the bit is clear. Sony sets it from the half pressed button on, and until the CA is full again behind the photo (front.h has the times).
 * The CA, entry 0x0b, byte 12: what the charger does. Entry 0x02, byte 0: what a photo has to wait for. Bit 1 is the flash, it is clear when the flash is ready (1bb64), and always while this side says that the flash is down.
 * What the CA takes care of by itself: it stops to charge after a time that is stored in it (3 to 30 s, 20 s if the stored value makes no sense), it waits at most 300 ms for the open
 * shutter and then does not fire, and it cannot fire while the flash is down. It also keeps the times of the last pulses and sets a mark when they were too many. Probably it refuses then.
 * An error in it (cd30: it charged for too long, or it waited for a signal in vain) sets bit 6 of entry 0x02 and stops the charger. Both stay like this until the camera is switched off and on (cda2, d06e).
 */
#include "shutter.h"

enum { FLASH_FULL = 1, FLASH_CHARGES = 2 };	/* entry 0x0b, byte 12 (ce9c). 0: off. In build/live/states1 it is 0, 2, 1, 0 around each photo */
enum { STATE_FLASH = 0x08, STATE_POWER = 0x0a, STATE_CHARGER = 0x0b };
#define FLASH_MAY_CHARGE 4

/* The data of an entry in a frame with entries (kinds 0x30 and 0x31), or 0. The CA's first entry has the number 0. */
static const unsigned char *state_entry(const unsigned char *frame, unsigned int number, unsigned int least)
{
	unsigned int end = 4 + frame[2];

	if ((frame[0] | 1) != 0x31 || end > CA_PIECE - 2 || ca_sum(frame) != (frame[CA_PIECE - 2] | (unsigned int)frame[CA_PIECE - 1] << 8))
		return 0;
	for (unsigned int i = 4; i + 4 <= end && frame[i + 1]; i += 4 + frame[i + 1])
		if (frame[i] == number)
			return frame[i + 1] >= least && i + 4 + frame[i + 1] <= end ? frame + i + 4 : 0;
	return 0;
}

/* What the charger does, from a frame of the CA: FLASH_ bits, or -1 if the frame does not say */
static int flash_charger(const unsigned char *frame)
{
	const unsigned char *d = state_entry(frame, STATE_CHARGER, 13);

	return d ? d[12] & 7 : -1;
}

/* Does a frame of this side let the CA charge? Look at this before sending any frame: without a traced end it has to be 0. */
static int flash_allowed(const unsigned char *frame)
{
	const unsigned char *d = state_entry(frame, STATE_POWER, 1);

	return d ? !!(d[0] & FLASH_MAY_CHARGE) : -1;
}

/*
 * The signal for the pre-flash. After shutter_flash_step() has returned 0 the CA waits 300 ms at most for its pin P64, and fires the pre-flash when that goes high (24b5e). If it does not, that is an error, see above.
 * The signal is an output of the sync unit, a neighbour of the one that live view sets for every picture (0xf3c04100 in picture.h). Sony writes these four registers in a photo with the flash and at no other time
 * (build/live/still2, 75.40 and 85.43 ms after the full press, by 46a93e). That the output leads to P64 is not measured, but nothing else of this chip moves while the CA waits.
 *
 * Times are counted from the frame's sync in steps of 444 ns (46a7f6, 602fea: ns, rounded). Sony's begins 135 us before the frame ends and is 100 us long (39b000):
 *	frames of 10 ms, as recorded:	10000 - 135 =  9865 us = 22218 = 0x56ca, to  9965 us = 0x57ab
 *	frames of 20 ms, live view:	20000 - 135 = 19865 us = 44741 = 0xaec5, to 19965 us = 0xafa6	Sony's function has this case, it was not recorded
 * Why there: the sensor reads one line after the other from the sync on, and at the end of the frame before all of them collect light, if they do it for the whole 20 ms.
 * What is written takes effect at the next sync. In the recording the signal was written 1.2 ms after the sync at 74.2 ms, and must have come at 94.04: the CA asks for the next message at 94.40, and Sony looks at exactly
 * the pictures that are read from 94.2 and from 104.2 ms on, with the pre-flash and without. It writes "off" one frame after "on", so there is one signal.
 * In live view a picture is read in half 1, so the light has to come at the end of half 0: "on" in half 1, "off" in half 0.
 */
#define SIGNAL		0xf3c04200
#define SIGNAL_COUNT(us)	(((us) * 1000 + 222) / 444)
enum { SIGNAL_FRAME = 20000, SIGNAL_FROM = SIGNAL_FRAME - 135, SIGNAL_LONG = 100, SIGNAL_WRITE = 1200 };	/* us */

static void signal_off(void)
{
	static const unsigned int off[][2] = { { 0, 0x1001 }, { 0, 0x1001 }, { 4, 0x7114 }, { 4, 0x7114 }, { 4, 0x7104 }, { 8, 0 }, { 12, 0 } };

	for (unsigned int i = 0; i < sizeof(off) / sizeof(*off); i++)
		wr(SIGNAL + off[i][0], off[i][1]);
}

static void signal_on(void)
{
	static const unsigned int on[][2] = { { 0, 0x1001 }, { 0, 0x1001 }, { 4, 0x7004 }, { 4, 0x7104 }, { 4, 0x7114 }, { 8, SIGNAL_COUNT(SIGNAL_FROM) }, { 12, SIGNAL_COUNT(SIGNAL_FROM) + SIGNAL_COUNT(SIGNAL_LONG) } };

	for (unsigned int i = 0; i < sizeof(on) / sizeof(*on); i++)
		wr(SIGNAL + on[i][0], on[i][1]);
}

enum { SIGNAL_WAITS, SIGNAL_ON, SIGNAL_OVER };
struct signal { int state; unsigned int at; };	/* at: when it was written, now_us() */

/* Call this all the time while live view runs. half, us: where live view is, us after its last sync, or anything above a frame if that is not known. Returns the state. After SIGNAL_ON it always has to go on until SIGNAL_OVER, or signal_off(). */
static int signal_step(struct signal *s, unsigned int half, unsigned int us)
{
	int here = us >= SIGNAL_WRITE && us < SIGNAL_FRAME / 2;

	if (s->state == SIGNAL_WAITS && half && here) {
		signal_on();
		s->at = now_us();
		s->state = SIGNAL_ON;
	} else if (s->state == SIGNAL_ON && ((!half && here) || now_us() - s->at > SIGNAL_FRAME * 3 / 2)) {
		signal_off();
		s->state = SIGNAL_OVER;
	}
	return s->state;
}
