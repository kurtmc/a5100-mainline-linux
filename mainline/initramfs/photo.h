#pragma once
/* A full-size photo in the middle of live view: which lists of register writes it needs, and the order of the steps. */
#include "liveview.h"
#include "still.h"
#include "shutter.h"

/* shutter: capture with the mechanical shutter. Without that file there are no times below PHOTO_LEAST.
 * fix: the end of back.ops, it switches on the half of the raw engine that corrects pictures. develops: the entry of back.ops at which Sony's software begins with the development */
struct photo_lists { struct list capture, shutter, follow /* shutter.ops for a photo that begins while the last one is still developed */, develop, back, fix; unsigned int develops; };

static struct list list_from(const char *dir, const char *name)
{
	char path[200];

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	return list_load(path);
}

/* DIR has the files that tools/still_replay.py makes. */
static void photo_prepare(struct photo_lists *p, const char *dir)
{
	char path[200];
	int strips = 0;

	p->capture = list_from(dir, "capture.ops");
	snprintf(path, sizeof(path), "%s/shutter.ops", dir);
	if (!access(path, 0))
		p->shutter = list_load(path);
	snprintf(path, sizeof(path), "%s/follow.ops", dir);
	if (p->shutter.count && !access(path, 0))
		p->follow = list_load(path);
	p->develop = list_from(dir, "develop.ops");
	p->back = list_from(dir, "back.ops");
	for (unsigned int i = 0; i < p->develop.count; i++)
		strips += p->develop.op[i].kind == MARK && p->develop.op[i].value == STRIP_BEGINS;
	for (unsigned int i = 0; i < p->back.count; i++) {
		const struct op *o = &p->back.op[i];

		if (o->kind == MARK && o->value == 23)
			p->develops = i;
		if (o->kind == MARK && o->value == 21) {
			p->fix = (struct list){ o, p->back.count - i, 0 };
			p->back.count = i;
		}
	}
	if (strips != 3 || !p->develops || !p->fix.count || p->back.last_wait >= p->back.count)
		stop("the photo's lists are too old", p->develops, p->fix.count);
	snprintf(path, sizeof(path), "%s/table.bin", dir);
	if (load_file(TABLE, path) != 3 * 0x2760)
		stop("the table for the development is not complete", 0, 0);
}

static struct shutter shutter;
static int shutter_holds;	/* the driver of the buttons (drivers/front-cxd90014.c) is silent, the same port talks about a photo */

static void shutter_hold(int on)
{
	int fd = open("/sys/bus/platform/devices/f2405600.front/hold", O_WRONLY);

	if (fd >= 0 && write(fd, on ? "1" : "0", 1) == 1)
		shutter_holds = on;
	close(fd);
}

/* Call this now and then: the buttons can be read again as soon as the power chip has finished with a photo. */
static void shutter_release(void)
{
	if (shutter_holds && shutter_rested())
		shutter_hold(0);
}

#include "strobe.h"

/* What of a photo goes on at the same time, as in Sony's software. tools/still_overlap.py proves that each overlap was recorded. serve's argument "together=" changes it, for tries on the camera. */
enum { TOGETHER_BACK = 1 /* the development, with the way back to live view and with live view itself */, TOGETHER_TALK = 2 /* the talk with the power chip, with the end of live view and with the readout */,
	TOGETHER_SYNC = 4 /* the way back begins with the last sync, and the first picture right behind it */, TOGETHER_NEXT = 8 /* the next photo with the last strips of the development of this one */, TOGETHER_ALL = 15 };
static int photo_together = TOGETHER_ALL;
static int photo_beside;	/* serve.c: photo_take() may return while the development still runs. It goes on in live_step(). */

/* now_us() of what happened in the last photo. light: when the first line begins to collect it. dark: when the shutter has closed, or, without it, when the first line is read. read: when the raw picture is complete. developed: 0 as long as it is not.
 * Two that decide how soon live view is back, in us. file: how long the start of the process for the file took. sync: how long after a sync live view could go on, READY_UNTIL is the limit. */
static struct { unsigned int light, dark, read, developed, file, sync; } photo_times;

/* The next photo */
static struct {
	const struct list *capture;	/* 0: it is not set up yet */
	int talks;			/* 1: the power chip knows of it, -1: that did not work */
	int held;			/* the driver of the buttons was asked to be silent */
	unsigned int us, iso, begin;	/* us: of light */
	int off;
	struct white white;
} coming;

static unsigned int photo_raw = RAW_AT, photo_picture = PICTURE;	/* the places for the next photo */

static unsigned int strip_begun;	/* now_us(), or 0 between the strips of the development */
static int strips;		/* of this development that have begun */
static int tables_are_in;	/* the last photo worked, so the chip has the tables that follow.ops leaves out */
static int strip_rests;		/* the next photo comes: after the strip that runs now no other one is set up until its picture has begun, see photo_capture() */

static int strip_call(int begins)
{
	if (begins ? converting /* see STRIP_SAFE */ : strip_rests)
		return 1;
	strip_begun = begins ? now_us() | 1 : 0;
	strips += begins;
	return 0;
}

/* The marks in shutter.ops and develop.ops. The first part of the talk can be over before the list begins. */
static int shutter_call(unsigned int what)
{
	static unsigned int begin;
	int r = 0;

	switch (what - CALLS) {
	case 0:	/* live view is about to stop */
		begin = now_us();
		break;
	case 4:	/* it has stopped */
		if (!coming.talks) {
			if (!coming.held && !strobe_photo.fires)
				shutter_hold(1);
			coming.held = 1;
			if (!strobe_photo.fires && !shutter_rested() && now_us() - begin < 50000)
				return 1;
			coming.talks = shutter_begin(&shutter) ? -1 : 1;
		}
		r = coming.talks < 0 ? -1 : shutter_talk(&shutter);
		break;
	case 1:
		r = shutter_light(&shutter);
		photo_times.light = shutter.light;
		break;
	case 5:
		r = shutter_dark(&shutter);
		photo_times.dark = shutter.dark;
		break;
	case 2:
		r = shutter_read(&shutter);
		break;
	case 3:
		r = shutter_talk(&shutter);
		r = r ? r : shutter_end(&shutter);
		break;
	case STRIP_BEGINS - CALLS:
	case STRIP_ENDS - CALLS:
		r = strip_call(what == STRIP_BEGINS);
		break;
	}
	return r;
}

#if defined(SIMULATE) && !defined(SIM_CA)
#define shutter_call sim_call	/* liveview_sim.h has no power chip: the light takes no time */
static int sim_call(unsigned int what)
{
	if (what >= STRIP_BEGINS)
		return strip_call(what == STRIP_BEGINS);
	shutter.next = -1;
	if (what == CALLS + 1)
		photo_times.light = photo_times.dark = now_us();
	return 0;
}
#endif

/* serve.c: starts the process that makes the file, while the picture is read: nothing else is to be done then. That process sleeps until "done" is not 0:
 * then it is the address of the developed picture, or PHOTO_FAILED. Not with the flash: the power chip waits for the photo already, and only strobe_after() knows whether it is good. */
static struct {
	void (*begin)(void);
	volatile int *done;
	int (*free)(void);	/* whether the photo before has left the place of the picture. 0: it has */
	void (*choose)(struct development *d, int failed);	/* photos wait for their development (ring.h): which one comes now? d has the photo that was just taken. 0: always that one */
	void (*over)(const struct development *d, int failed);	/* with "choose": a development is over */
} photo_file;
#define PLACE_WAITS 10000000	/* us. Then something is wrong with the file before, and this photo takes its place */

static void file_begins_now(void)
{
	unsigned int from = now_us();

	photo_file.begin();
	photo_times.file = now_us() - from;
}

static int develop_step(void);
static void capture_is_late(const struct player *p);

#define CAPTURE_PATIENCE	50000	/* us. In good photos no wait took longer than 0.11 ms. The power chip waits, too, and so the pins of a photo without a picture are not high for longer than those of a good one */

/* The raw picture. Returns 0 if it is there. The photo before can still be developed meanwhile, but only when this picture has begun, and where this list has nothing to do.
 * In the recording nothing was written to the units of the development from the end of live view until 2.4 ms after bit 24 of 0xf302042c, which says that the picture has begun. Here the next strip used to be set up and started in the 2.3 ms
 * between the start of the picture's frame and that bit. 31 photos went well like that, and one waited for the bit in vain. That the one is the reason for the other is a guess.
 * If there is none, the power chip is told the rest all the same: it restarts the camera 29 s after a talk that broke off, and no photo works until then. */
static int photo_capture(const struct list *l)
{
	struct player p;
	int file = photo_file.begin && !strobe_photo.fires, told = 0;

	player_begin(&p, l);
	p.patience = CAPTURE_PATIENCE;
	while (player_step(&p, ~0u)) {
		unsigned int rest = p.mark == 3 && !p.failed && !p.waits ? player_rest(&p) : 0;	/* the picture has begun: 60 ms, while the lines are read */
		int late = p.waits && (ticks() - p.since) / 2 > 1000;	/* what it waits for will not come. The talk goes on */

		if (late && p.mark == 3 && !told++)
			capture_is_late(&p);
		if (file && rest > 20000) {	/* before the talk: that one can wait. What is not done when the lines are read costs live view a picture */
			file_begins_now();
			file = 0;
		} else if (photo_together & TOGETHER_TALK && shutter.next >= 0 && (rest > 1500 || late)) {
			if (shutter_talk(&shutter) < 0)
				player_fails(&p);
		}
		if (rest > 300) {
			strip_rests = 0;
			develop_step();
		}
		if (p.mark == 3 && !photo_times.dark) {
			photo_times.dark = now_us();	/* the electronic shutter */
			photo_times.light = photo_times.dark - coming.us;
		}
	}
	strip_rests = 0;
	if (play_talks || p.failed)
		player_tell(&p);
	if (p.failed && shutter.high) {
		int more;

		while ((more = shutter_finish(&shutter)) > 0)
			develop_step();
		printf(more ? "the talk with the power chip broke off\n" : "no picture, but the power chip has heard everything\n");
	}
	if (file)
		file_begins_now();
	photo_times.read = now_us();
	return p.failed;
}

/* The development, and what waits for a part of it */
static struct {
	const struct photo_lists *lists;	/* 0: there is none */
	struct player list;
	struct development what;
	int over, failed;
	struct player fix;
	int back, fixed;		/* back: the way back to live view is over. fixed: the engine for the correction is ready */
} developing;

static int photo_develops(void) { return !!developing.lists; }

/* Whether the next photo may begin. In the recording Sony's software ended live view for the second photo in the second strip of the first one's development, the light fell in that strip, too, and the lines were read during the third. */
static int photo_may_follow(void) { return !developing.lists || (photo_together & TOGETHER_NEXT && developing.lists->follow.count && tables_are_in && developing.back && developing.fixed && strips >= 2); }

/* Before develop_begin(), while no other development runs: the list for this one. */
static void develop_set(const struct photo_lists *p, const struct development *d)
{
	int now = bend_tables;

	if (!d->picture)
		return;
	photo_white(&p->develop, d->white);
	bend_tables = d->bends;
	photo_bend(&p->develop);
	bend_tables = now;
	photo_place(&p->develop, RAW_IN, d->raw);
	photo_place(&p->develop, DEVELOPED_OUT, ON_BUS(d->picture));
}

/* failed: there is no raw picture. */
static void develop_begin(const struct photo_lists *p, const struct development *d, int failed)
{
	memset(&developing, 0, sizeof(developing));
	strips = 0;
	developing.lists = p;
	developing.what = *d;
	developing.failed = failed;
	player_begin(&developing.list, &p->develop);
}

static void develop_over(void)
{
	volatile int *done = developing.what.done;

	developing.over = 1;
	strip_begun = 0;
	if (!developing.what.picture && !developing.failed)
		return;
	if (developing.what.last)
		photo_times.developed = now_us();
	if (play_talks || developing.list.failed)
		player_tell(&developing.list);
	if (photo_file.over)
		photo_file.over(&developing.what, developing.failed);
	if (!done)
		return;
	__sync_synchronize();
	*done = developing.failed ? PHOTO_FAILED : (int)developing.what.picture;
	wake(done);
}

/* What tells why a picture did not begin. Only reads, and only registers that live view reads, too. Bit 16 of DRIVE_START, CAPTURE and OUTPUT: it runs, bit 0: it waits for its start. So "sensor 1" is a frame that never began, and "sensor 10000, capture 1" one that the chain did not see. */
static void capture_is_late(const struct player *p)
{
	printf("entry %u is late: sensor %x, capture %x, output %x, setup %x, front end %x %x, events %x; the development is at entry %d, strip %d for %u us\n", p->next, rd(DRIVE_START), rd(CAPTURE), rd(OUTPUT), rd(SETUP_DONE), rd(FE_REQUEST), rd(FE_STATUS), rd(0xf302042c),
	       developing.lists ? (int)developing.list.next : -1, strips, strip_begun ? now_us() - strip_begun : 0);
}

/*
 * Does a part of the development, 0.1 ms at most, and says what live view must not start now.
 * The correction: in the three developments that were recorded none ran before the first pass over the raw picture was over, and all of them had live view's corrections after it. Before its first one the engine needs the end of back.ops.
 * The converter: it ran beside the strips, but never when one began or ended. It needs 4.5 ms and the shortest strip 41.7 ms. So a strip waits for it, and in the last part of a strip it waits for the end.
 */
#define STRIP_SAFE 36000
static int develop_step(void)
{
	struct player *p = &developing.list;

	if (!developing.lists)
		return 0;
	if (!developing.over && (developing.failed || !developing.what.picture || !player_step(p, 100))) {
		developing.failed |= p->failed ? 2 : 0;
		develop_over();
	}
	if (!developing.fixed && developing.back && (developing.over || p->mark > 10)) {
		if (!developing.fix.list)
			player_begin(&developing.fix, &developing.lists->fix);
		developing.fixed = !player_step(&developing.fix, 100);
	}
	if (developing.over && developing.fixed)
		developing.lists = 0;
	return (developing.fixed ? 0 : NO_CORRECTION) | (strip_begun && now_us() - strip_begun > STRIP_SAFE ? NO_CONVERTER : 0);
}

/* How long the program can sleep: live view and the development need nothing. While the development waits for a unit of the hardware it looks every 0.2 ms. */
static unsigned int photo_free(const struct live *l)
{
	const struct player *p = developing.over ? &developing.fix : &developing.list;
	unsigned int rest = cycle_free(&l->c), due;

	if (!developing.lists || !p->list || p->next >= p->list->count)
		return developing.lists ? 0 : rest;
	due = player_rest(p);
	if (!due && p->list->op[p->next].kind != WAIT && p->list->op[p->next].kind != CLEAR)
		return 0;
	due = due < 200 ? 200 : due;
	return rest < due ? rest : due;
}

/*
 * A development in the middle of live view, for a raw picture that waits (ring.h). None of the registers of a development belongs to live view too, so it finds them as the last one left them.
 * Live view rests until the first pass is over. In the recordings it corrected no picture so long, but took raw ones: with that the gap would be 0.07 s shorter, but its link has a value at each second sync then that was not recorded beside a first pass.
 * The strips have beside them what they have behind a photo. Live view shows its last picture for 0.16 s.
 */
static void develop_between(struct live *l, const struct photo_lists *p, const struct development *d)
{
	live_stop(l);
	develop_set(p, d);
	develop_begin(p, d, 0);
	developing.back = developing.fixed = 1;
	while (!developing.over && developing.list.mark <= 10) {
		develop_step();
		usleep(photo_free(l));
	}
	live_begin(l);
}

/*
 * back.ops waits for a sync, which comes every 20 ms, and then has 15 ms without work. If the last one is younger than that it will do, as in Sony's software, where the readout ended 5 ms after one.
 * It has to be one that begins half 1: live view's first picture begins 80 ms after it, and its pictures begin in half 1. After one of the other half the picture would come no sooner than after the next one.
 */
static void back_synced(struct player *p)
{
	const struct op *op = p->list->op;
	unsigned int begin = now_us(), n = 0, at;

	while (op[n].kind != WAIT)
		n++;
	do {
		at = rd(0xf3c30038);
		if (!(rd(HALF) & 1))
			return;		/* the next one is good, and the list waits for it */
	} while ((ticks() - at) / 2 > 15000 && now_us() - begin < 50000);
	if (op[n].at != 0xf3c30004 || (ticks() - at) / 2 > 15000)
		return;
	for (unsigned int i = 0; i < n; i++)	/* that sync is over */
		if (op[i].kind == 4)
			op_write(p->list, &op[i]);
	p->next = n + 1;
	p->base = at;
	p->from = op[n].us;
}

/* Take a photo while live view rests. A second process keeps the last picture on the screen. Then live view can begin again, also after an error. Returns 0, or which step failed: 1 capture, 2 develop, 4 back.
 * With photo_beside the development may still run then: photo_develops().
 * The development and the way back to live view belong together, so both wait until the photo before has left the place of the picture. */
/* Call this for live_begin() after photo_take_automatic(): live view may go on already. */
static int live_goes_on;
static void live_after_photo(struct live *l)
{
	if (!live_goes_on)
		live_begin(l);
	live_goes_on = 0;
}

#define PICTURE_BEGAN 16300	/* us after a sync: the start of a picture is over (plan in picture.h), and nothing is due for 5 ms */
static int photo_take(struct live *l, const struct photo_lists *p)
{
	static volatile int *busy;
	struct player back;
	struct development what = { .raw = photo_raw, .picture = photo_picture, .white = coming.white, .bends = bend_tables, .last = 1 };
	int child, status, failed, begun = 0, beside = photo_beside && photo_together & TOGETHER_BACK && !strobe_photo.fires;

	if (!busy)
		busy = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	*busy = 1;
	child = l->copy ? -1 : fork();	/* in serve.c nobody sees live view on the screen, and the other cores make the file of the last photo */
	if (!child) {
		use_cores(7);
		while (*busy)
			live_show(l);
		_exit(0);
	}
	request();
	developing.what.last = 0;
	while (photo_develops() && (coming.capture != &p->follow || !strip_begun))	/* only that list was recorded beside a development, and not beside the setup of a strip, which takes 1.6 ms */
		develop_step();
	photo_times.dark = photo_times.light = photo_times.developed = 0;
	failed = !!photo_capture(coming.capture);
	tables_are_in = !failed;
	if (!photo_times.dark)
		photo_times.dark = photo_times.light = now_us();	/* it did not come so far */
	while (photo_develops()) {	/* the photo before */
		develop_step();
		usleep(200);
	}
	while (photo_file.free && !photo_file.free() && now_us() - photo_times.dark < PLACE_WAITS)
		usleep(300);
	what.done = strobe_photo.fires || !photo_file.begin ? 0 : photo_file.done;	/* photo_file.begin() has set it */
	if (photo_file.choose)
		photo_file.choose(&what, failed);
	develop_set(p, &what);
	if (!(photo_together & TOGETHER_BACK)) {
		develop_begin(p, &what, failed);
		begun = 1;
		while (!developing.over)
			develop_step();
	}
	player_begin(&back, &p->back);
	if (photo_together & TOGETHER_SYNC)
		back_synced(&back);
	while (player_step(&back, 100)) {
		if (!begun && back.next > p->develops) {
			develop_begin(p, &what, failed);
			begun = 1;
		}
		develop_step();
	}
	if (play_talks || back.failed)
		player_tell(&back);
	if (!begun)
		develop_begin(p, &what, failed);
	develop_step();		/* without a picture it is over at once, and serve.c waits for the process that hears it */
	developing.back = 1;
	while (!beside && photo_develops())
		develop_step();
	cycle_is_ready = beside && photo_together & TOGETHER_SYNC && !back.failed;
	photo_times.sync = (ticks() - rd(0xf3c30038)) / 2;
	if (cycle_is_ready) {	/* before anything else: a log line more, and live view's first picture begins 40 ms later */
		live_begin(l);
		live_goes_on = 1;
		while (l->c.driven && (ticks() - l->c.sync_at) / 2 < PICTURE_BEGAN)
			live_step(l);
	}
	*busy = 0;
	if (child > 0)
		waitpid(child, &status, 0);
	return failed | (photo_develops() ? 0 : developing.failed & 2) | (back.failed ? 4 : 0);
}

static struct { struct white white; int beyond; } photo_used;	/* what the last photo got, for dng.h: a raw picture has neither in it. beyond: the light that the development adds, in light.h's steps */

/* Set the lists to what the photographer wants, and to the light and the white balance that live view found. */
static void photo_set(struct live *l, const struct photo_lists *p, const struct live_wish *w, struct exif *e)
{
	int off;
	struct exposure x = strobe_photo.fires ? strobe_photo.x : hdr_exposure(live_decide(l, w, &off), stops(l->lens ? l->lens->time_least : PHOTO_LEAST));
	const struct list *capture = &p->capture;
	struct light light = { amount(x.time), amount(x.gain - gain_beyond(x.gain) + 8 * STOP) };
	struct white white = hdr_white(white_warmer(white_wished(w, strobe_photo.fires ? strobe_white(l->meter.white, strobe_photo.off, strobe_photo.share) : l->meter.white), w->warmer));
	struct facts facts = { .iso = ISO(x.gain), .brighter = w->brighter, .flash = strobe_exif(w->flash, strobe_photo.fires), .white_chosen = w->kelvin || w->white_red };

	play_call = shutter_call;
	coming.begin = now_us();
	coming.talks = coming.held = 0;
	if (strobe_photo.fires) {
		off = strobe_photo.off;
		capture = &p->shutter;
	} else if (light.time <= shutter_longest && p->shutter.count && !strobe_photo.electronic && !shutter_set(&shutter, light.time, l->lens && l->lens->able & ABLE_APERTURE ? x.aperture : 4 * STOP)) {
		capture = &p->shutter;
	} else {
		light.time = light.time < PHOTO_LEAST ? PHOTO_LEAST : light.time;
		shutter.next = -1;	/* no talk */
	}
	if (capture == &p->shutter && photo_develops() && !strobe_photo.fires && photo_may_follow())
		capture = &p->follow;
	strip_rests = capture == &p->follow;
	photo_light(capture, light);
	finish_set(hdr_finish(finish_for(w->noise, w->range, x.gain)));
	facts.us = light.time;
	facts.program = w->time_us && (w->aperture || w->iso) ? 1 : w->time_us ? 4 : w->aperture ? 3 : 2;
	facts.metering = w->metering == METER_CENTRE ? 2 : w->metering == METER_SPOT ? 3 : 5;
	if (l->lens && l->lens->able & ABLE_APERTURE)
		facts.aperture = aperture_name(x.aperture);
	if (l->lens && l->lens->state.focal)
		facts.focal = l->lens->state.focal;
	if (l->lens && l->lens->focal_least == 160 && l->lens->focal_most == 500)
		facts.lens = "E PZ 16-50mm F3.5-5.6 OSS";
	exif_make(e, time(0), &facts);
	photo_used.white = white;
	photo_used.beyond = gain_beyond(x.gain);
	photo_white(capture, white);
	photo_place(capture, RAW_OUT, photo_raw);
	photo_white(&p->back, live_gains(l));
	photo_white(&p->fix, live_gains(l));
	photo_back_light(&p->back, LIVE_LINES - l->meter.sensor.time * 3 / 40, SENSOR_GAIN(l->meter.sensor.gain));
	unbend = live_bends(l);
	coming.us = light.time;
	coming.iso = ISO(x.gain);
	coming.off = off;
	coming.white = white;
	coming.capture = capture;
}

static struct { const struct photo_lists *lists; const struct live_wish *wish; struct exif *exif; } stopping;

/*
 * While live view comes to its end: sets the photo up, and lets the talk with the power chip begin. Both only where live view has a few ms of rest.
 * In Sony's software live view stops after the third message, in which the CA asks for the time and the aperture. It needs 3 ms then until it takes them. So the talk begins TALK_FROM us after the sync at which live view stops (cycle_rests), and waits there.
 */
#define TALK_FROM 11500
static void photo_meanwhile(struct live *l)
{
	int quiet = cycle_quiet(&l->c, 3000, HALF_PERIOD) > 5000;

	if (!coming.capture) {
		if (quiet)
			photo_set(l, stopping.lists, stopping.wish, stopping.exif);
	} else if ((coming.capture != &stopping.lists->shutter && coming.capture != &stopping.lists->follow) || strobe_photo.fires || !(photo_together & TOGETHER_TALK)) {
		return;
	} else if (!coming.held) {
		if (quiet) {
			shutter_hold(1);
			coming.held = 1;
		}
	} else if (!coming.talks) {
		if (l->c.half && l->c.synced == 1 && l->c.next == plan_steps[1] - 1 && (ticks() - l->c.sync_at) / 2 >= TALK_FROM && shutter_rested())
			coming.talks = shutter_begin(&shutter) ? -1 : 1;
	} else if (coming.talks > 0 && !(shutter.next == CA_SETTING && shutter.named) && shutter_talk(&shutter) < 0) {
		coming.talks = -1;
	}
}

/* Stops live view for a photo, whose raw picture goes to "raw". photo_take_automatic() has to follow. The capture's list gets that place while live view comes to its end, so it cannot be told later. */
static void photo_stop(struct live *l, const struct photo_lists *p, const struct live_wish *w, struct exif *e, unsigned int raw)
{
	photo_raw = raw;
	stopping.lists = p;
	stopping.wish = w;
	stopping.exif = e;
	live_meanwhile = photo_meanwhile;
	live_stop(l);
	live_meanwhile = 0;
}

static int photo_take_automatic(struct live *l, const struct photo_lists *p, const struct live_wish *w, struct exif *e)
{
	int status;

	live_beside = develop_step;
	if (!coming.capture)
		photo_set(l, p, w, e);
	status = photo_take(l, p);
	coming.capture = 0;
	printf("photo taken in %u ms, %d: %u us of light, ISO %u, %d thirds off, white balance %u %u\n", (now_us() - coming.begin) / 1000, status, coming.us, coming.iso, thirds(coming.off), coming.white.red, coming.white.blue);
	return status;
}
