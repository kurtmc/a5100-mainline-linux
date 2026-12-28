/*
 * Runs in the loader module just before the switch, to find out why pictures stop. Results go to CHECK_LOG, tools/live_takeover.py fetches them.
 * 1. Record the picture registers and all interrupts at full speed while Sony's software runs.
 * 7. Find out when it does something that the picture needs and that is not known: freeze it for a part of one picture, always until 9.3 ms after the start, and begin the freeze 0.5 ms earlier each time.
 *    The first freeze that spoils the picture begins just before the unknown step. A spoiled picture jams the start for good, so this ends the check.
 * 8. Wait for a good moment to stop it: the chain and the start are ready for the next picture.
 * 2. All of Sony's software is stopped (the caller did that). Take over its picture and go on in its order. 3. Rest. 4. Start again from rest, chain first. 5. The same without the sensor message.
 * The includer has rd(), wr(), pet(), freeze() and thaw(). Time is the camera's 2 MHz counter.
 */
#include "../initramfs/picture.h"

#define CHECK_LOG	0x90f08000u	/* between the loader's page table and the register samples */
#define CHECK_SIZE	0x8000u
#define CHECK_MAGIC	0x4b434843u
#define CHECK_MAX	((CHECK_SIZE - 32) / 12)
#define TICKS_PER_MS	2000u

enum { STAGE = 0xffffff00, EVENT = 0xffffff01, STEP = 0xffffff02, UNIT = 0xffffff03, READY = 0xffffff04, FREEZE = 0xffffff05, RESULT = 0xffffff06, IRQ = 0xffffff07 };	/* log keys that are not register addresses */
struct check_log { unsigned int magic, count, lost, still_held, held[4], entry[CHECK_MAX][3]; };	/* held: how many freezes held 0 to 3 other processors. entry: time, key, value */

static const unsigned int seen[] = { 0xfc080104, 0xfc080108, 0xfc0a2210, 0xfc0a2218, 0xfc02a00c, 0xfc088300, 0xfc0100f0, 0xfc0100f4, 0xfc01f000, 0xfc0a0014, 0xfc0a0020, 0xfc0100f8, 0xfc0100fc, 0xfc01ff00, 0xf3120038, 0xf3c30004, 0xf3c30030, 0xf3402028, 0xf3000410, 0xf3020610, 0xf3000048, 0xf3120048, 0xf3881000, 0xf38812a0 };
#define SEEN (sizeof(seen) / sizeof(seen[0]))
static unsigned int before[SEEN];

static void note(volatile struct check_log *log, unsigned int key, unsigned int value)
{
	unsigned int n = log->count;

	if (n >= CHECK_MAX) {
		log->lost++;
		return;
	}
	log->entry[n][0] = ticks();
	log->entry[n][1] = key;
	log->entry[n][2] = value;
	log->count = n + 1;
}

/* few: only what tells whether the front end took the picture. */
static void look(volatile struct check_log *log, int all, int few)
{
	for (unsigned int i = 0; i < SEEN; i++) {
		if (few && seen[i] != 0xfc0a0020 && seen[i] != FE_STATUS)
			continue;
		unsigned int v = rd(seen[i]) & (seen[i] == FE_STATUS ? 0xff00ffff : ~0u);	/* without the line counter, it fills the log */

		if (all || v != before[i])
			note(log, seen[i], v);
		before[i] = v;
	}
}

/* Notes each interrupt line from 32 to 223 that newly waits for a processor or is being handled. */
static void interrupts(volatile struct check_log *log, int silent)
{
	static unsigned int last[6];

	for (unsigned int i = 0; i < 6; i++) {
		unsigned int v = rd(0xf8001204 + 4 * i) | rd(0xf8001304 + 4 * i), new = v & ~last[i];

		last[i] = v;
		for (unsigned int k = 0; new && k < 32; k++)
			if (!silent && new >> k & 1)
				note(log, IRQ, 32 + 32 * i + k);
	}
}

/* Waits until the counter has passed t. False if it stands still. */
static int until(unsigned int t)
{
	for (unsigned int round = 0; round < 1000000; round++)
		if ((int)(ticks() - t) >= 0)
			return 1;
	return 0;
}

static int until_half(unsigned int half)
{
	unsigned int begin = ticks();

	for (unsigned int round = 0; round < 400000 && ticks() - begin < 100 * TICKS_PER_MS; round++)
		if ((rd(HALF) & 1) == half)
			return 1;
	return 0;
}

#define FREEZE_END	9300
/* One freeze that begins us after a start (before it if negative). Returns 1 if this picture and the next one were taken, 0 if not, -1 if there is no picture cycle. */
static int freeze_test(volatile struct check_log *log, int us)
{
	for (int tries = 0; tries < 8; tries++) {
		unsigned int half = us >= 0, at, start, taken, asked = 0, ran, good;

		if (!until_half(!half) || !until_half(half))
			return -1;
		at = rd(0xf3c30038) + 2 * (half ? us : 20000 + us);	/* the time of that sync */
		start = at - 2 * us;
		if (!until(at))
			return -1;
		if (ticks() - at > 2 * 200)	/* Sony's software took this processor in between */
			continue;
		ran = freeze();
		log->held[ran & 3]++;
		if (ran != 3) {
			thaw();
			continue;
		}
		for (unsigned int i = 0; i < SEEN; i++)
			before[i] = rd(seen[i]) & (seen[i] == FE_STATUS ? 0xff00ffff : ~0u);
		interrupts(log, 1);
		note(log, FREEZE, us);
		taken = rd(FE_STATUS) >> 24;
		while ((int)(ticks() - start) < 2 * FREEZE_END) {
			look(log, 0, 1);
			interrupts(log, 0);
			if (us < 3100 && !asked && (int)(ticks() - start) >= 2 * 2450) {	/* Sony cannot ask for the picture in time */
				unsigned int bank = ~rd(FE_REQUEST) >> 4 & 1;

				asked = 1;
				if (!(rd(FE_REQUEST) & 1) && bank_ready(bank)) {
					bank_load(bank);
					wr(FE_REQUEST, (rd(FE_REQUEST) & ~BANK_BITS) | bank << 4 | 1);
				}
			}
		}
		thaw();
		until(start + 2 * 14000);
		good = (rd(FE_STATUS) >> 24) - taken & 0xff;
		until(start + 2 * 43000);
		ran = rd(START);
		until(start + 2 * 54000);
		taken = (rd(FE_STATUS) >> 24) - taken & 0xff;
		note(log, RESULT, taken << 16 | good << 8 | ran >> 16);
		return good == 1 && taken == 2;
	}
	note(log, RESULT, 0xffffffff);
	return 1;
}

/* Only records. With settle, it also waits for a moment when a chain and a start have both been ready for that many us. The round limit ends it if the counter stands still. */
static void watch(volatile struct check_log *log, unsigned int stage, unsigned int ms, unsigned int settle)
{
	unsigned int begin = ticks(), since = begin, us, ready = 1;	/* ready when it began: it is not known for how long */

	note(log, STAGE, stage);
	look(log, 1, 0);
	for (unsigned int round = 0; round < 400000; round++) {
		look(log, 0, 0);
		if (stage == 1)
			interrupts(log, 0);
		if (!(rd(CAPTURE) == 1 && rd(OUTPUT) == 1 && rd(MESSAGE_WAITS) == 1 && rd(START) == 0 && rd(0xfc080108) & 0x10))
			ready = 0;
		else if (!ready++)
			since = ticks();
		us = (ticks() - since) / 2;
		if (ticks() - begin >= ms * TICKS_PER_MS && (!settle || (ready && us >= settle && us < 3 * settle) || ticks() - begin >= 4 * ms * TICKS_PER_MS))
			break;
	}
	note(log, READY, settle && ready ? us : 0);
}

static void rest(volatile struct check_log *log)
{
	unsigned int begin = ticks();

	note(log, STAGE, 3);
	look(log, 1, 0);
	for (unsigned int round = 0; round < 400000 && ticks() - begin < 60 * TICKS_PER_MS; round++) {
		look(log, 0, 0);
		pet();
	}
}

static void loop(volatile struct check_log *log, unsigned int stage, unsigned int ms, int send, int sony_order)
{
	unsigned int begin = ticks(), v;
	struct cycle c;
	int n;

	note(log, STAGE, stage);
	look(log, 1, 0);
	cycle_begin(&c);
	c.sony_order = sony_order;
	for (unsigned int round = 0; round < 400000 && ticks() - begin < (ms + 100) * TICKS_PER_MS && (ticks() - begin < ms * TICKS_PER_MS || !cycle_rests(&c)); round++) {
		look(log, 0, 0);
		pet();
		if ((n = front_end_event()) >= 0)
			note(log, EVENT, n);
		if ((n = cycle_step(&c, send)) != NOTHING)
			note(log, STEP, n);
		if ((v = unit_interrupts(&c)))
			note(log, UNIT, v);
	}
	if (c.armed)
		disarm(&c);
}

/* Returns whether pictures still run. */
static int check_sony(volatile struct check_log *log)
{
	int good = 1;

	log->count = log->lost = log->still_held = 0;
	for (int i = 0; i < 4; i++)
		log->held[i] = 0;
	log->magic = CHECK_MAGIC;
	interrupts(log, 1);
	watch(log, 1, 120, 0);
	note(log, STAGE, 7);
	for (int us = 8000; good == 1 && us >= -3500; us -= 500)
		good = freeze_test(log, us);
	if (good == 1)
		watch(log, 8, 80, 200);
	return good == 1;
}

static void check_stopped(volatile struct check_log *log, int good)
{
	if (good) {
		loop(log, 2, 400, 1, 1);
		rest(log);
		loop(log, 4, 300, 1, 0);
		loop(log, 5, 200, 0, 0);
	}
	note(log, STAGE, 6);
}
