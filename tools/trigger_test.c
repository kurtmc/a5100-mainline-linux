/*
 * Tests on a PC how the shutter button, the camera program and Android agree on one photo for one press (mainline/initramfs/trigger.h).
 * gcc -O2 -Wall -Wno-unused-function -o build/trigger_test tools/trigger_test.c && build/trigger_test
 * A photographer presses at random, turns the wheel, opens a menu that uses the button for itself, and Android gets everything late, up to two seconds and in one row, as on a camera that saves files. The camera program hears nothing while it
 * takes a photo. Then rows: a button that stays down, and presses that are quicker than the camera. Each press must give exactly one photo with the settings from before the press, or none if the menu was open.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static unsigned int now;	/* ms */
static int file_there[8];	/* the file in each place */
static int pretend_clock(int which, struct timespec *t) { t->tv_sec = now / 1000; t->tv_nsec = now % 1000 * 1000000l; return 0; }
static int pretend_unlink(const char *file) { file_there[atoi(strrchr(file, '-') + 1)] = 0; return 0; }
static struct { const char *why; int times; } left[12];	/* what trigger.h says about the presses that were left to Android */
static int hear(const char *form, ...)
{
	va_list a;
	const char *why;
	int i = 0;

	va_start(a, form);
	if (strstr(form, "left")) {
		(void)va_arg(a, unsigned int);
		why = va_arg(a, const char *);
		while (left[i].why && left[i].why != why)
			i++;
		left[i].why = why;
		left[i].times++;
	}
	va_end(a);
	return 0;
}
#define clock_gettime pretend_clock
#define unlink pretend_unlink
#define printf hear
#include "../mainline/initramfs/trigger.h"
#undef printf
#undef unlink
#undef clock_gettime

static struct live_shared shared;
static unsigned int seed;
static unsigned int dice(unsigned int n) { seed = seed * 1664525 + 1013904223; return (seed >> 8) % n; }

/* What the photographer did */
enum { HALF_DOWN, HALF_UP, FULL_DOWN, FULL_UP, WHEEL, MENU, EVENTS = 4000 };
static struct happened { int what; unsigned int at, to_app, half; int clicks, menu, dropped; } event[EVENTS];
static int events, heard, app_heard;
static unsigned int back;	/* when the app came back */

/* Every photo that was wanted */
static struct { unsigned int press, half, taken; int clicks, at_once; } photo[EVENTS];

static int failed;
static void bad(const char *what, unsigned int a, unsigned int b) { if (failed++ < 12) printf("  WRONG at %u ms (seed %u): %s: %u, %u\n", now, seed, what, a, b); }

/* Android: the app and the service, which hear everything late */
static struct app {
	int clicks, menu, alive;
	unsigned int half, seen, waiting[64], count, sent, adopted[16], adopt, press_seen[LIVE_PHOTOS], since[LIVE_PHOTOS];
	unsigned int own[EVENTS], orders[EVENTS], number[EVENTS], saved;	/* the orders of this app, their presses and their photos */
	int let_go;
	struct live_wish wish;
	struct live_ready ready;
} app;

static void app_tells(void)
{
	app.wish.brighter = app.clicks;
	app.ready.armed = app.menu ? 0 : ARM_FOCUS | ARM_PHOTO;
	app.ready.seen = app.seen;
	shared.asks++;
	*(struct live_wish *)&shared.asked = app.wish;
	*(struct live_ready *)&shared.ready = app.ready;
	shared.asks++;
}

static void app_orders(unsigned int press)
{
	unsigned int k = shared.orders + 1;

	*(struct live_wish *)&shared.order[k % LIVE_PHOTOS].wish = app.wish;
	shared.order[k % LIVE_PHOTOS].press = press;
	app.own[app.sent] = k;
	app.orders[app.sent++] = press;
	shared.orders = k;
}

/* 1: it has. 2: that waits for its turn. */
static int app_asked_for(unsigned int press)
{
	for (unsigned int i = 0; i < app.sent; i++)
		if (app.orders[i] == press)
			return 1;
	for (unsigned int i = 0; i < app.count; i++)
		if (app.waiting[i] == press)
			return 2;
	return 0;
}

static void app_step(void)
{
	if (!app.alive) {	/* nobody hears it */
		while (app_heard < events && (int)(now - event[app_heard].to_app) >= 0)
			app_heard++;
		return;
	}
	if (now % 40 == 0)
		shared.wanted++;
	for (unsigned int i = app.sent > LIVE_PHOTOS ? app.sent - LIVE_PHOTOS : 0; i < app.sent; i++)	/* the service notes the answers before their places are used again */
		if (!app.number[i] && (int)(shared.orders_heard - app.own[i]) >= 0)
			app.number[i] = shared.order_photo[app.own[i] % LIVE_PHOTOS];
	if (now % 40 == 20) {	/* a result */
		unsigned int taken = 0;

		for (unsigned int i = 0; i < app.sent; i++)
			taken += app.number[i] && (int)(shared.photo_taken - app.number[i]) >= 0;
		for (int i = 0; i < LIVE_PHOTOS; i++) {
			unsigned int press = shared.press[i];

			if (press != app.press_seen[i])
				app.since[i] = now;
			app.press_seen[i] = press;
			if (press && (now - app.since[i] > 1000 || app_asked_for(press) == 2) && app_asked_for(press) != 1 && app.sent - app.saved < LIVE_PHOTOS && shared.orders - shared.orders_heard < LIVE_PHOTOS) {	/* the photo is there, so this one waits for nothing */
				for (unsigned int k = 0; k < app.count; k++)
					if (app.waiting[k] == press)
						memmove(app.waiting + k, app.waiting + k + 1, (--app.count - k) * sizeof(*app.waiting));
				app_orders(press);
			}
		}
		if (app.count && taken == app.sent && app.sent - app.saved < LIVE_PHOTOS && shared.photo_wanted - shared.photo_done < LIVE_PHOTOS) {
			app_orders(app.waiting[0]);
			memmove(app.waiting, app.waiting + 1, --app.count * sizeof(*app.waiting));
		} else if (app.let_go && !app.count && taken == app.sent) {	/* the photo is taken, the focus can go */
			app.let_go = 0;
			app.wish.focus_stop++;
			app.ready.stop_press = app.half;
			app.half = 0;
			app_tells();
		}
	}
	while (app_heard < events && (int)(now - event[app_heard].to_app) >= 0) {
		struct happened *e = &event[app_heard++];

		switch (e->what) {
		case WHEEL: app.clicks++; app.seen = e->at; app_tells(); break;
		case MENU: app.menu = !app.menu; app.seen = e->at; app_tells(); break;
		case HALF_DOWN:
			if (app.menu || (e->to_app - e->at < 100 && dice(30) == 0))	/* it was busy with something else */
				break;
			app.half = e->at;
			app.let_go = 0;
			app.wish.focus_start++;
			app.ready.start_press = e->at;
			app_tells();
			break;
		case HALF_UP:
			if (app.menu || !app.half)
				break;
			app.let_go = 1;	/* now, or after the photo */
			break;
		case FULL_DOWN:
			if (!app.menu && (!app.half || app.let_go)) {
				app.half = e->at;
				app.let_go = 0;
				app.wish.focus_start++;
				app.ready.start_press = e->at;
				app_tells();
			}
			if (!app.menu && !app_asked_for(e->at)) {
				if (dice(12) == 0 || app.count >= 3)
					e->dropped = 1;	/* the app is busy with something else, or it was too many presses */
				else
					app.waiting[app.count++] = e->at;
			}
			break;
		}
	}
}

/* The lens has a process of its own, which looks at the wish now and then. If a stop and a start came since the last time, it takes the stop first, as glass.h does. */
static unsigned int lens_press, searches_until, started, stopped;
static int quiet_since;
static void lens_step(void)
{
	if (dice(3))
		return;
	if (shared.wish.focus_stop != stopped) {
		stopped = shared.wish.focus_stop;
		lens_press = 0;
	}
	if (shared.wish.focus_start != started) {
		started = shared.wish.focus_start;
		lens_press = trigger.focus_press ? trigger.focus_press : 1;
		searches_until = now + 150;
	}
	shared.state.focus_number = started;
	if (lens_press && heard && heard != quiet_since && now - event[heard - 1].at > 8000 && shared.photo_wanted == shared.photo_taken && app.alive && !app.count && !app.let_go) {
		bad("the focus stays", lens_press, 0);
		quiet_since = heard;
	}
}

/* The camera program */
static unsigned int busy_until, file_at[EVENTS], fetched_at;
static void camera_step(void)
{
	for (; shared.photo_done != shared.photo_taken && (int)(now - file_at[shared.photo_done + 1]) >= 0; ) {
		unsigned int n = shared.photo_done + 1;

		if (file_there[n % LIVE_PHOTOS] && (int)shared.fetched[n % LIVE_PHOTOS] != file_there[n % LIVE_PHOTOS] && (!back || photo[file_there[n % LIVE_PHOTOS]].taken > back))	/* what the app had asked for when it ended is lost, as before */
			bad("a file is lost", n, file_there[n % LIVE_PHOTOS]);
		file_there[n % LIVE_PHOTOS] = n;
		shared.photo_done = n;
	}
	if (app.saved < app.sent && app.number[app.saved] && (int)(shared.photo_done - app.number[app.saved]) >= 0) {	/* the service fetches the files that its app has asked for, one after the other, and that takes a while */
		unsigned int n = app.number[app.saved];

		if (!fetched_at)
			fetched_at = now + 100 + dice(1500);
		if ((int)(now - fetched_at) >= 0) {
			if (file_there[n % LIVE_PHOTOS] != (int)n && photo[n].taken > back)
				bad("a file is not there", n, file_there[n % LIVE_PHOTOS]);
			shared.fetched[n % LIVE_PHOTOS] = n;
			fetched_at = 0;
			app.saved++;
		}
	}
	if ((int)(now - busy_until) < 0)
		return;
	if (shared.photo_began != shared.photo_taken)
		shared.photo_taken = shared.photo_began;
	if (dice(2000) == 0) {	/* it is busy with something else, such as live view's new start */
		busy_until = now + dice(700);
		return;
	}
	trigger_step();
	while (heard < events && (int)(now - event[heard].at) >= 0) {
		struct happened *e = &event[heard++];
		unsigned int before = shared.photo_wanted, start = trigger.start;

		if (e->what == WHEEL || e->what == MENU)
			trigger_event(0, e->what == WHEEL ? 2 : 1, 8, 1, e->at);
		else
			trigger_event(1, 1, e->what <= HALF_UP ? TRIGGER_HALF : TRIGGER_FULL, e->what == HALF_DOWN || e->what == FULL_DOWN, e->at);
		if (shared.photo_wanted != before)
			for (int i = heard - 1; i < events && (int)(now - event[i].at) >= 0; i++)	/* it can have been pressed a while ago, when this program heard nothing */
				photo[shared.photo_wanted].at_once = event[i].clicks + 1;
		if (shared.photo_wanted - shared.photo_done > LIVE_PHOTOS)
			bad("no room for a photo", shared.photo_wanted, shared.photo_done);
		if (start != trigger.start && before != shared.photo_taken)
			bad("a new search while a photo waits for its own", e->at, before);
	}
	if (shared.photo_wanted != shared.photo_taken && shared.state.focus_number == shared.wish.focus_start && (int)(now - searches_until) >= 0) {
		unsigned int n = shared.photo_taken + 1;

		photo[n].clicks = shared.photo[n % LIVE_PHOTOS].brighter;
		photo[n].press = shared.press[n % LIVE_PHOTOS];
		photo[n].half = lens_press;
		photo[n].taken = now;
		for (unsigned int i = 0; i < LIVE_PHOTOS && !photo[n].press; i++)	/* an order of Android's: whose? */
			if (shared.order_photo[i] == n)
				photo[n].press = shared.order[i].press;
		shared.photo_began = n;
		busy_until = now + 200 + dice(300);
		file_at[n] = (n > 1 && (int)(file_at[n - 1] - now) > 0 ? file_at[n - 1] : now) + 1000 + dice(3000);
	}
}

static void happens(int what, unsigned int at, unsigned int half, int late)
{
	struct happened *e = &event[events];

	*e = (struct happened){ what, at, at + 15 + dice(late), half, e[-!!events].clicks + (what == WHEEL), (e[-!!events].menu + (what == MENU)) & 1 };
	if (events && (int)(e->to_app - e[-1].to_app) < 0)
		e->to_app = e[-1].to_app;
	events++;
}

static void begin(void)
{
	events = heard = app_heard = 0;
	now = 5000;
	busy_until = fetched_at = 0;
	lens_press = searches_until = started = stopped = quiet_since = 0;
	memset(&shared, 0, sizeof(shared));
	memset(&app, 0, sizeof(app));
	memset(&trigger, 0, sizeof(trigger));
	memset(photo, 0, sizeof(photo));
	memset(event, 0, sizeof(event));
	memset(file_there, 0, sizeof(file_there));
	shared.able = ABLE_FOCUS;
	trigger.s = &shared;
	trigger.ready_to_hear = -1;
	app.alive = 1;
	app_tells();
}

/* What a photographer by chance does too seldom */
static void seldom(void)
{
	unsigned int awake;

	begin();	/* half pressed and let go while the camera program was busy: it hears of both at once */
	app.ready.start_press = app.ready.stop_press = 4000;
	app.wish.focus_start++;
	app.wish.focus_stop++;
	app_tells();
	for (trigger_step(); now < 5020; now++)
		lens_step();
	for (trigger_step(); now < 5040; now++)
		lens_step();
	if (!started || lens_press)
		bad("a short half press keeps the focus", started, lens_press);

	begin();	/* a file that nobody has fetched lies where the next one goes */
	shared.photo_wanted = shared.photo_began = shared.photo_taken = shared.photo_done = LIVE_PHOTOS;
	file_there[1] = 1;
	shared.wanted++;
	trigger_step();
	now += 10;
	trigger_event(1, 1, TRIGGER_FULL, 1, now);
	if (shared.photo_wanted != LIVE_PHOTOS)
		bad("the button takes the place of a file", shared.photo_wanted, 1);
	shared.fetched[1] = 1;
	trigger_step();
	if (file_there[1])
		bad("the file stays", 1, 0);
	now += 10;
	trigger_event(1, 1, TRIGGER_FULL, 1, now);
	if (shared.photo_wanted != LIVE_PHOTOS + 1 || shared.press[1] != now)
		bad("the button does not work when the file is gone", shared.photo_wanted, shared.press[1]);
	awake = shared.wanted;	/* the app stands still from here on */
	for (int i = 0; i < 1500; i++, now++)
		trigger_step();
	if (shared.wanted == awake)
		bad("live view rests before the photo is taken", shared.photo_wanted, shared.photo_taken);
	shared.photo_began = shared.photo_taken = shared.photo_wanted;
	shared.photo_done = LIVE_PHOTOS + 1;
	shared.fetched[2] = 2;
	trigger_event(1, 1, TRIGGER_FULL, 1, now);
	if (shared.photo_wanted != LIVE_PHOTOS + 1)
		bad("a photo although nobody looks", shared.photo_wanted, 0);
	file_there[3] = LIVE_PHOTOS + 3;	/* the service says late that it has read the one before */
	shared.photo_wanted = LIVE_PHOTOS + 3;
	shared.fetched[3] = 3;
	trigger_step();
	if (!file_there[3])
		bad("a file is deleted that nobody has read", LIVE_PHOTOS + 3, 0);

	begin();	/* the settings of the photo */
	app.wish.hold = HOLD_WHITE;
	app.wish.zoom = 2;
	app.wish.focus_by = 40;
	app.wish.iso = 800;
	app.ready.hold = HOLD_EXPOSURE;
	app_tells();
	shared.wanted++;
	trigger_step();
	now += 10;
	trigger_event(1, 1, TRIGGER_HALF, 1, now);
	if (shared.wish.hold != (HOLD_WHITE | HOLD_EXPOSURE) || shared.wish.focus_by || shared.wish.focus_start != 1 || shared.ahead != now)
		bad("live view after a half press", shared.wish.hold, shared.wish.focus_by);
	now += 70;
	trigger_event(1, 1, TRIGGER_FULL, 1, now);
	if (shared.photo_wanted != 1 || shared.photo[1].hold || shared.photo[1].zoom || shared.photo[1].focus_by || shared.photo[1].iso != 800 || shared.wish.focus_start != 1)
		bad("the photo's settings", shared.photo[1].hold, shared.photo[1].iso);
	shared.by_android = 1;
	shared.photo_taken = 1;
	trigger_event(1, 1, TRIGGER_FULL, 1, now + 500);
	if (shared.photo_wanted != 1)
		bad("the button works although it should not", 0, 0);
}

/* One hour of a photographer in a few seconds. late: ms that Android needs at most. Returns how many of 100 photos were taken at once. */
static unsigned int photographer(unsigned int with, int late, int presses, int hasty, int dies)
{
	unsigned int at = 10000, quick = 0, count = 0, end, end_of_app;

	seed = with;
	begin();
	for (int i = 0; i < presses; i++) {
		unsigned int half = at;

		happens(HALF_DOWN, at, half, late);
		at += dice(3) ? 20 + dice(120) : 300 + dice(1500);
		if (dice(8) == 0)
			happens(WHEEL, at, half, late), at += 1 + dice(200);
		if (dice(6)) {
			happens(FULL_DOWN, at, half, late), at += 30 + dice(300);
			happens(FULL_UP, at, half, late), at += 5 + dice(80);
			if (dice(10) == 0) {	/* once more without letting go half way */
				happens(FULL_DOWN, at, half, late), at += 30 + dice(300);
				happens(FULL_UP, at, half, late), at += 5 + dice(80);
			}
		}
		happens(HALF_UP, at, half, late);
		at += 100 + dice(hasty ? 900 : 9000);
		for (int n = dice(3) ? 0 : dice(4); n; n--)
			happens(WHEEL, at, 0, late), at += 1 + dice(400);
		if (dice(7) == 0) {
			happens(MENU, at, 0, late), at += 1 + dice(3000);
			if (dice(3) == 0) {	/* the button in the menu */
				happens(HALF_DOWN, at, at, late), happens(FULL_DOWN, at + 60, at, late), happens(FULL_UP, at + 200, at, late), happens(HALF_UP, at + 260, at, late);
				at += 270 + dice(200);
			}
			happens(MENU, at, 0, late), at += 1 + dice(1500);
		}
	}
	end = at + 60000;
	end_of_app = event[events / 2].at + 3;
	back = dies ? end_of_app + 30000 : 0;
	for (; (int)(end - now) > 0; now++) {
		if (dies && now == end_of_app)
			app.alive = 0;
		if (dies == 1 && now == end_of_app + 200) {	/* the service hears that its app is gone. With dies == 2 it ends, too */
			app.ready.armed = app.ready.stop_press = 0;
			app.wish.focus_stop++;
			shared.asks++;
			*(struct live_wish *)&shared.asked = app.wish;
			*(struct live_ready *)&shared.ready = app.ready;
			shared.asks++;
		}
		if (dies && now == back) {
			int clicks = app_heard ? event[app_heard - 1].clicks : 0, menu = app_heard ? event[app_heard - 1].menu : 0;

			memset(&app, 0, sizeof(app));
			app.alive = 1;
			app.wish = *(struct live_wish *)&shared.asked;
			app.wish.focus_stop++;	/* a new session lets go of whatever the last one held */
			app.clicks = clicks;	/* it asks how everything is set */
			app.menu = menu;
			app.seen = now;
			app_tells();
		}
		app_step();
		camera_step();
		lens_step();
	}
	for (int i = 0; i < events; i++) {
		int photos = 0;

		if (event[i].what != FULL_DOWN)
			continue;
		for (unsigned int n = 1; n <= shared.photo_wanted; n++)
			if (photo[n].press == event[i].at) {
				photos++;
				if (dies && event[i].at > end_of_app - 5000 && event[i].at < back + 3000)
					continue;
				if (photo[n].clicks < event[i].clicks || (photo[n].at_once && photo[n].clicks >= photo[n].at_once))	/* a photo that waited for its turn at Android gets the settings of that moment, as always */
					bad("photo with other settings", photo[n].clicks, event[i].clicks);
				if (photo[n].at_once)
					quick++;
				if (!photo[n].half || trigger_later(event[i].half, photo[n].half))
					bad("photo without its focus", photo[n].half, event[i].half);
				count++;
			}
		if (dies && event[i].at > end_of_app - 5000 && event[i].at < back + 3000) {	/* what was on its way when the app ended is lost with it, but not a photo that was taken */
			if (photos > 1 || (photos && event[i].at > end_of_app + LOOKED_AT + 1700 && event[i].at < back - late))
				bad("a photo although nobody is there", event[i].at - end_of_app, photos);
			continue;
		}
		if (event[i].menu ? photos : photos > 1 || (!photos && !event[i].dropped))
			bad(event[i].menu ? "a photo in the menu" : "photos for a press", event[i].at, photos);
	}
	for (int i = 0; i < LIVE_PHOTOS; i++)
		if (shared.press[i] || (file_there[i] && !dies))	/* the one that an app had asked for when it ended is lost, as before */
			bad("a photo that nobody fetched", shared.press[i], file_there[i]);
	return count ? quick * 100 / count : 0;
}

/* The button stays down with ARM_ROW, or is pressed again and again without letting go half way. The camera needs 250 ms for a photo and can begin the next one 320 ms after the last, a file needs 2.2 s. lost: nobody says that the button is up. */
enum { PRESSES = 12 };
static void row(unsigned int with, int late, int armed, const int *down, const int *pause, int presses, int lost)
{
	unsigned int at[PRESSES], up[PRESSES], began[60] = { 0 }, wanted_at[60] = { 0 }, mine[60] = { 0 }, claimed[60] = { 0 }, orders = 0, claims = 0, last = 0, file = 0, seen = 0, gone = 0, count[PRESSES] = { 0 }, n, end;
	int next_down = 0, next_up = 0;

	seed = with;
	begin();
	app.ready.armed = armed;
	shared.asks++;
	*(struct live_ready *)&shared.ready = app.ready;
	shared.asks++;
	end = now + 200;
	for (int i = 0; i < presses; i++)
		at[i] = end, up[i] = end += down[i], end += pause[i];
	for (end += 30000; (int)(end - now) > 0; now++) {
		if (now % 40 == 0)
			shared.wanted++;
		if (shared.photo_done != shared.photo_taken && now - file >= 2200)
			file_there[++shared.photo_done % LIVE_PHOTOS] = 1, file = now;
		if (now % 40 == 20 && dice(late / 40 + 1) == 0)	/* the app: it claims what it knows, and what follows that in a row. The first photo of a press that was left to it is ordered */
			for (unsigned int press = 0, k = 0; k < LIVE_PHOTOS; k++, press = 0) {
				for (int i = 0; i < LIVE_PHOTOS; i++)
					if (shared.press[i] && (!press || trigger_later(press, shared.press[i])))
						press = shared.press[i];
				if (!press || shared.orders != shared.orders_heard)
					break;
				shared.order[(shared.orders + 1) % LIVE_PHOTOS].press = press;
				claimed[claims++] = press;
				shared.orders++;
				for (int i = 0; i < LIVE_PHOTOS; i++)
					if (shared.press[i] == press)
						orders++;
				break;
			}
		if (gone < orders && gone < shared.photo_done)
			gone++, shared.fetched[gone % LIVE_PHOTOS] = gone;
		if ((int)(now - busy_until) < 0)
			continue;
		shared.photo_taken = shared.photo_began;
		trigger_step();
		for (; next_down < presses && (next_down == next_up || lost) && now >= at[next_down]; next_down++)
			trigger_event(1, 1, TRIGGER_FULL, 1, at[next_down]), next_up += lost;
		for (; !lost && next_up < next_down && now >= up[next_up]; next_up++) {
			trigger_event(1, 1, TRIGGER_FULL, 0, up[next_up]);
			if (next_down < presses && now >= at[next_down])
				trigger_event(1, 1, TRIGGER_FULL, 1, at[next_down]), next_down++;
		}
		if (lost == 1 && now >= up[0])
			trigger_event(1, 0, 3, 0, now), lost++;
		if (shared.photo_wanted == shared.photo_taken && now - last >= 320)
			trigger_row();
		if (shared.photo_wanted >= sizeof(mine) / sizeof(*mine)) {
			bad("a row without an end", shared.photo_wanted, trigger.full);
			return;
		}
		while (seen != shared.photo_wanted) {
			seen++;
			mine[seen] = shared.press[seen % LIVE_PHOTOS];
			wanted_at[seen] = now;
		}
		if (shared.photo_wanted != shared.photo_taken && now - last >= 320 && shared.photo_wanted - shared.photo_done <= LIVE_PHOTOS)
			began[++shared.photo_began] = last = now, busy_until = now + 250, file = shared.photo_done == shared.photo_taken ? now : file;
	}
	n = shared.photo_wanted;
	for (unsigned int k = 1; k <= n; k++) {
		int i = presses - 1;

		while (i > 0 && trigger_later(at[i], mine[k]))
			i--;
		if (mine[k] - at[i] != count[i]++)
			bad("a photo of no press", mine[k], k);
		if (count[i] > 1 && trigger_later(wanted_at[k], up[i]))
			bad("a photo after the button was up", wanted_at[k] - up[i], k);
		if (!began[k] || (k > 1 && k <= LIVE_PHOTOS && armed & ARM_ROW && count[i] > 1 && began[k] - began[k - 1] > 322))
			bad("a row that stands still", began[k] - began[k - 1], k);
	}
	for (int i = 0; i < presses; i++) {
		int most = armed & ARM_ROW ? (down[i] + 319) / 320 : 1;

		if (!count[i] || (int)count[i] > most || (armed & ARM_ROW && most <= LIVE_PHOTOS && (int)count[i] < most - (i > 0)))
			bad("photos for a press", count[i], most);
	}
	for (unsigned int k = 0; k < claims; k++)
		if (!claimed[k] || claimed[k] != mine[k + 1])
			bad("the app asked for something else", claimed[k], k);
	if (claims != n || shared.photo_done != n)
		bad("a photo that nobody asked for", claims, n);
}

static void rows(void)
{
	static const int long_ago[PRESSES] = { 900, 900, 900 };

	for (unsigned int i = 1; i <= 300; i++) {
		int down[PRESSES], pause[PRESSES];

		seed = i * 7919;
		for (int k = 0; k < PRESSES; k++)
			down[k] = 30 + dice(2500), pause[k] = 60 + dice(3000);
		row(i, dice(1500), ARM_PHOTO | ARM_ROW, down, long_ago, 1, 0);
		row(i, dice(1500), ARM_PHOTO | ARM_ROW, down, pause, 1, 1);
		for (int k = 0; k < PRESSES; k++)
			down[k] = 30 + dice(60), pause[k] = 60 + dice(60) + (k % 3 == 2) * 1000;
		row(i, dice(1500), ARM_PHOTO, down, pause, 6, 0);
	}
}

/* A button that goes away while the process that makes a file still has it open, as each such process has all that was open when it began. Nothing may come from it any more, and no other file may be closed for it. */
static void gone(void)
{
	struct trigger_news e = { .events = 1 }, news[4];
	int ends[2], hold[2], count;
	pid_t file;

	memset(&trigger, 0, sizeof(trigger));
	trigger.ready_to_hear = syscall(__NR_epoll_create1, 0);
	if (pipe(ends) || pipe(hold))
		exit(2);
	trigger.device[0].fd = ends[0];
	syscall(__NR_epoll_ctl, trigger.ready_to_hear, 1, ends[0], &e);
	file = fork();
	if (!file) {
		close(ends[1]);
		close(hold[1]);
		_exit(read(hold[0], news, 1));
	}
	close(ends[1]);
	if (syscall(__NR_epoll_wait, trigger.ready_to_hear, news, 4, 1000) != 1)
		exit(2);
	trigger_read(0);
	count = syscall(__NR_epoll_wait, trigger.ready_to_hear, news, 4, 0);
	if (count || trigger.device[0].fd) {
		puts("WRONG: a button that is gone is still heard");
		failed++;
	}
	close(hold[1]);
	waitpid(file, 0, 0);
	close(hold[0]);
	close(trigger.ready_to_hear);
	memset(&trigger, 0, sizeof(trigger));
}

int main(void)
{
	static const struct { const char *name; int late, hasty, dies; } sort[] = { { "Android is quick", 30, 0, 0 }, { "Android is late", 1400, 0, 0 }, { "Android is late, the photographer is not", 1400, 1, 0 }, { "Android is very late", 2500, 1, 0 }, { "the app ends and is back", 1400, 0, 1 }, { "the service ends and is back", 300, 0, 2 } };
	int all;

	gone();
	seldom();
	printf("%s what happens seldom\n", failed ? "FAIL" : "PASS");
	all = failed;
	failed = 0;
	rows();
	printf("%s rows: 300 times the button stays down, its end is lost, and six quick presses\n", failed ? "FAIL" : "PASS");
	all += failed;
	for (unsigned int s = 0; s < sizeof(sort) / sizeof(*sort); s++) {
		unsigned int time = 0;

		failed = 0;
		memset(left, 0, sizeof(left));
		for (unsigned int i = 1; i <= 20; i++)
			time += photographer(i * 7919 + s, sort[s].late, 100, sort[s].hasty, sort[s].dies);
		printf("%s %s: 20 photographers with 100 presses, %u%% of the photos at once. The others:", failed ? "FAIL" : "PASS", sort[s].name, time / 20);
		for (int i = 0; left[i].why; i++)
			printf("%s %d %s", i ? "," : "", left[i].times, left[i].why);
		printf("\n");
		all += failed;
	}
	return all > 0;
}
