/*
 * Runs in the loader module just before the switch, to find out why pictures stop. Results go to CHECK_LOG, tools/live_takeover.py fetches them.
 * 1. SONY: record the picture registers at full speed while Sony's software still runs.
 * 2. SILENT: all of Sony's software is stopped (the caller did that). Write nothing, only record.
 * 3. Start each picture like frames.c with cg2t. 4. The same with cG2t. 5. The same as 3, and load the sensor message 14 ms after the start was armed, where Sony does it.
 * The includer has rd(), wr() and pet(). Time is the camera's 2 MHz counter.
 */
#include "../initramfs/picture.h"

#define CHECK_LOG	0x90f08000u	/* between the loader's page table and the register samples */
#define CHECK_SIZE	0x8000u
#define CHECK_MAGIC	0x4b434843u
#define CHECK_MAX	((CHECK_SIZE - 16) / 12)
#define TICKS_PER_MS	2000u

enum { STAGE = 0xffffff00, EVENT = 0xffffff01, SYNC = 0xffffff10 };	/* log keys that are not register addresses */
struct check_log { unsigned int magic, count, lost, spare, entry[CHECK_MAX][3]; };	/* time, key, value */

/* The third message of Sony's live view mode setup (190e68), loaded to be sent by the hardware at the next frame sync. Made from the script that tools/live_scripts.py traced. */
static const unsigned int message_head[][2] = { { 0xfc088800, 0 }, { 0xfc088808, 1 }, { 0xfc088304, 0 }, { 0xfc088308, 2 }, { 0xfc088300, 1 }, { 0xfc08830c, 0 } };
static const unsigned char message[] = {
	0x81, 0x04, 0x81, 0x00, 0x9c, 0x08, 0x81, 0x07, 0x81, 0x01, 0x2a, 0x00, 0x00, 0x00, 0x00, 0x81,
	0x04, 0x81, 0x00, 0x85, 0x44, 0x81, 0x04, 0x81, 0x00, 0x8d, 0x30, 0x81, 0x04, 0x81, 0x00, 0xa1,
	0x40, 0x00,
};	/* one byte per register from fc088340 */

static const unsigned int seen[] = { 0xfc080104, 0xfc080108, 0xfc0a2210, 0xfc0a2218, 0xfc02a00c, 0xfc088300, 0xfc0100f0, 0xfc0100f8, 0xfc0100fc, 0xfc01ff00, 0xf3120038, 0xf3c30004, 0xf3c30030 };
#define SEEN (sizeof(seen) / sizeof(seen[0]))
static unsigned int before[SEEN];

static unsigned int now(void) { return rd(0xf3c300e0); }

static void note(volatile struct check_log *log, unsigned int key, unsigned int value)
{
	unsigned int n = log->count;

	if (n >= CHECK_MAX) {
		log->lost++;
		return;
	}
	log->entry[n][0] = now();
	log->entry[n][1] = key;
	log->entry[n][2] = value;
	log->count = n + 1;
}

static void look(volatile struct check_log *log, int all)
{
	for (unsigned int i = 0; i < SEEN; i++) {
		unsigned int v = rd(seen[i]);

		if (all || v != before[i])
			note(log, seen[i], v);
		before[i] = v;
	}
}

/* Only records. The round limit ends it if the counter stands still. */
static void watch(volatile struct check_log *log, unsigned int stage, unsigned int ms)
{
	unsigned int begin = now();

	note(log, STAGE, stage);
	look(log, 1);
	for (unsigned int round = 0; now() - begin < ms * TICKS_PER_MS && round < 400000; round++) {
		look(log, 0);
		pet();
	}
}

static void load_message(void)
{
	SET(message_head);
	for (unsigned int i = 0; i < sizeof(message); i++)
		wr(0xfc088340 + 4 * i, message[i]);
}

static void loop(volatile struct check_log *log, unsigned int stage, unsigned int ms, int again, int send)
{
	unsigned int begin = now(), ticks = 0, started = 0, waiting = 0, due = 0, load = 0, armed_at = 0, v;
	unsigned int bank = (rd(FE_REQUEST) >> 4 & 1) ^ !(rd(FE_REQUEST) & 1);

	note(log, STAGE, stage);
	look(log, 1);
	for (unsigned int round = 0; now() - begin < ms * TICKS_PER_MS && round < 400000; round++) {
		unsigned int n = rd(0xfc01ff00);

		look(log, 0);
		pet();
		if (n < EVENTS && events[n].status && (v = rd(events[n].status) & events[n].bit)) {
			wr(events[n].clear, v);
			wr(0xfc01ff00, 1);
			note(log, EVENT, n);
			if (n == 12 && ++ticks & 1) {
				arm(again);
				started = 1;
				load = send;
				armed_at = now();
			} else if (started && (n == 12 || n == 11) && !waiting) {
				waiting = 1;
				due = now();
			}
		}
		if (waiting && now() - due > 2 * TICKS_PER_MS) {
			disarm();
			waiting = 0;
			if (!(rd(FE_STATUS) & 0x10u << bank)) {
				wr(FE_REQUEST, (rd(FE_REQUEST) & ~BANK_BITS) | bank << 4 | 1);
				bank ^= 1;
			}
		}
		if (load && now() - armed_at > 14 * TICKS_PER_MS) {
			load = 0;
			if (!rd(0xfc088300))
				load_message();
		}
		v = rd(0xf3c30004) & 0xf0;
		for (unsigned int i = 4; i < 8; i++)
			if (v >> i & 1) {
				wr(0xf3c30008, 1u << i);
				note(log, SYNC + i, rd(0xf3c30020 + 4 * i));
			}
	}
	disarm();
}

static void check_sony(volatile struct check_log *log)
{
	log->count = log->lost = 0;
	log->magic = CHECK_MAGIC;
	watch(log, 1, 240);
}

static void check_stopped(volatile struct check_log *log)
{
	watch(log, 2, 100);
	loop(log, 3, 300, 0, 0);
	loop(log, 4, 300, 1, 0);
	loop(log, 5, 300, 0, 1);
	note(log, STAGE, 6);
}
