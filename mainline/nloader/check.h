/*
 * Runs in the loader module just before the switch, to find out why pictures stop. Results go to CHECK_LOG, tools/live_takeover.py fetches them.
 * 1. Record the picture registers at full speed while Sony's software runs.
 * 9. Profile: 4 very short freezes in each of 90 halves of a picture, in the first 4 ms. At each one the held processors write down what they do (profile.h).
 * 10 and up. Swap tests: freeze Sony's software for a part of one picture, until the front end has taken it and the next sensor message is out, and do on this processor what Sony's software would have done. Each test takes over a little more.
 *    The first test that spoils its picture names the step that is wrong or missing. A spoiled picture jams the start for good, so it also ends the check.
 * 8. Wait for a good moment to stop Sony's software: the chain and the start are ready for the next picture.
 * 2. All of Sony's software is stopped (the caller did that). Take over its picture and go on in its order. 3. Rest. 4. Start again from rest, chain first. 5. The same without the sensor message.
 * The includer has rd(), wr(), pet(), freeze(), thaw(), alone(), together(), keep_processor(), name_tasks() and mark_raw(). Time is the camera's 2 MHz counter.
 */
#include "../initramfs/picture.h"
#include "shots.h"

#define CHECK_LOG	0x90f08000u	/* between the loader's page table and the register samples */
#define CHECK_SIZE	0x8000u
#define CHECK_MAGIC	0x4b434843u
#define CHECK_MAX	((CHECK_SIZE - 36) / 12)
#define TICKS_PER_MS	2000u

enum { STAGE = 0xffffff00, EVENT = 0xffffff01, STEP = 0xffffff02, UNIT = 0xffffff03, READY = 0xffffff04, FREEZE = 0xffffff05, RESULT = 0xffffff06, RESCUE = 0xffffff07, PHASE_ON = 0xffffff08 };	/* log keys that are not register addresses */
struct check_log { unsigned int magic, count, lost, still_held, held[4], phase_detect, entry[CHECK_MAX][3]; };	/* held: how many freezes held 0 to 3 other processors. phase_detect: for frames.c. entry: time, key, value */

/* All registers of shot_list, at the freeze of each swap test, and once in its picture and in the first ones of stage 2, just before the front end takes the picture or fails. */
#define SHOT_LOG	0x90fe0000u	/* behind the last register sample */
#define SHOT_SIZE	0x8000u
#define SHOT_MAGIC	0x544f4853u
#define SHOTS		18
#define SHOT_AT		7500	/* us after the start */
struct shots { unsigned int magic, count, words, spare; struct { unsigned int stage, at, end, value[SHOT_WORDS]; } shot[SHOTS]; };
_Static_assert(sizeof(struct shots) <= SHOT_SIZE, "too many shots");

static void shoot_now(volatile struct shots *s, unsigned int stage)
{
	unsigned int n = s->count, sync_at = rd(0xf3c30038), us = (ticks() - sync_at) / 2, k = 0;

	if (n >= SHOTS)
		return;
	s->shot[n].stage = stage;
	s->shot[n].at = us;
	for (unsigned int i = 0; i < sizeof(shot_list) / sizeof(shot_list[0]); i++)
		for (unsigned int w = 0; w < shot_list[i][1]; w++)
			s->shot[n].value[k++] = rd(shot_list[i][0] + 4 * w);
	s->shot[n].end = (ticks() - sync_at) / 2;
	s->count = n + 1;
}

static void shoot(volatile struct shots *s, unsigned int stage)
{
	static unsigned int last;
	unsigned int sync_at = rd(0xf3c30038);

	if (!(rd(HALF) & 1) || (ticks() - sync_at) / 2 - SHOT_AT >= 200 || sync_at == last)
		return;
	last = sync_at;
	shoot_now(s, stage);
}

static const unsigned int seen[] = { 0xfc080104, 0xfc080108, 0xfc0a2210, 0xfc0a2218, 0xfc02a00c, 0xfc088300, 0xfc0100f0, 0xfc0100f4, 0xfc01f000, 0xfc0a0014, 0xfc0a0020, 0xfc0100f8, 0xfc0100fc, 0xfc01ff00, 0xfc099110, 0xfc098280, 0xfc098284, 0xfc0a2710, 0xfc0a2610, 0xfc0a2310, 0xfc0a1110, 0xf3120038, 0xf3c30004, 0xf3c30030, 0xf3402028, 0xf3000410, 0xf3020610, 0xf3000048, 0xf3120048, 0xf3881000, 0xf38812a0 };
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

static void look(volatile struct check_log *log, int all)
{
	for (unsigned int i = 0; i < SEEN; i++) {
		unsigned int v = rd(seen[i]) & (seen[i] == FE_STATUS ? 0xff00ffff : ~0u);	/* without the line counter, it fills the log */

		if (all || v != before[i])
			note(log, seen[i], v);
		before[i] = v;
	}
}

/* Only records. With settle, it also waits for a moment when a chain and a start have both been ready for that many us. The round limit ends it if the counter stands still. */
static void watch(volatile struct check_log *log, unsigned int stage, unsigned int ms, unsigned int settle)
{
	unsigned int begin = ticks(), since = begin, us, ready = 1;	/* ready when it began: it is not known for how long */

	note(log, STAGE, stage);
	look(log, 1);
	phase_detect = 0;
	for (unsigned int round = 0; round < 400000; round++) {
		look(log, 0);
		phase_detect |= phase_seen();
		if (!(rd(CAPTURE) == 1 && rd(OUTPUT) == 1 && rd(MESSAGE_WAITS) == 1 && rd(START) == 0 && rd(0xfc080108) & 0x10))
			ready = 0;
		else if (!ready++)
			since = ticks();
		us = (ticks() - since) / 2;
		if (ticks() - begin >= ms * TICKS_PER_MS && (!settle || (ready && us >= settle && us < 3 * settle) || ticks() - begin >= 4 * ms * TICKS_PER_MS))
			break;
	}
	note(log, READY, settle && ready ? us : 0);
	note(log, PHASE_ON, phase_detect);
	if (phase_detect)
		note(log, PHASE_TABLE + 0x20, rd(PHASE_TABLE + 0x20));	/* where the table is */
}

static void rest(volatile struct check_log *log)
{
	unsigned int begin = ticks();

	note(log, STAGE, 3);
	look(log, 1);
	for (unsigned int round = 0; round < 400000 && ticks() - begin < 60 * TICKS_PER_MS; round++) {
		look(log, 0);
		pet();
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

/* What this processor does in a swap test. Sony's software also finds the interrupts of that time when it goes on. */
enum { WATCH = 0, FRONT_END, JOBS_TOO, SYNC_TOO };
static const struct swap { int us, what; } swaps[] = {	/* us after the start, or before it. The freeze begins up to 30 us late. */
	{ 4000, WATCH },		/* Sony asked for the picture at 3.1 */
	{ 2100, FRONT_END },		/* before Sony's disarm: disarm, copy and ask */
	{ 720, JOBS_TOO },		/* also the writes of the jobs */
};
#define SWAPS (sizeof(swaps) / sizeof(swaps[0]))

static void ask(unsigned int bank)
{
	wr(FE_REQUEST, (rd(FE_REQUEST) & ~BANK_BITS) | bank << 4 | 1);
}

/* The interrupts 72 and 36 that come 0.49 and 0.91 ms after the start, without the line of the next interrupt 36, because it is not known which one is due. */
static void start_interrupts(void)
{
	for (unsigned int i = 0; i <= 2; i += 2)
		if (rd(units[i].status) & units[i].bit)
			for (unsigned int k = 0; k < units[i].writes; k++)
				if (units[i].write[k][0] != 0xf3000024)
					wr(units[i].write[k][0], units[i].write[k][1]);
}

/* Sony's software is late after a freeze. If a start is armed and no chain waits for it, disarm it, or it jams for good. next: the time of the start. Keeps only this processor to itself, for 3.5 ms. */
static void guard(volatile struct check_log *log, unsigned int next)
{
	unsigned int saved = 0;
	struct cycle c;

	until(next - 2 * 3500);
	alone();
	while ((int)(ticks() - next) < -2 * 30)
		if ((int)(ticks() - next) > -2 * 800 && rd(0xfc080108) & 0x10 && !(rd(CAPTURE) == 1 && rd(OUTPUT) == 1)) {
			disarm(&c);
			if (!saved++)
				note(log, RESCUE, rd(CAPTURE) | rd(OUTPUT) << 4);
		}
	together();
}

/* Returns 1 if the picture was taken, 2 if the next message had to be sent by hand, 0 if it was not taken, -1 if no picture was ready. */
static int swap_test(volatile struct check_log *log, volatile struct shots *shots, unsigned int number)
{
	int us = swaps[number].us, what = swaps[number].what;

	for (int tries = 0; tries < 60; tries++) {
		unsigned int half = us >= 0, at, start, taken, ran, bank, end = 16300, step = 0, errors = 0, phase = 0, stuck;
		struct cycle c;

		if (!until_half(!half) || !until_half(half))
			return -1;
		at = rd(0xf3c30038) + 2 * (half ? us : 20000 + us);	/* the time of that sync */
		start = at - 2 * us;
		until(at - 2 * 1000);
		keep_processor(1);
		ran = until(at) && ticks() - at <= 2 * 30 ? freeze() : 9;
		keep_processor(0);
		if (ran == 9)	/* an interrupt came in between */
			continue;
		log->held[ran & 3]++;
		if (ran != 3 || (us < 3000 && rd(FE_REQUEST) & 1) || (half ? !(rd(START) >> 16 & 1) : !(rd(CAPTURE) == 1 && rd(OUTPUT) == 1 && rd(0xfc080108) & 0x10 && !(rd(START) & 1)))) {
			thaw();
			continue;
		}
		note(log, STAGE, 10 + number);
		note(log, FREEZE, (int)(ticks() - start) / 2);
		shoot_now(shots, 10 + number);
		look(log, 1);
		phase_detect = phase_seen();
		note(log, PHASE_ON, phase_detect);
		taken = rd(FE_STATUS) >> 24;
		bank = ~rd(FE_REQUEST) >> 4 & 1;
		for (unsigned int i = 0; i < sizeof(c) / 4; i++)
			((unsigned int *)&c)[i] = 0;
		while ((int)(ticks() - start) < (int)(2 * end)) {
			int now = (int)(ticks() - start) / 2;

			look(log, 0);
			if (rd(0xfc0a0020) && !errors++)
				note(log, EVENT, 10);
			if (us < 1000 && now > 0)
				start_interrupts();
			if (what == SYNC_TOO && step == 0 && now >= 30) {
				sync_work(1, rd(0xf3c30038));
				note(log, STEP, SYNC);
				step = 1;
			}
			if (what == SYNC_TOO && step == 0)
				continue;
			if (what == JOBS_TOO && step == 0) {
				sync_jobs();
				step = 1;
			}
			if (what >= JOBS_TOO && phase_detect && !phase && now >= PHASE_US) {
				phase_start();
				note(log, STEP, PHASE);
				phase = 1;
			}
			if (what >= FRONT_END && step <= 1 && now >= 2400) {
				disarm(&c);
				note(log, STEP, DISARM);
				step = 2;
			} else if (what >= FRONT_END && step == 2 && now >= 2450) {
				if (bank_ready(bank))
					bank_load(bank);
				note(log, STEP, LOAD);
				step = 3;
			} else if (what >= FRONT_END && step == 3 && now >= 3000) {
				ask(bank);
				note(log, STEP, REQUEST);
				step = 4;
			}
			if (now > 4000)
				shoot(shots, 10 + number);
		}
		taken = ((rd(FE_STATUS) >> 24) - taken) & 0xff;
		stuck = rd(MESSAGE_WAITS) & 1;	/* it goes out at 15.7, and without it no next picture comes */
		if (stuck)
			push_message();
		thaw();
		note(log, RESULT, errors << 16 | stuck << 8 | taken);
		for (int i = 1; i <= 3; i++)	/* until it has caught up */
			guard(log, start + 2 * 40000 * i);
		look(log, 0);
		return taken != 1 || errors ? 0 : stuck ? 2 : 1;
	}
	note(log, STAGE, 10 + number);
	note(log, RESULT, 0xffffffff);
	return -1;
}

/* The first 4 ms after every sync, both halves in turn. Two of four times it keeps other tasks off this processor, because what runs here is not recorded. */
static void profile_sony(volatile struct check_log *log)
{
	note(log, STAGE, 9);
	for (unsigned int n = 0; n < 90; n++) {
		unsigned int at;

		if (!until_half(~n & 1) || !until_half(n & 1))
			return;
		at = rd(0xf3c30038) + 2 * (30 + 1000 * (n / 4) / 23);
		if (n & 2)
			keep_processor(1);
		for (int k = 0; k < 4 && until(at + 2 * 1000 * k); k++) {
			freeze();
			thaw();
		}
		if (n & 2)
			keep_processor(0);
	}
	note(log, RESULT, 1);
}

static void loop(volatile struct check_log *log, volatile struct shots *shots, unsigned int stage, unsigned int ms, int send, int sony_order)
{
	unsigned int begin = ticks(), v;
	struct cycle c;
	int n;

	note(log, STAGE, stage);
	look(log, 1);
	cycle_begin(&c);
	c.sony_order = sony_order;
	for (unsigned int round = 0; round < 400000 && ticks() - begin < (ms + 100) * TICKS_PER_MS && (ticks() - begin < ms * TICKS_PER_MS || !cycle_rests(&c)); round++) {
		look(log, 0);
		pet();
		if ((n = front_end_event()) >= 0)
			note(log, EVENT, n);
		if ((n = cycle_step(&c, send)) != NOTHING)
			note(log, STEP, n);
		if ((v = unit_interrupts(&c)))
			note(log, UNIT, v);
		shoot(shots, stage);
	}
	if (c.armed)
		disarm(&c);
}

/* Returns whether pictures still run. */
static int check_sony(volatile struct check_log *log, volatile struct shots *shots)
{
	int good = 1;

	log->count = log->lost = log->still_held = 0;
	for (int i = 0; i < 4; i++)
		log->held[i] = 0;
	log->magic = CHECK_MAGIC;
	shots->count = 0;
	shots->words = SHOT_WORDS;
	shots->magic = SHOT_MAGIC;
	watch(log, 1, 80, 0);
	profile_sony(log);
	for (unsigned int i = 0; i < SWAPS && good == 1; i++)
		good = swap_test(log, shots, i);
	name_tasks();
	if (good)
		watch(log, 8, 80, 200);
	return !!good;
}

static void check_stopped(volatile struct check_log *log, volatile struct shots *shots, int good)
{
	if (good) {
		mark_raw();
		loop(log, shots, 2, 200, 1, 1);
		rest(log);
		loop(log, shots, 4, 160, 1, 0);
		loop(log, shots, 5, 120, 0, 0);
	}
	log->phase_detect = phase_detect;
	note(log, STAGE, 6);
}
