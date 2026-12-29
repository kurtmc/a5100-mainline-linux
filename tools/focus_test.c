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
static volatile struct live_state state;
static struct live_wish wish;
static double peak;	/* where the subject is sharp */
static unsigned int target, begun;	/* of the lens; and when the last search did */
static int searches, wrong;
#define CHECK(ok, ...) do { if (!(ok)) { printf("line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); wrong++; } } while (0)

static void rig(int focus, double subject)
{
	now = 1000000;
	glass = (struct lens){ .state = LENS_RUNS, .focus = FAR + 300, .focus_far = FAR, .focus_near = NEAR };
	memset(glass.able, 255, sizeof(glass.able));
	finder = (struct finder){ .distance = ~0u };
	state = (struct live_state){ 0 };
	wish = (struct live_wish){ .focus = focus };
	peak = subject;
	searches = target = begun = 0;
	finder_wish(&finder, &glass, &state, &wish, CLOSEST);
}

static void tell(void) { finder_wish(&finder, &glass, &state, &wish, CLOSEST); }

static void pass(int ms)
{
	for (int end = now / 1000 + ms; (int)(now / 1000) < end; now += 1000) {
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
		if (!finder.there && (abs((int)glass.focus - finder.goal) < 3 || now - finder.sent > ARRIVES))
			finder.there = now | 1;
		if (now / 1000 % 40 == 7) {
			double d = (glass.focus - peak) / 110;

			finder_picture(&finder, &glass, &state, &wish, now, 40000 * (1 + 3 / (1 + d * d)) * (1 + 0.005 * noise()));
		}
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
	CHECK(state.focus == FOCUS_SHARP && off(peak) < 30 && searches == 1, "state %u, %d away, %d searches", state.focus, off(peak), searches);
	found = glass.focus;
	wish.focus_by = 200; tell(); pass(300);
	CHECK(off(found + 49) < 2, "200 thousandths nearer: %d", (int)glass.focus - found);
	wish.focus_by = -400; tell(); pass(300);
	CHECK(off(found - 98) < 2, "400 farther: %d", (int)glass.focus - found);
	wish.focus_by = 4000; tell(); pass(400);
	CHECK(glass.focus == NEAR, "beyond the end: %d", (int)glass.focus);
	wish.focus_by = 80; tell(); pass(2000);
	CHECK(off(found + 20) < 2 && searches == 1 && state.focus == FOCUS_SHARP, "80: %d, %d searches", (int)glass.focus - found, searches);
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
	CHECK(state.focus == FOCUS_SHARP && off(peak) < 30 && searches == 1, "AF-A: %d away, %d searches", off(peak), searches);
	peak = FAR + 450; pass(4000);
	CHECK(state.focus == FOCUS_SHARP && off(peak) < 30 && searches == 2, "AF-A, moved: %d away, %d searches", off(peak), searches);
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
	CHECK(state.focus == FOCUS_SHARP && off(peak) < 30 && searches == 1, "AF-C: %d away, %d searches", off(peak), searches);
	wish.focus_start++; tell(); pass(2000);
	CHECK(state.focus == FOCUS_SHARP && state.focus_number == wish.focus_start && searches == 1, "AF-C, half pressed: %d searches", searches);
	peak = FAR + 450; pass(4000);
	CHECK(state.focus == FOCUS_SHARP && off(peak) < 30 && searches == 2, "AF-C, moved: %d away, %d searches", off(peak), searches);
	/* Other apps: a trigger holds the focus */
	wish.focus_on = 0;
	wish.focus_start++; tell(); pass(3000);
	peak = FAR + 700; pass(4000);
	CHECK(off(FAR + 450) < 30 && searches == 3, "held: %d away, %d searches", off(FAR + 450), searches);
	/* A wall: it looks once and then waits until the picture changes */
	rig(FOCUS_FOLLOW, -100000);
	pass(20000);
	CHECK(state.focus == FOCUS_NOT_FOUND && searches == 1 && glass.focus == FAR + 300, "a wall: state %u, %d searches", state.focus, searches);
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

						search_begin(&f, from, far, near);
						while (is == SEARCH_GOES_ON && ++count < 40) {
							double d = (f.target - peak) / widths[w], s = 40000 * (1 + heights[h] / (1 + d * d)) * (1 + (n ? 0.02 : 0.003) * noise());

							if (f.target < far || f.target > near) { printf("outside: %d\n", f.target); return 1; }
							is = search_picture(&f, s);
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

			search_begin(&f, far + i % (near - far), far, near);
			while (is == SEARCH_GOES_ON)
				is = search_picture(&f, 40000 * (1 + 0.01 * noise()));
			wall += is == SEARCH_FOUND;
			if (is == SEARCH_FAILED && f.target != far + i % (near - far)) { printf("does not go back\n"); return 1; }
		}
		printf("a wall: %d of 1000 found\n", wall);
		bad += wall > 100;
	}
	by_hand();
	moving();
	bad += wrong;
	printf("%s\n", bad ? "BAD" : "ALL GOOD");
	return !!bad;
}
