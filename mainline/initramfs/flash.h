#pragma once
/*
 * The built-in flash, as far as it is traced in Sony's software. Nothing here charges it or fires it, this file only reads the state messages.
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
