/*
 * Tests mainline/initramfs/autofocus.h and the finder in glass.h with pretended scenes on a PC. gcc -O2 -Wall -Wno-unused-function -o build/focus_test tools/focus_test.c -lm && build/focus_test
 * A scene is as sharp as a photographer would call it: a peak, wide or narrow, on a base, and every picture has some noise. Each combination runs from several places of the lens.
 * Then a lens that moves as fast as the real one, 25 pictures a second, and a photographer with a button: what happens while it is half pressed.
 */
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>
#define LENS_SIMULATE
static unsigned int now;	/* us */
static unsigned int now_us(void) { return now; }
static unsigned int ticks(void) { return now * 2; }
static unsigned int phase[2][1033];	/* the front end's memory with what the phase detection says, for bank 0 and 1 */
static unsigned int phase_name, reads;
static unsigned int rd(unsigned int a)
{
	reads++;
	return a == 0xfc0100f0 ? phase_name : a >= 0xfc011d00 && a < 0xfc012d24 ? phase[0][(a - 0xfc011d00) / 4] : a >= 0xfc012e00 && a < 0xfc013e24 ? phase[1][(a - 0xfc012e00) / 4] : 0;
}
static void wr(unsigned int a, unsigned int v) { }
static unsigned int port_rd(unsigned int r) { return 0; }
static void port_wr(unsigned int r, unsigned int v) { }
static void use_cores(unsigned long mask) { }
#include "../mainline/initramfs/glass.h"

#ifndef ORDER_GONE
#define ORDER_GONE glass.order_at = now, glass.focus_moves = 4	/* lens.h does that */
#define LENS_SAYS(x) glass.focus_moves = (x)
#define MOVES moves_for
#endif

static double noise(void) { double s = 0; for (int i = 0; i < 12; i++) s += rand() / (double)RAND_MAX; return s - 6; }

/* The lens, the pictures, and what glass_work() does about them */
enum { FAR = 0x3ef4, NEAR = 0x42c6 };
static struct lens glass;
static struct finder finder;
static struct glass box;	/* what serve.c's processes tell each other */
static volatile struct live_shared shared;
static struct live_wish wish;
static double peak;	/* where the subject is sharp */
static double behind;	/* 0, or where the background is sharp: then the picture has 15 windows, and the subject is only in the three of "front" */
static const unsigned int front = 7 << 6;
static int one;		/* there is a face, and only it counts */
static double width = 110, height = 3;	/* of the peak: half of the contrast. And how much more there is to see at it than what is always there */
static double shake;	/* the camera moves, so every picture is different */
static unsigned int begun;	/* when the last search did */
static int searches, wrong;
#define CHECK(ok, ...) do { if (!(ok)) { printf("line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); wrong++; } } while (0)

static void put(int at);
static void rig(int focus, double subject)
{
	now = 1000000;
	glass = (struct lens){ .state = LENS_RUNS, .focus = FAR + 300, .focus_far = FAR, .focus_near = NEAR };
	memset(glass.able, 255, sizeof(glass.able));
	finder = (struct finder){ .distance = ~0u };
	memset((void *)&shared, 0, sizeof(shared));
	memset(&box, 0, sizeof(box));
	shared.able = ABLE_APERTURE | ABLE_FOCUS | ABLE_ZOOM;
	wish = (struct live_wish){ .focus = focus };
	peak = subject;
	behind = shake = one = 0;
	searches = begun = 0;
	put(FAR + 300);
	finder_turn(&finder, &glass, &box, &shared, &wish, 1);
}

static void tell(void) { finder_turn(&finder, &glass, &box, &shared, &wish, 1); }
static int awaited(void) { return shared.state.focus_number != wish.focus_start || box.searching; }	/* serve.c's focus_awaited() */

/*
 * Time as the camera has it. The sensor gives a sync every 20 ms, a picture is two of them long. Light falls on a line of the picture for up to 20 ms, until it is read, and all lines are read in the first 9 ms after the
 * sync of half 1. ready_ms after that sync the small copy is complete, looked_ms later its sharpness is known (docs/hardware.md, "The cycle").
 * An order for the lens goes out ORDER ms after a sync, and the lens says where it is just after the next one.
 * How the lens moves is measured in Sony's recording lens2, 28 moves of 194 to 568 steps: 11 ms after the order 8 to 12% of the way are left, 31 ms after it at most 1%. LATE: if it was 40 ms later in truth, because the lens
 * says where it was measured with a delay of two rounds, and only our reading of that says that it is the message that is late.
 */
enum { SYNC_MS = 20, ORDER_MS = 10, READ_MS = 5 };
static int ready_ms = 22, looked_ms = 5, trusted = 1;	/* trusted: what finder.trust is before a search */
static double light_ms = 20;
static int late;	/* ms */
static double is_at[4096];	/* where the lens was in each half ms */
static unsigned int half_ms;
static double sent_to;
static struct { unsigned int at; double to; } on_the_way[8];
static unsigned int sent_n, moves;
static double jitter;	/* ms: serve.c is not always on time */
static int missed;	/* of 100 orders so many go out a sync later than they could */
static int never_rests;	/* the lens says all the time that it moves */
static int moves_for;	/* so many reports still say that the lens moves */
static int stuck;	/* there are no more pictures */

static double noise_of_pictures = 0.005;

static double where(unsigned int h) { return is_at[h % 4096]; }

static void take_picture(unsigned int sync)	/* its light ends READ_MS after this sync */
{
	unsigned int count = behind && !one ? 15 : 1, end = sync + 2 * READ_MS, begin = end - 2 * light_ms;
	double swing = 1 - shake * fabs(sin(now / 1e5 * 7));	/* it makes nothing sharper */

	for (unsigned int i = 0; i < count; i++) {
		double sum = 0, subject = count > 1 && !(front >> i & 1) ? behind : peak;

		for (unsigned int h = begin; h < end; h++) {
			double d = (where(h) - subject) / width;

			sum += 1 + (count > 1 && !(front >> i & 1) ? 5 : height) / (1 + d * d);
		}
		box.sharp[i] = 40000 * sum / (end - begin) * (1 + noise_of_pictures * noise()) * swing;
	}
	box.places = one ? ONE : count;
}

/* Half a millisecond at a time */
static void pass(int ms)
{
	static unsigned int ready, looked;

	for (int left = 2 * ms; left > 0; left--, now += 500, half_ms++) {
		unsigned int after = half_ms % (2 * SYNC_MS), sync = half_ms - after, odd = half_ms / (2 * SYNC_MS) & 1;
		double to = sent_to;

		if (after == 2 * ORDER_MS + 1 && glass.order_size && rand() % 100 >= missed) {
			unsigned int v = glass.order[1] | glass.order[2] << 8;

			if (v < FAR || v > NEAR)
				CHECK(0, "sent outside: %u", v);
			CHECK(!MOVES || focus_hasty || (int)(half_ms - on_the_way[(sent_n - 1) % 8].at) > 200, "sent while the lens still moves");
			on_the_way[sent_n % 8].at = half_ms + 2 * late;
			on_the_way[sent_n++ % 8].to = sent_to = v;
			glass.order_size = 0;
			ORDER_GONE;
			moves_for = rand() % 100 < 25 ? 2 : 1;	/* it said so for two syncs in 11 of 15 moves, for three in 4 */
			moves++;
		}
		if (after == 5) {
			glass.focus = sent_to;
			LENS_SAYS(moves_for || never_rests ? 4 : 0);
			moves_for -= moves_for > 0;
		}
		if (glass.zooms != glass.zoom)
			glass.zooms = glass.zoom;
		for (unsigned int i = 0; i < 8; i++)	/* the newest order that has reached the lens */
			if (i < sent_n && (int)(half_ms - on_the_way[(sent_n - 1 - i) % 8].at) >= 0) { to = on_the_way[(sent_n - 1 - i) % 8].to; break; }
			else if (i < sent_n) to = i + 1 < sent_n ? on_the_way[(sent_n - 2 - i) % 8].to : where(half_ms - 1);
		is_at[half_ms % 4096] = where(half_ms - 1) + (to - where(half_ms - 1)) * 0.099;	/* 10% left after 11 ms */
		if (!odd && after == 2 * (ready_ms - SYNC_MS) && !box.resting && !stuck) {	/* two ms into the half after the one in which it was read */
			take_picture(sync - 2 * SYNC_MS);
			ready = now + jitter * 1000 * rand() / RAND_MAX;
			looked = ready + looked_ms * 1000;
		}
		if (looked && (int)(now - looked) >= 0) {
			box.picture_at = ready;
			box.picture++;
			looked = 0;
		}
		finder_turn(&finder, &glass, &box, &shared, &wish, 0);
		searches += finder.begun && finder.begun != begun;
		begun = finder.begun;
	}
}

/* The lens is here now, and nothing is on its way */
static void put(int at)
{
	glass.focus = at;
	sent_to = at;
	sent_n = moves = moves_for = 0;
	memset(on_the_way, 0, sizeof(on_the_way));
	for (int i = 0; i < 4096; i++)
		is_at[i] = at;
}

static int off(double from) { return (int)fabs(glass.focus - from); }

static void by_hand(void)
{
	int found;

	rig(FOCUS_ONCE, FAR + 700);
	wish.focus_start++; tell(); pass(2500);
	CHECK(shared.state.focus == FOCUS_SHARP && off(peak) < 30 && searches == 1, "state %u, %d away, %d searches", shared.state.focus, off(peak), searches);
	found = glass.focus;
	wish.focus_by = 200; tell(); pass(300);
	CHECK(off(found + 49) < 2, "200 thousandths nearer: %d", (int)glass.focus - found);
	wish.focus_by = -400; tell(); pass(300);
	CHECK(off(found - 98) < 2, "400 farther: %d", (int)glass.focus - found);
	wish.focus_by = 4000; tell(); pass(400);
	CHECK(glass.focus == NEAR, "beyond the end: %d", (int)glass.focus);
	wish.focus_by = 80; tell(); pass(2000);
	CHECK(off(found + 20) < 2 && searches == 1 && shared.state.focus == FOCUS_SHARP, "80: %d, %d searches", (int)glass.focus - found, searches);
	wish.focus_stop++; tell();
	wish.focus_by = 0; tell(); pass(1000);
	CHECK(off(found + 20) < 2 && searches == 1, "after the button: %d, %d searches", (int)glass.focus - found, searches);
	wish.focus_start++; tell(); pass(2500);
	CHECK(off(peak) < 30 && searches == 2, "again: %d away, %d searches", off(peak), searches);
}

static void moving(void)
{
	/* AF-A: a subject that rests, then moves while the button is half pressed */
	rig(FOCUS_ONCE, FAR + 700);
	wish.focus_on = 1;
	pass(2000);
	CHECK(!searches && glass.focus == FAR + 300, "AF-A begins by itself");
	wish.focus_start++; tell(); pass(4000);
	CHECK(shared.state.focus == FOCUS_SHARP && off(peak) < 30 && searches == 1, "AF-A: %d away, %d searches", off(peak), searches);
	peak = FAR + 450; pass(4000);
	CHECK(shared.state.focus == FOCUS_SHARP && off(peak) < 30 && searches == 2, "AF-A, moved: %d away, %d searches", off(peak), searches);
	wish.focus_stop++; tell();
	peak = FAR + 750; pass(4000);
	CHECK(off(FAR + 450) < 30 && searches == 2, "AF-A, after the button: %d away, %d searches", off(FAR + 450), searches);
	/* AF-S: stays */
	rig(FOCUS_ONCE, FAR + 700);
	wish.focus_start++; tell(); pass(3000);
	peak = FAR + 450; pass(4000);
	CHECK(off(FAR + 700) < 30 && searches == 1, "AF-S, moved: %d away, %d searches", off(FAR + 700), searches);
	/* AF-C: searches by itself. The button does not begin again what is sharp, and does not end it */
	rig(FOCUS_FOLLOW, FAR + 700);
	wish.focus_on = 1;
	pass(4000);
	CHECK(shared.state.focus == FOCUS_SHARP && off(peak) < 30 && searches == 1, "AF-C: %d away, %d searches", off(peak), searches);
	wish.focus_start++; tell(); pass(2000);
	CHECK(shared.state.focus == FOCUS_SHARP && shared.state.focus_number == wish.focus_start && searches == 1, "AF-C, half pressed: %d searches", searches);
	peak = FAR + 450; pass(4000);
	CHECK(shared.state.focus == FOCUS_SHARP && off(peak) < 30 && searches == 2, "AF-C, moved: %d away, %d searches", off(peak), searches);
	/* Other apps: a trigger holds the focus */
	wish.focus_on = 0;
	wish.focus_start++; tell(); pass(3000);
	peak = FAR + 700; pass(4000);
	CHECK(off(FAR + 450) < 30 && searches == 3, "held: %d away, %d searches", off(FAR + 450), searches);
	/* A wall: it looks once and then waits until the picture changes */
	rig(FOCUS_FOLLOW, -100000);
	pass(20000);
	CHECK(shared.state.focus == FOCUS_NOT_FOUND && searches == 1 && glass.focus == FAR + 300, "a wall: state %u, %d searches", shared.state.focus, searches);
}

/* now_us() runs round every 71.6 minutes, and half of that is where "before" and "after" change places */
static void much_later(void)
{
	for (int minutes = 0; minutes < 75; minutes += 5)
		for (int looks = 0; looks < 2; looks++) {	/* whether live view runs meanwhile */
			int before;

			rig(FOCUS_ONCE, FAR + 700);
			wish.focus_x = wish.focus_y = 500; tell(); pass(500);
			if (looks)
				pass(minutes * 60000);
			else
				now += minutes * 60000000u;
			before = searches;
			wish.focus_start++; tell(); pass(2500);
			CHECK(shared.state.focus == FOCUS_SHARP && off(peak) < 30 && searches == before + 1, "%d minutes after another place, live view %s: state %u, %d away, %d searches", minutes, looks ? "runs" : "rests", shared.state.focus, off(peak), searches - before);
		}
}

/* The next photo is wanted, and serve.c takes it as soon as it may, at the latest after "most" ms. Returns how long it waited. */
static int photo(int most)
{
	int waited = 0;

	for (shared.photo_wanted++; awaited() && waited < most; waited++)
		pass(1);
	shared.photo_began++;
	finder_says(&finder, &glass, shared.photo_began);
	return waited;
}

/* Every way in which a photo gets its focus, or does not */
static void photos(void)
{
	int waited;

	/* Straight through, and the button is up again before anything is found: the search ends nevertheless */
	rig(FOCUS_ONCE, FAR + 700);
	pass(300);
	wish.focus_start++; tell(); pass(70);
	shared.photo_wanted++; pass(50);
	wish.focus_stop++; tell();
	shared.photo_wanted--;
	waited = photo(3000);
	CHECK(finder.how == FOUND && off(peak) < 30 && waited > 50, "straight: %s, %d away, after %d ms", how_says[finder.how], off(peak), waited);
	pass(200);
	CHECK(!finder.locked && !awaited(), "the button is up after it");
	/* No photo is wanted: letting go ends the search */
	peak = FAR + 200;
	wish.focus_start++; tell(); pass(100); wish.focus_stop++; tell(); pass(20);
	CHECK(finder.how == BROKEN_OFF && !awaited(), "let go: %s", how_says[finder.how]);
	/* The zoom still runs when the button goes down: it stops, and then the search begins */
	rig(FOCUS_ONCE, FAR + 700);
	pass(300);
	wish.zoom = 1; tell(); pass(200);
	CHECK(glass.zooms == 1, "no zoom");
	wish.focus_start++; tell();
	CHECK(awaited(), "pressed during the zoom, and nobody waits");
	waited = photo(3000);
	CHECK(finder.how == FOUND && off(peak) < 30 && waited < 3000, "during the zoom: %s, %d away, after %d ms", how_says[finder.how], off(peak), waited);
	/* It was sharp, then live view rested while the camera went somewhere else */
	rig(FOCUS_ONCE, FAR + 700);
	wish.focus_early = 1; tell(); pass(2500);
	CHECK(shared.state.focus == FOCUS_SHARP, "early: state %u", shared.state.focus);
	waited = photo(3000);
	CHECK(finder.how == FOUND && waited == 0, "early, without the button: %s", how_says[finder.how]);
	wish.focus_start++; tell();
	waited = photo(3000);
	CHECK(finder.how == WAS_READY && waited < 5, "early: %s, after %d ms", how_says[finder.how], waited);
	wish.focus_stop++; tell(); pass(100);
	box.resting = 1; peak = FAR + 200; pass(5000);
	wish.focus_start++; tell(); pass(10);
	CHECK(awaited(), "after a rest it takes an old picture for its answer: %s", how_says[finder.how]);
	box.resting = 0;
	waited = photo(3000);
	CHECK(finder.how == FOUND && off(peak) < 30, "after a rest: %s, %d away, after %d ms", how_says[finder.how], off(peak), waited);
	/* By hand, and without any order */
	rig(FOCUS_BY_HAND, FAR + 700);
	waited = photo(3000);
	CHECK(finder.how == BY_HAND && !waited, "by hand: %s", how_says[finder.how]);
	rig(FOCUS_ONCE, FAR + 700);
	pass(300);
	waited = photo(3000);
	CHECK(finder.how == NOT_ASKED && !waited, "no order: %s", how_says[finder.how]);
	rig(FOCUS_ONCE, -100000);
	pass(300);
	wish.focus_start++; tell();
	waited = photo(3000);
	CHECK(finder.how == NOT_FOUND && waited < 3000, "a wall: %s, after %d ms", how_says[finder.how], waited);
	wish.focus_start++; tell();
	photo(60);
	CHECK(finder.how == STILL_SEARCHES, "given up: %s", how_says[finder.how]);
}

/* From half a press until the photo may be taken. steps: how far from where it is sharp the lens is at most, 0: anywhere */
static void how_long(const char *what, int focal, int stop, int wide, int steps, double wobble, double contrast, double hand, int most_ms)
{
	double sum = 0, most = 0, off_sum = 0;
	unsigned int margin = ~0u;
	int runs = 0, blurred = 0, lost = 0, fine = wide / 6, checked = 0;

	width = wide;
	for (int subject = FAR + 15; subject <= NEAR - 15; subject += 37)
		for (int from = FAR; from <= NEAR; from += steps ? 17 : 61) {
			unsigned int begin;
			double e;

			if (steps && abs(from - subject) > steps)
				continue;
			rig(FOCUS_ONCE, subject);
			finder.trust = trusted;
			noise_of_pictures = wobble, height = contrast, shake = hand;
			put(from);
			finder.goal = from;
			glass.focal = focal;
			glass.aperture = stop;
			finder.sent = now;
			pass(400 + runs % 40);
			begin = now;
			wish.focus_start++; tell();
			while (awaited())
				pass(1);
			sum += (now - begin) / 1000;
			most = fmax(most, (now - begin) / 1000);
			pass(30);	/* the photo's first light does not come sooner */
			e = fabs(where(half_ms - 1) - subject);
			off_sum += e;
			blurred += e > 2 * fine;
			lost += shared.state.focus != FOCUS_SHARP;
			pass(300);
			margin = finder.margin < margin ? finder.margin : margin;
			checked += finder.trust < trusted;	/* and a good check adds to that */
			runs++;
		}
	width = 110, noise_of_pictures = 0.005, height = 3, shake = 0;
	printf("%-34s %4.0f ms, at most %4.0f; %4.1f steps off, sharp within %d; blurred %4.1f%%, not found %4.1f%%, wrongly caught by the check %4.1f%% of %d\n", what, sum / runs, most, off_sum / runs, fine, 100. * blurred / runs, 100. * lost / runs, 100. * checked / runs, runs);
	CHECK(jitter || missed || margin > 7000, "%s: an order came as near as %u us to the light", what, margin);
	CHECK(sum / runs < most_ms && blurred + lost <= runs * 0.02, "%s: too slow or missed", what);
}

/* Pre-AF has found it, and the hand is not quite still: the button needs no other search. Then the camera is turned, and it needs one */
static void ready(double hand, double wobble)
{
	int waited = 0, runs = 60, kept = 0;

	width = 200;
	for (int i = 0; i < runs; i++) {
		rig(FOCUS_ONCE, FAR + 100 + i * 13);
		finder.trust = 1;
		wish.focus_early = 1; tell(); pass(1500);
		shake = hand, noise_of_pictures = wobble;
		pass(500 + i * 7);
		wish.focus_start++; tell(); pass(1);
		waited += awaited();
		pass(1000);
		wish.focus_stop++; tell(); pass(200);
		peak += peak > FAR + 500 ? -160 : 160;	/* 40% less sharp */
		pass(150);
		wish.focus_start++; tell(); pass(1);
		kept += !awaited();
	}
	width = 110, shake = 0, noise_of_pictures = 0.005;
	printf("Pre-AF, hand %.2f, noise %.3f: %d of %d waited, and %d did not after a turn\n", hand, wobble, waited, runs, kept);
	CHECK(waited <= runs / 10 && !kept, "Pre-AF");
}

/* Live view stops in the middle of a search: the photo does not wait for ever */
static void no_pictures(void)
{
	unsigned int begin;

	rig(FOCUS_ONCE, FAR + 700);
	pass(500);
	wish.focus_start++; tell();
	begin = now;
	pass(60);
	stuck = 1;
	while (awaited() && now - begin < 5000000)
		pass(1);
	stuck = 0;
	printf("no more pictures: waited %u ms, state %u\n", (now - begin) / 1000, shared.state.focus);
	CHECK(now - begin < 900000, "no more pictures");
}

/* The points of the phase detection in each window: the middle one of those that are sure counts, and only the bank with the last picture */
static void phases(void)
{
	struct live_wish w = { .focus_x = 500, .focus_y = 500, .focus_size = 150 };
	struct phase p;

	for (int b = 0; b < 2; b++) {
		phase[b][0] = 0x537afa00 + 0x88 * b, phase[b][1] = 0xb400ce, phase[b][2] = 1;
		for (int row = 0, i = 0; row < 17; row++)
			for (int k = 0; k < 11 - row % 2; k++, i++) {
				double x = .05 + .09 * (k + .5 * (row % 2)), y = .025 + .95 * row / 16;
				int in = fabs(x - .5) <= .075 && fabs(y - .5) <= .075, way = in ? -320 * (b + 1) : 5000;

				phase[b][3 + 5 * i] = (row == 8 && k == 5 ? 0 : 0x20) | (unsigned)way << 11, phase[b][4 + 5 * i] = row == 8 && k == 5 ? 77777 : way * 32;
			}
	}
	phase_name = 0x537afa00;
	reads = 0;
	CHECK(phase_read(&p, &w) && p.way[0] == -320 && p.sure[0] == 4, "phase: %d of %u points", p.way[0], p.sure[0]);
	printf("phase: %u reads for one window\n", reads);
	phase_name += 0x88;
	CHECK(phase_read(&p, &w) && p.way[0] == -640, "phase, bank 1: %d", p.way[0]);
	phase_name += 0x88;
	CHECK(!phase_read(&p, &w), "phase of another picture");
	w.focus_size = 0;
	phase_name = 0x537afa00;
	reads = 0;
	CHECK(phase_read(&p, &w) && p.sure[0] && p.sure[14], "phase, all: %u and %u points", p.sure[0], p.sure[14]);
	printf("phase: %u reads for all\n", reads);
	phase_name = 0;
}

/* If the lens is in truth where it says only 40 ms later, the first searches go wrong. The checks have to find that out */
static void late_lens(int focal, int stop, int wide)
{
	int trust = 0, blurred = 0, runs = 0;

	late = 40, width = wide;
	for (int i = 0; i < 60; i++) {
		rig(FOCUS_ONCE, FAR + 100 + i * 337 % 800);
		finder.trust = trust;
		put(FAR + 20 + i * 541 % 940);
		finder.goal = glass.focus;
		glass.focal = focal, glass.aperture = stop;
		pass(400 + i % 40);
		wish.focus_start++; tell();
		while (awaited())
			pass(1);
		pass(30);
		if (i >= 6)
			runs++, blurred += off(peak) > wide / 3;
		pass(400);
		trust = finder.trust;
	}
	late = 0, width = 110;
	printf("the lens is late, width %d: %d of %d blurred, trust %d\n", wide, blurred, runs, trust);
	CHECK(blurred <= runs / 6, "the lens is late");
}

/* The camera chooses among several places: what is nearest. If the lens is where the background is sharp, and the subject is so far from that that nothing of it is to be seen, it stays with the background */
static void several(void)
{
	int runs = 0, missed = 0;

	for (int from = FAR; from <= NEAR; from += 23, runs++) {
		rig(FOCUS_ONCE, FAR + 650);
		behind = FAR + 100;
		put(from);
		pass(200);
		wish.focus_start++; tell(); pass(3000);
		CHECK(shared.state.focus == FOCUS_SHARP && (off(peak) < 35 ? shared.state.focus_windows == front : off(behind) < 35), "from %d: %d away from the subject, %d from what is behind it, windows %x", from - FAR, off(peak), off(behind), shared.state.focus_windows);
		missed += off(peak) >= 35;
	}
	printf("a subject before a background: %d of %d missed\n", missed, runs);
	CHECK(missed <= runs / 10, "too often");
}

/* Pre-AF: the focus is right before the button is pressed */
static void early(void)
{
	unsigned int begin;

	rig(FOCUS_ONCE, FAR + 700);
	wish.focus_early = 1; tell(); pass(2500);
	CHECK(shared.state.focus == FOCUS_SHARP && off(peak) < 30 && searches == 1, "early: %d away, %d searches", off(peak), searches);
	begin = now;
	wish.focus_start++; tell(); pass(1);
	CHECK(shared.state.focus == FOCUS_SHARP && shared.state.focus_number == wish.focus_start && searches == 1 && now - begin < 2000, "pressed: state %u, %d searches", shared.state.focus, searches);
	peak = FAR + 300; pass(3000);
	CHECK(searches == 1, "AF-S keeps it while it is pressed: %d searches", searches);
	wish.focus_stop++; tell(); pass(2500);
	CHECK(shared.state.focus == FOCUS_SHARP && off(peak) < 30 && searches == 2, "early again: %d away, %d searches", off(peak), searches);
	pass(60000);
	CHECK(searches == 2, "nothing happens, but %d searches", searches);
	peak = FAR + 800; shake = 0.7; pass(5000);
	CHECK(searches == 2, "not while the camera moves: %d searches", searches);
	shake = 0; pass(2500);
	CHECK(off(peak) < 30 && searches == 3, "calm again: %d away, %d searches", off(peak), searches);
	/* Pressed while it still searches: that search counts */
	peak = FAR + 200;
	while (searches < 4)
		pass(5);
	pass(200);
	wish.focus_start++; tell(); pass(2000);
	CHECK(shared.state.focus == FOCUS_SHARP && off(peak) < 30 && searches == 4, "in the middle: %d away, %d searches", off(peak), searches);
	wish.focus_stop++; tell(); pass(100);
	/* A little different, too little to begin by itself: the button wants it exactly */
	peak += 45; pass(1000);
	CHECK(searches == 4, "a little different: %d searches", searches);
	wish.focus_start++; tell(); pass(2000);
	CHECK(off(peak) < 30 && searches == 5, "a little different, pressed: %d away, %d searches", off(peak), searches);
	/* Another place in the picture */
	wish.focus_stop++; tell(); pass(500);
	wish.focus_x = 700; tell(); pass(2500);
	CHECK(searches == 6, "another place: %d searches", searches);
	rig(FOCUS_ONCE, -100000);
	wish.focus_early = 1; tell(); pass(20000);
	CHECK(shared.state.focus == FOCUS_NOT_FOUND && searches == 1, "early, a wall: state %u, %d searches", shared.state.focus, searches);
}

/* A face comes and goes, in front of something that is nearer to where the lens is */
static void with_face(void)
{
	rig(FOCUS_ONCE, FAR + 650);
	wish.focus_early = 1; tell();
	behind = FAR + 280;
	pass(2500);
	CHECK(searches == 1 && shared.state.focus == FOCUS_SHARP && shared.state.focus_windows != FOCUS_ON_ONE, "no face: %d searches, windows %x", searches, shared.state.focus_windows);
	one = 1; pass(2500);
	CHECK(searches == 2 && off(peak) < 30 && shared.state.focus_windows == FOCUS_ON_ONE, "a face: %d searches, %d away, windows %x", searches, off(peak), shared.state.focus_windows);
	one = 0; pass(5000);
	CHECK(searches == 2, "it is gone: %d searches", searches);
	wish.focus_start++; tell(); pass(100);
	CHECK(searches == 2 && shared.state.focus == FOCUS_SHARP, "and the button is pressed: %d searches", searches);
	one = 1; pass(3000);
	CHECK(searches == 2, "back again while it is pressed: %d searches", searches);
}

/* The places in the picture */
static void places(void)
{
	static unsigned int picture[320 * 360], sharp[WINDOWS];
	struct window at[WINDOWS];
	struct live_face one = { 0 };
	unsigned int n;

	wish = (struct live_wish){ 0 };
	for (int i = 0; i < 320 * 360; i++)
		picture[i] = 0x80008000 | (i % 320 >= 226 && i % 320 < 240 && i / 320 > 250 && i / 320 < 275 && i & 1 ? 150 : 100) << 8;
	n = places_wished(&wish, &one, at);
	sharpness(picture, at, n, sharp);
	for (unsigned int i = 0; i < n; i++)
		CHECK(n == 15 && !sharp[i] == (i != 13), "wide, place %u of %u: %u", i, n, sharp[i]);
	wish.focus_x = 833; wish.focus_y = 833; wish.focus_size = wish.focus_high = 333;
	n = places_wished(&wish, &one, at);
	sharpness(picture, at, n, sharp);
	for (unsigned int i = 0; i < n; i++)
		CHECK(n == 9 && !sharp[i] == (i != 0), "zone, place %u of %u: %u", i, n, sharp[i]);
	wish.focus_x = 730; wish.focus_y = 730; wish.focus_size = 100; wish.focus_high = 178;
	n = places_wished(&wish, &one, at);
	sharpness(picture, at, n, sharp);
	CHECK(n == 1 && sharp[0], "spot: %u places, %u", n, sharp[0]);
	wish.focus_x = 0; wish.focus_y = 1000;
	sharpness(picture, at, places_wished(&wish, &one, at), sharp);
	CHECK(!sharp[0], "a corner: %u", sharp[0]);
	one = (struct live_face){ 730, 730, 80 };	/* a face, or what is followed */
	n = places_wished(&wish, &one, at);
	sharpness(picture, at, n, sharp);
	CHECK(n == 1 && sharp[0], "one thing: %u places, %u", n, sharp[0]);
}

/* A search without a lens: each picture is known one picture late. Returns SEARCH_FOUND or SEARCH_FAILED */
static int search(struct focus_search *f, int from, int far, int near, int wide, double wobble, double (*look)(int at), int *pictures)
{
	int at = from, next, is;

	search_begin(f, from, far, near, 1, wide, wobble * 1130);
	for (*pictures = 0; ; at = next) {
		unsigned int sharp[WINDOWS] = { 40000 * look(at) * (1 + wobble * noise()) };

		if (at < far || at > near) { printf("outside: %d\n", at); exit(1); }
		next = *pictures ? search_ahead(f, at) : 0;
		is = search_picture(f, at, sharp);
		if (is != SEARCH_GOES_ON)
			return is;
		if (++*pictures > 40) { printf("no end\n"); exit(1); }
		if (*pictures == 1)
			next = f->target;
	}
}

static double top, broad, high;
static double hill(int at) { double d = (at - top) / broad; return 1 + high / (1 + d * d); }
static double wall(int at) { return 1; }

int main(void)
{
	const int far = 0x3ef4, near = 0x42c6;
	const double widths[] = { 60, 110, 200, 400 }, heights[] = { 0.5, 2, 10 };
	int bad = 0;

	printf("width height noise  found  wrong  error mean most  pictures\n");
	for (int w = 0; w < 4; w++)
		for (int h = 0; h < 3; h++)
			for (int n = 0; n < 2; n++) {
				int runs = 0, found = 0, wrong = 0, pictures = 0; double sum = 0, most = 0, limit = fmax(widths[w] / 3, 28);

				broad = widths[w], high = heights[h];
				for (int peak = far; peak <= near; peak += 13)
					for (int from = far; from <= near; from += 163) {
						struct focus_search f; int is, count;

						top = peak;
						is = search(&f, from, far, near, widths[w], n ? 0.02 : 0.003, hill, &count);
						runs++; pictures += count; found += is == SEARCH_FOUND;
						if (is == SEARCH_FOUND) { double e = fabs(f.target - peak); sum += e; most = fmax(most, e); wrong += e > limit; }
					}
				int good = found >= runs * 0.95 && wrong <= runs * 0.02;
				if (heights[h] < 1 && (n || widths[w] > 300)) good = 1;	/* hardly any contrast: it may fail, but see below */
				printf("%5.0f %6.1f %5.3f  %4.0f%%  %4.1f%%  %7.1f %6.0f  %5.1f  %s\n", widths[w], heights[h], n ? 0.02 : 0.003, 100.0 * found / runs, 100.0 * wrong / runs, sum / (found + !found), most, (double)pictures / runs, good ? "good" : "BAD");
				bad += !good;
			}
	for (int n = 0; n < 3; n++) {	/* a wall without anything on it */
		int seen = 0, count;

		for (int i = 0; i < 1000; i++) {
			struct focus_search f; int from = far + i % (near - far), is = search(&f, from, far, near, 0, n == 0 ? 0.003 : n == 1 ? 0.01 : 0.03, wall, &count);

			seen += is == SEARCH_FOUND;
			if (is == SEARCH_FAILED && f.target != from) { printf("does not go back\n"); return 1; }
		}
		printf("a wall, noise %d: %d of 1000 found\n", n, seen);
		bad += seen > 100;
	}
	/* The width of the peak is what the depth of field makes of it */
	how_long("16 mm f/3.5, near", 165, 4096 + 925, 400, 60, 0.005, 3, 0, 170);
	how_long("16 mm f/3.5, anywhere", 165, 4096 + 925, 400, 0, 0.005, 3, 0, 300);
	how_long("16 mm f/3.5, near, by hand", 165, 4096 + 925, 400, 60, 0.005, 3, 0.05, 300);
	how_long("16 mm f/3.5, dim, near", 165, 4096 + 925, 400, 60, 0.03, 1, 0.03, 500);
	how_long("16 mm f/3.5, dim, anywhere", 165, 4096 + 925, 400, 0, 0.03, 1, 0.03, 500);
	how_long("50 mm f/5.6, near", 485, 4096 + 1274, 67, 60, 0.005, 3, 0, 300);
	how_long("50 mm f/5.6, anywhere", 485, 4096 + 1274, 67, 0, 0.005, 3, 0, 500);
	how_long("50 mm f/5.6, dim, anywhere", 485, 4096 + 1274, 67, 0, 0.03, 1, 0.03, 600);
	ready_ms = 26, looked_ms = 8;	/* a slow copy: the order for the next place misses its turn */
	how_long("16 mm, all known later", 165, 4096 + 925, 400, 60, 0.005, 3, 0, 200);
	how_long("50 mm, all known later", 485, 4096 + 1274, 67, 0, 0.005, 3, 0, 500);
	ready_ms = 22, looked_ms = 5, jitter = 4;
	how_long("50 mm, now and then later", 485, 4096 + 1274, 67, 0, 0.005, 3, 0, 500);
	jitter = 0, missed = 30;
	how_long("50 mm, orders miss their turn", 485, 4096 + 1274, 67, 0, 0.005, 3, 0, 600);
	missed = 0, never_rests = 1;
	how_long("16 mm, the lens never rests", 165, 4096 + 925, 400, 60, 0.005, 3, 0, 500);
	never_rests = 0, focus_hasty = 1;
	how_long("16 mm, hasty", 165, 4096 + 925, 400, 60, 0.005, 3, 0, 150);
	how_long("50 mm, hasty", 485, 4096 + 1274, 67, 0, 0.005, 3, 0, 260);
	focus_hasty = 0, trusted = 0;
	how_long("16 mm, the first search", 165, 4096 + 925, 400, 0, 0.005, 3, 0, 500);
	trusted = -20;
	how_long("50 mm, careful", 485, 4096 + 1274, 67, 0, 0.005, 3, 0, 700);
	trusted = 1;
	late_lens(165, 4096 + 925, 400);
	late_lens(485, 4096 + 1274, 67);
	ready(0, 0.005);
	ready(0.08, 0.01);
	no_pictures();
	phases();
	by_hand();
	much_later();
	photos();
	moving();
	several();
	early();
	with_face();
	places();
	bad += wrong;
	printf("%s\n", bad ? "BAD" : "ALL GOOD");
	return !!bad;
}
