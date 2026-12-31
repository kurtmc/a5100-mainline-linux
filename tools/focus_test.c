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
static unsigned int rd(unsigned int a) { return 0; }
static void wr(unsigned int a, unsigned int v) { }
static unsigned int port_rd(unsigned int r) { return 0; }
static void port_wr(unsigned int r, unsigned int v) { }
static void use_cores(unsigned long mask) { }
#include "../mainline/initramfs/glass.h"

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
static double width = 110;	/* of the peak: half of the contrast */
static double shake;	/* the camera moves, so every picture is different */
static unsigned int target, begun;	/* of the lens; and when the last search did */
static int searches, wrong;
#define CHECK(ok, ...) do { if (!(ok)) { printf("line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); wrong++; } } while (0)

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
	searches = target = begun = 0;
	finder_turn(&finder, &glass, &box, &shared, &wish, 1);
}

static void tell(void) { finder_turn(&finder, &glass, &box, &shared, &wish, 1); }
static int awaited(void) { return shared.state.focus_number != wish.focus_start || box.searching; }	/* serve.c's focus_awaited() */

static void pass(int ms)
{
	for (int left = ms; left > 0; left--, now += 1000) {
		if (now / 1000 % 20 == 0) {	/* the lens hears and says something */
			int left;

			if (glass.order_size)
				target = glass.order[1] | glass.order[2] << 8;
			glass.order_size = 0;
			left = target ? (int)(target - glass.focus) : 0;
			glass.focus += left > 90 ? 90 : left < -90 ? -90 : left;
			if (target && (target < FAR || target > NEAR))
				CHECK(0, "sent outside: %d", target);
		}
		if (now / 1000 % 40 == 7 && !box.resting) {
			unsigned int count = behind && !one ? 15 : 1;

			for (unsigned int i = 0; i < count; i++) {
				double d = (glass.focus - (count > 1 && !(front >> i & 1) ? behind : peak)) / width;

				box.sharp[i] = 40000 * (1 + (count > 1 && !(front >> i & 1) ? 5 : 3) / (1 + d * d)) * (1 + 0.005 * noise() + shake * sin(now / 1e5 * 7));
			}
			box.places = one ? ONE : count;
			box.picture_at = now;
			box.picture++;
		}
		if (glass.zooms != glass.zoom)	/* the motor's order has gone out */
			glass.zooms = glass.zoom;
		finder_turn(&finder, &glass, &box, &shared, &wish, 0);
		searches += finder.begun && finder.begun != begun;
		begun = finder.begun;
	}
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

/* From half a press until it is sharp */
static void how_long(int focal, int stop, int wide)
{
	double sum = 0, most = 0, lost = 0;
	int runs = 0;

	width = wide;
	for (int subject = FAR; subject <= NEAR; subject += 37)
		for (int from = FAR; from <= NEAR; from += 61, runs++) {
			unsigned int begin;

			rig(FOCUS_ONCE, subject);
			glass.focus = finder.goal = from;
			glass.focal = focal;
			glass.aperture = stop;
			finder.sent = now;
			pass(200 + runs % 40);
			begin = now;
			wish.focus_start++; tell();
			while (awaited())
				pass(5);
			sum += (now - begin) / 1000;
			most = fmax(most, (now - begin) / 1000);
			lost += shared.state.focus != FOCUS_SHARP || off(peak) > wide / 2.5;
		}
	width = 110;
	printf("half pressed, %d mm: sharp after %.0f ms, at most %.0f ms, %.1f%% missed\n", focal / 10, sum / runs, most, 100 * lost / runs);
	CHECK(sum / runs < (focal > 250 ? 900 : 750) && lost <= runs * 0.01, "too slow or missed");
}

/* The camera chooses among several places: what is nearest. If the lens is where the background is sharp, and the subject is so far from that that nothing of it is to be seen, it stays with the background */
static void several(void)
{
	int runs = 0, missed = 0;

	for (int from = FAR; from <= NEAR; from += 23, runs++) {
		rig(FOCUS_ONCE, FAR + 650);
		behind = FAR + 100;
		glass.focus = from;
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
	peak = FAR + 800; shake = 0.4; pass(5000);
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

				for (int peak = far; peak <= near; peak += 13)
					for (int from = far; from <= near; from += 163) {
						struct focus_search f; int is = SEARCH_GOES_ON, count = 0;

						search_begin(&f, from, far, near, 1, 0);
						while (is == SEARCH_GOES_ON && ++count < 40) {
							double d = (f.target - peak) / widths[w], s = 40000 * (1 + heights[h] / (1 + d * d)) * (1 + (n ? 0.02 : 0.003) * noise());
							unsigned int sharp[WINDOWS] = { s };

							if (f.target < far || f.target > near) { printf("outside: %d\n", f.target); return 1; }
							is = search_picture(&f, sharp);
						}
						runs++; pictures += count; found += is == SEARCH_FOUND;
						if (is == SEARCH_FOUND) { double e = fabs(f.target - peak); sum += e; most = fmax(most, e); wrong += e > limit; }
						if (count >= 40) { printf("no end\n"); return 1; }
					}
				int good = found >= runs * 0.95 && wrong <= runs * 0.02;
				if (heights[h] < 1 && (n || widths[w] > 300)) good = 1;	/* hardly any contrast: it may fail, but see below */
				printf("%5.0f %6.1f %5.3f  %4.0f%%  %4.1f%%  %7.1f %6.0f  %5.1f  %s\n", widths[w], heights[h], n ? 0.02 : 0.003, 100.0 * found / runs, 100.0 * wrong / runs, sum / (found + !found), most, (double)pictures / runs, good ? "good" : "BAD");
				bad += !good;
			}
	for (int n = 0, wall = 0; n < 1; n++) {	/* a wall without anything on it */
		for (int i = 0; i < 1000; i++) {
			struct focus_search f; int is = SEARCH_GOES_ON;

			search_begin(&f, far + i % (near - far), far, near, 1, 0);
			while (is == SEARCH_GOES_ON) {
				unsigned int sharp[WINDOWS] = { 40000 * (1 + 0.01 * noise()) };

				is = search_picture(&f, sharp);
			}
			wall += is == SEARCH_FOUND;
			if (is == SEARCH_FAILED && f.target != far + i % (near - far)) { printf("does not go back\n"); return 1; }
		}
		printf("a wall: %d of 1000 found\n", wall);
		bad += wall > 100;
	}
	how_long(500, 4096 + 1274, 67);	/* f/5.6, and what the depth of field makes of it */
	how_long(160, 4096 + 925, 400);	/* f/3.5 */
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
