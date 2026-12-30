#pragma once
/* A full-size photo in the middle of live view: which lists of register writes it needs, and the order of the steps. */
#include "liveview.h"
#include "still.h"
#include "shutter.h"

struct photo_lists { struct list capture, shutter, develop, back; };	/* shutter: capture with the mechanical shutter. Without that file there are no times below PHOTO_LEAST */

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

	p->capture = list_from(dir, "capture.ops");
	snprintf(path, sizeof(path), "%s/shutter.ops", dir);
	if (!access(path, 0))
		p->shutter = list_load(path);
	p->develop = list_from(dir, "develop.ops");
	p->back = list_from(dir, "back.ops");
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

/* The marks in shutter.ops */
static int shutter_call(unsigned int what)
{
	static int (*const calls[])(struct shutter *) = { shutter_begin, shutter_light, shutter_read, shutter_end };
	unsigned int begin = now_us();

	if (what == CALLS && !strobe_photo.fires) {	/* with the flash the talk has begun already */
		shutter_hold(1);
		while (!shutter_rested() && now_us() - begin < 50000)
			;
	}
	return what - CALLS >= 4 || calls[what - CALLS](&shutter);
}

/* serve.c: starts the process that makes the file, before the photo and not after it, because the units need another 75 ms after the development until live view can go on. That process sleeps until "done" is not 0:
 * 1 if the picture is there, 2 if there is none. Not with the flash: the power chip waits for the photo already, and only strobe_after() knows whether it is good. */
static struct { void (*begin)(void); volatile int *done; } photo_file;

/* Take a photo and develop it, while live view rests. capture: one of the two lists for that. A second process keeps the last picture on the screen. Then live view can begin again, also after an error. Returns 0, or which step failed: 1 capture, 2 develop, 4 back. */
static int photo_take(struct live *l, const struct photo_lists *p, const struct list *capture)
{
	static volatile int *busy;
	int child, status, failed;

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
	failed = play(capture) ? 1 : play(&p->develop) ? 2 : 0;
	if (photo_file.begin && !strobe_photo.fires) {
		__sync_synchronize();
		*photo_file.done = failed ? 2 : 1;
		wake(photo_file.done);
	}
	if (play(&p->back))
		failed |= 4;
	*busy = 0;
	if (child > 0)
		waitpid(child, &status, 0);
	return failed;
}

static struct { struct white white; int beyond; } photo_used;	/* what the last photo got, for dng.h: a raw picture has neither in it. beyond: the light that the development adds, in light.h's steps */

/* Set the lists to what the photographer wants, and to the light and the white balance that live view found, then take the photo. */
static int photo_take_automatic(struct live *l, const struct photo_lists *p, const struct live_wish *w, struct exif *e)
{
	int off, status;
	struct exposure x = strobe_photo.fires ? strobe_photo.x : hdr_exposure(live_decide(l, w, &off), stops(l->lens ? l->lens->time_least : PHOTO_LEAST));
	const struct list *capture = &p->capture;
	struct light light = { amount(x.time), amount(x.gain - gain_beyond(x.gain) + 8 * STOP) };
	struct white white = hdr_white(white_warmer(white_wished(w, strobe_photo.fires ? strobe_white(l->meter.white, strobe_photo.off, strobe_photo.share) : l->meter.white), w->warmer));
	struct facts facts = { .iso = ISO(x.gain), .brighter = w->brighter, .flash = strobe_exif(w->flash, strobe_photo.fires), .white_chosen = w->kelvin || w->white_red };
	unsigned int begin = now_us();

	if (strobe_photo.fires) {
		off = strobe_photo.off;
		capture = &p->shutter;
		play_call = shutter_call;
	} else if (light.time <= shutter_longest && p->shutter.count && !strobe_photo.electronic && !shutter_set(&shutter, light.time, l->lens && l->lens->able & ABLE_APERTURE ? x.aperture : 4 * STOP)) {
		capture = &p->shutter;
		play_call = shutter_call;
	} else if (light.time < PHOTO_LEAST) {
		light.time = PHOTO_LEAST;
	}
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
	photo_white(&p->develop, white);
	photo_white(&p->back, live_gains(l));
	photo_bend(&p->develop);
	unbend = live_bends(l);
	if (photo_file.begin && !strobe_photo.fires)
		photo_file.begin();
	status = photo_take(l, p, capture);
	printf("photo taken in %u ms, %d: %u us of light, ISO %u, %d thirds off, white balance %u %u\n", (now_us() - begin) / 1000, status, light.time, ISO(x.gain), thirds(off), white.red, white.blue);
	return status;
}
