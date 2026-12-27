/*
 * Runs in the loader module just before the switch, to find out why pictures stop. Results go to CHECK_LOG, tools/live_takeover.py fetches them.
 * 1. SONY: record the picture registers at full speed while Sony's software still runs.
 * 2. SILENT: all of Sony's software is stopped (the caller did that). Write nothing, only record.
 * 3. Do the work for each picture like frames.c does. 4. The same, and load the sensor message each time.
 * The includer has rd(), wr() and pet(). Time is the camera's 2 MHz counter.
 */
#include "../initramfs/picture.h"

#define CHECK_LOG	0x90f08000u	/* between the loader's page table and the register samples */
#define CHECK_SIZE	0x8000u
#define CHECK_MAGIC	0x4b434843u
#define CHECK_MAX	((CHECK_SIZE - 16) / 12)
#define TICKS_PER_MS	2000u

enum { STAGE = 0xffffff00, EVENT = 0xffffff01, STEP = 0xffffff02, UNIT = 0xffffff03 };	/* log keys that are not register addresses */
struct check_log { unsigned int magic, count, lost, spare, entry[CHECK_MAX][3]; };	/* time, key, value */

static const unsigned int seen[] = { 0xfc080104, 0xfc080108, 0xfc0a2210, 0xfc0a2218, 0xfc02a00c, 0xfc088300, 0xfc0100f0, 0xfc0100f8, 0xfc0100fc, 0xfc01ff00, 0xf3120038, 0xf3c30004, 0xf3c30030, 0xf3402028, 0xf3000410, 0xf3020610, 0xf3000048, 0xf3120048 };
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
		unsigned int v = rd(seen[i]);

		if (all || v != before[i])
			note(log, seen[i], v);
		before[i] = v;
	}
}

/* Only records. The round limit ends it if the counter stands still. */
static void watch(volatile struct check_log *log, unsigned int stage, unsigned int ms)
{
	unsigned int begin = ticks();

	note(log, STAGE, stage);
	look(log, 1);
	for (unsigned int round = 0; ticks() - begin < ms * TICKS_PER_MS && round < 400000; round++) {
		look(log, 0);
		pet();
	}
}

static void loop(volatile struct check_log *log, unsigned int stage, unsigned int ms, int send)
{
	unsigned int begin = ticks(), v;
	struct cycle c;
	int n;

	note(log, STAGE, stage);
	look(log, 1);
	cycle_begin(&c);
	for (unsigned int round = 0; ticks() - begin < ms * TICKS_PER_MS && round < 400000; round++) {
		look(log, 0);
		pet();
		if ((n = front_end_event()) >= 0)
			note(log, EVENT, n);
		if ((n = cycle_step(&c, send)) != NOTHING)
			note(log, STEP, n);
		if ((v = unit_interrupts()))
			note(log, UNIT, v);
	}
	disarm(&c);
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
	loop(log, 3, 400, 0);
	loop(log, 4, 400, 1);
	note(log, STAGE, 5);
}
