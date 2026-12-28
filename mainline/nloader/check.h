/*
 * Runs in the loader module just before the switch, to find out why pictures stop. Results go to CHECK_LOG, tools/live_takeover.py fetches them.
 * 1. Record the picture registers at full speed while Sony's software still runs, and return at a good moment to stop it: the chain and the start are ready for the next picture.
 * 2. All of Sony's software is stopped (the caller did that). Take over its picture and go on in its order. 3. Rest. 4. Start again from rest, chain first. 5. The same without the sensor message.
 * The includer has rd(), wr() and pet(). Time is the camera's 2 MHz counter.
 */
#include "../initramfs/picture.h"
#include "shots.h"

#define CHECK_LOG	0x90f08000u	/* between the loader's page table and the register samples */
#define CHECK_SIZE	0x8000u
#define CHECK_MAGIC	0x4b434843u
#define CHECK_MAX	((CHECK_SIZE - 16) / 12)
#define TICKS_PER_MS	2000u

enum { STAGE = 0xffffff00, EVENT = 0xffffff01, STEP = 0xffffff02, UNIT = 0xffffff03, READY = 0xffffff04 };	/* log keys that are not register addresses */
struct check_log { unsigned int magic, count, lost, spare, entry[CHECK_MAX][3]; };	/* time, key, value */

/* All registers of shot_list, twice in each of the first two pictures of stage 1 and of stage 2. Sony's software and hardware are quiet at these times. */
#define SHOT_LOG	0x90fe0000u	/* behind the last register sample */
#define SHOT_SIZE	0x8000u
#define SHOT_MAGIC	0x544f4853u
#define SHOTS		8
static const unsigned int shot_at[2] = { 4400, 7500 };	/* us after the start */
struct shots { unsigned int magic, count, words, spare; struct { unsigned int stage, at, end, value[SHOT_WORDS]; } shot[SHOTS]; };
_Static_assert(sizeof(struct shots) <= SHOT_SIZE, "too many shots");

static void shoot(volatile struct shots *s, unsigned int stage, unsigned int most)
{
	unsigned int n = s->count, sync_at = rd(0xf3c30038), us = (ticks() - sync_at) / 2, k = 0;

	if (n >= most || !(rd(HALF) & 1) || us - shot_at[n & 1] >= 200)	/* the late ones wait for the next picture, so that the order stays */
		return;
	s->shot[n].stage = stage;
	s->shot[n].at = us;
	for (unsigned int i = 0; i < sizeof(shot_list) / sizeof(shot_list[0]); i++)
		for (unsigned int w = 0; w < shot_list[i][1]; w++)
			s->shot[n].value[k++] = rd(shot_list[i][0] + 4 * w);
	s->shot[n].end = (ticks() - sync_at) / 2;
	s->count = n + 1;
}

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
static void watch(volatile struct check_log *log, volatile struct shots *shots, unsigned int stage, unsigned int ms, unsigned int settle)
{
	unsigned int begin = ticks(), since = begin, us, ready = 1;	/* ready when it began: it is not known for how long */

	note(log, STAGE, stage);
	look(log, 1);
	for (unsigned int round = 0; round < 400000; round++) {
		look(log, 0);
		if (settle)
			shoot(shots, stage, SHOTS / 2);
		else
			pet();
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
		shoot(shots, stage, SHOTS);
	}
	if (c.armed)
		disarm(&c);
}

static void check_sony(volatile struct check_log *log, volatile struct shots *shots)
{
	log->count = log->lost = 0;
	log->magic = CHECK_MAGIC;
	shots->count = 0;
	shots->words = SHOT_WORDS;
	shots->magic = SHOT_MAGIC;
	watch(log, shots, 1, 160, 200);
}

static void check_stopped(volatile struct check_log *log, volatile struct shots *shots)
{
	loop(log, shots, 2, 400, 1, 1);
	watch(log, shots, 3, 60, 0);
	loop(log, shots, 4, 300, 1, 0);
	loop(log, shots, 5, 200, 0, 0);
	note(log, STAGE, 6);
}
