/*
 * Photos in the middle of live view on a PC, as serve.c takes them: live view, the way back to it, the development and the talk with the power chip at the same time. tools/still_overlap.py builds it, runs it and compares what was at the same time with the recordings.
 * overlap_test LISTS TOGETHER LIGHT BUSY AT...	LISTS: of tools/still_replay.py. TOGETHER: photo_together in photo.h. LIGHT: the photos' time in us, 0: as live view thinks. AT: when each photo is wanted, in ms. BUSY: ms after a photo's order for which the photo before it needs the place of the picture
 * "ring" before the times: each photo has its own places, as with ring.h, and can begin while the last one is still developed. Then "dAT" is a raw picture that waits for its development: from then on it is wanted in the middle of live view
 *
 * The sensor, the capture chain and the correction are those of liveview_sim.h, which ends the test when live view does something too late or in the wrong place. The power chip is the one of shutter_test.c. Both have the same clock.
 * REFUSE=PHOTO,WAIT: this photo's picture does not come (liveview_sim.h). Then the power chip has to hear the rest of the talk all the same, or it restarts the camera 29 s later. It does not forget that talk here either: the next photo only works if it was complete.
 * For each photo it prints the line that serve.c prints, and at last what live view has missed.
 */
#define SIM_CA
#define rd ca_rd
#define wr ca_wr
#define now_us ca_now_us
#define main shutter_test_main
#include "shutter_test.c"
#undef main
#undef now_us
#undef wr
#undef rd
#define now_us view_now_us
#include "liveview_sim.h"
#undef now_us
#undef wr
#undef rd

/* While the talk waits for the CA live view does nothing, and its syncs go on. */
static void together(void)
{
	while (t < clock_us)
		view_now_us();
	clock_us = t;
}

static int of_talk(unsigned int a) { return (a >= CA_PORT && a < CA_BUFFER + CA_PIECE) || (a >= PIN_BANK(0) && a < PIN_BANK(0) + 0x4000) || a >> 4 == 0xf2a3003 || a == 0xf2a300b4; }

static unsigned int rd(unsigned int a)
{
	unsigned int v;

	together();
	v = of_talk(a) && a != 0xf2a300b0 ? ca_rd(a) : view_rd(a);
	clock_us = t > clock_us ? t : clock_us;
	return v;
}

static void wr(unsigned int a, unsigned int v)
{
	together();
	if (of_talk(a))
		ca_wr(a, v);
	else
		view_wr(a, v);
}

static int copies[2];	/* the process that takes the small pictures needs 8 ms for one */

static unsigned int now_us(void)
{
	static unsigned int until;

	clock_us++;
	together();
	if (copies[0] && !until)
		until = clock_us + 8000;
	if (until && clock_us >= until)
		copies[0] = until = 0;
	return clock_us;
}

static int sleeps(unsigned int us) { clock_us += us; return now_us() * 0; }
#define usleep sleeps
#undef LAST
#include "photo.h"	/* but shutter.h was compiled above, with the CA's clock */
#include "ring.h"

static struct live l;
static struct photo_lists lists;
static unsigned int busy_until_us;

static void talk_seen(unsigned int a, unsigned int v)
{
	together();
	sim_trace(30, 4, a, v);
}

static int place_is_free(void) { return (int)(now_us() - busy_until_us) >= 0; }

static volatile int answer;	/* what the process hears that makes the file: 1 there is a picture, 2 there is none */
static int files;
static int developed;	/* in the middle of live view */
static struct shot { unsigned int order, light, dark, view, developed; volatile int answer; } shot[60];	/* with "ring" */
static unsigned int taken;

static void development_begins(struct development *d, int failed)
{
	d->photo = failed ? 0 : taken;	/* as photo_choose() in serve.c */
	if (!failed)
		sim_trace(41, 0, 0, taken);
}

static void development_ends(const struct development *d, int failed)
{
	if (d->photo)
		shot[d->photo].developed = now_us();
	else
		developed += !failed;
	(printf)(failed ? "a photo without a picture\n" : "developed from %x at %x%s\n", d->raw, d->picture, d->photo ? "" : ", in live view");
}

static void file_begins(void)
{
	*photo_file.done = 0;
	if (getenv("FORK"))	/* how long it takes */
		usleep(atoi(getenv("FORK")));
	files++;
}

static void ca_begins(void)
{
	light_from = light_to = dark_said = 0;
	step = header = done = 0;
	questions = states = 0;
	busy_until = 0;
	port[2] = port[3] = 0x7f000000;
	pin_out[5] = CA_SELECT;
	flash = 0;
}

/* Everything was said, and all pins are low. */
static int ca_rests(void) { return (!step || step == CA_PLAIN) && !header && !is_high(S2REQ) && !is_high(READY) && !is_high(READS); }

int main(int argc, char **argv)
{
	const unsigned int lost = getenv("REFUSE") ? strtoul(getenv("REFUSE"), 0, 10) : 0;
	unsigned int photos = argc - 5, n = 0, order = 0, view = 0, since = 0, end = 0, seen = 0, gap = 0;
	static struct live_wish wish;
	static struct exif details;
	struct development again = { 0 };
	int waits = 0, bad = 0, status, ring = argc > 5 && !strcmp(argv[5], "ring"), later = 0, wanted = 0;

	argc -= ring;
	photos -= ring;
	for (int i = 5; ring && i < argc; i++)
		argv[i] = argv[i + 1];
	if (argc < 6)
		return 2;
	photo_together = atoi(argv[2]);
	wish.time_us = atoi(argv[3]);
	photo_prepare(&lists, argv[1]);
	live_prepare(0);
	port[0] = 0x18000000;
	wr_seen = talk_seen;
	ca_begins();
	l.automatic = 1;
	l.copy = copies;
	photo_beside = 1;
	photo_file.free = place_is_free;
	photo_file.begin = file_begins;
	photo_file.done = &answer;
	if (ring) {
		photo_file.over = development_ends;
		photo_file.choose = development_begins;
	}
	live_begin(&l);
	while (n < photos || waits || photo_develops() || now_us() < end) {
		unsigned int ready = live_step(&l);

		if (ready && waits && !view)
			view = now_us();
		if (ready) {
			gap = later && now_us() - seen > gap ? now_us() - seen : later ? gap : 0;
			seen = now_us();
		}
		if (n < photos && argv[5 + n][0] == 'd' && !waits && (later || !photo_develops())) {	/* as photo_later() in serve.c */
			if (!later && now_us() >= strtoul(argv[5 + n] + 1, 0, 10) * 1000) {
				view = 0;
				raw_is_in |= 1u << (ring_raw(n) - RAW_AT) / RAW_NEXT;	/* as if its photo had been taken */
				again = (struct development){ .raw = ring_raw(n), .picture = spot_at[!(wanted & 1)], .white = { 664, 479 }, .bends = BEND_ALL };
				later = 1;
				sim_trace(41, 0, 0, n);
				develop_between(&l, &lists, &again);
			} else if (later && !photo_develops()) {
				(printf)("live view had no picture for %u ms\n", gap / 1000);
				later = 0;
				wanted++;
				n++;
				since = l.corrected;
				end = now_us() + 300000;
				continue;
			}
		}
		if (ring && waits && view && photo_may_follow()) {
			shot[n].view = view;
			waits = 0;
			end = now_us() + 300000;
		}
		if (waits && view && !photo_develops()) {
			if (answer != (n == lost || getenv("NOPHOTO") || getenv("NODEVELOP") ? PHOTO_FAILED : (int)photo_picture) || files != (int)n - wanted) {
				(printf)("the file's process heard %d, and %d of them began for %u photos\n", answer, files, n);
				bad++;
			}
			if (n != lost)
				(printf)("times: order %u, light %u, dark %u, live view %u, developed %u\n", order / 1000, (photo_times.light - order) / 1000, (photo_times.dark - order) / 1000, (view - order) / 1000, (photo_times.developed - order) / 1000);
			waits = 0;
			end = now_us() + 300000;
		}
		if (n == photos || waits || argv[5 + n][0] == 'd' || now_us() < strtoul(argv[5 + n], 0, 10) * 1000 || l.corrected < 20 || (n && l.corrected - since < 3)) {
			unsigned int rest = photo_free(&l);	/* as serve.c */

			if (rest > 100)
				usleep(rest < 1000 ? rest : 1000);
			continue;
		}
		n++;
		order = now_us();
		busy_until_us = order + atoi(argv[4]) * 1000;
		if (ca_rests())
			ca_begins();
		sim_trace(40, 0, 0, n);
		if (ring) {
			photo_picture = spot_at[n % SPOTS];
			photo_file.done = &shot[taken = n].answer;
			shot[n].order = order;
		}
		photo_stop(&l, &lists, &wish, &details, ring ? ring_raw(n) : RAW_AT);
		if (!coming.capture)
			photo_set(&l, &lists, &wish, &details);
		talk = coming.us;	/* the power chip closes the shutter after that */
		asks_now = asks_of(talk);
		status = photo_take_automatic(&l, &lists, &wish, &details);
		if (status & 3 && !*photo_file.done)	/* serve.c waits for that process now */
			bad += (printf)("photo %u did not work, and its process waits for ever\n", n);
		if (n == lost ? !(status & 1) : status && !getenv("NOPHOTO") && !getenv("NOBACK"))
			bad += !!(printf)("photo %u: %d\n", n, status);
		if (step != CA_PLAIN || !ca_rests())
			bad += !!(printf)("photo %u leaves the power chip in the middle of its talk, after message %d: the camera restarts soon\n", n, step);
		shot[n].light = photo_times.light;
		shot[n].dark = photo_times.dark;
		since = l.corrected;
		view = 0;
		waits = 1;
		if (getenv("LATE"))	/* what the camera needs for its log and its queue */
			usleep(atoi(getenv("LATE")));
		live_after_photo(&l);
	}
	for (unsigned int i = 1, last = 0; ring && i <= n; i++) {
		struct shot s = shot[i];

		if (!s.order)
			continue;
		if (s.answer != (i == lost ? PHOTO_FAILED : (int)spot_at[i % SPOTS]))
			bad += !!(printf)("the file's process of photo %u heard %x\n", i, s.answer);
		if (i == lost)
			continue;
		(printf)("times: order %u, light %u, dark %u, live view %u, developed %u, %u ms after the last one\n", s.order / 1000, (s.light - s.order) / 1000, (s.dark - s.order) / 1000, (s.view - s.order) / 1000, (s.developed - s.order) / 1000, last ? (s.light - last) / 1000 : 0);
		last = s.light;
	}
	(printf)("%u pictures taken, %u corrected, %u late, %u jammed, %u slips, %d wrong in the talks, %d photos failed\n", l.taken, l.corrected, l.c.late, l.c.jammed, l.c.slips, wrong, bad);
	if (developed != wanted)
		bad += (printf)("%d raw pictures were developed in the middle of live view instead of %d\n", developed, wanted);
	return bad || wrong || l.c.late || l.c.jammed;
}
