/*
 * gcc -O2 -Wall -Wno-unused-function -Wno-parentheses -o build/strobe_test mainline/initramfs/strobe_test.c -lm && build/strobe_test 2> /dev/null
 *
 * A test of strobe.h on a PC: everything of a photo with the flash that happens while live view runs. The sync, the sensor and the capture chain are those of frames_sim.h, which ends the test when picture.h does something too late.
 * The power chip is the one of shutter_test.c, on the same clock. In front of the camera there is a scene with a lamp and a subject that the flash lights, and at the end the photo has to be bright enough.
 * The process that works the driver's file runs too, with an ordinary file, to see that it says nothing without the argument "flash=".
 * Not in it: serve.c itself, the driver (tools/front_test.py), and whether the real sensor sees the pre-flash in the picture that flash.h names.
 */
#define rd ca_rd
#define wr ca_wr
#define now_us ca_now_us
#define main shutter_test_main
#include "shutter_test.c"
#undef main
#undef now_us
#undef wr
#undef rd
#define rd sim_rd
#define wr sim_wr
#define now_us sim_now_us
#include "frames_sim.h"
#undef now_us
#undef wr
#undef rd
#include <sys/mman.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

static unsigned int wobble, wobbled, later, pulse_at, pulse_half, pulses_seen, flashed_at, sync_seen;

/* Both pretend machines have the same time. While the talk waits for the CA live view does nothing, and its syncs go on. */
static void together(void)
{
	while (t < clock_us) {
		sim_now_us();
		if (sync_seen != next_sync) {	/* what is written to the sync unit counts from the next sync on */
			sync_seen = next_sync;
			if ((unit[0] & 0x1001) == 0x1001 && unit[1] == 0x7114 && unit[3] > unit[2])
				pulse_at = t + unit[2] * 444 / 1000, pulse_half = *reg(0xf3402028) & 1;
		}
		if (wobble && next_sync - t == 1000 && wobbled != next_sync)
			sync_seen = wobbled = next_sync += wobble;
		if (pulse_at && t >= pulse_at) {
			pulse_at = 0;
			pulses_seen++;
			if (pre_on && !signalled && fault != NO_SIGNAL && t - pre_on <= 300000) {
				signalled = 1;
				fired = fault != NO_FIRE;
				if (fired)
					flashed_at = t + later;
			}
		}
	}
	clock_us = t;
}
static int of_talk(unsigned int a) { return (a >= CA_PORT && a < CA_BUFFER + CA_PIECE) || (a >= PIN_BANK(0) && a < PIN_BANK(0) + 0x4000) || (a >= SIGNAL && a < SIGNAL + 16) || (a >> 4 == 0xf2a3003) || a == 0xf2a300b4; }
static unsigned int rd(unsigned int a)
{
	unsigned int v;

	together();
	v = of_talk(a) ? ca_rd(a) : sim_rd(a);
	clock_us = t > clock_us ? t : clock_us;
	return v;
}
static void wr(unsigned int a, unsigned int v)
{
	together();
	if (of_talk(a))
		ca_wr(a, v);
	else
		sim_wr(a, v);
}
static unsigned int now_us(void) { clock_us++; together(); return clock_us; }

#include "picture.h"
#include "../android/camera/decide.h"
#include "scene.h"

/* What strobe.h uses of liveview.h, photo.h and still.h */
struct live { struct cycle c; unsigned int corrected; const volatile struct live_shared *lens; int aperture, flashes; volatile int *copy; struct { int light, need; struct scene scene; struct white white; struct light sensor; } meter; };
#define PHOTO_LEAST 13760
static struct shutter shutter;
static int shutter_holds, hold_fails;
static void shutter_hold(int on) { clock_us += 1500; shutter_holds = on && !hold_fails; }	/* it waits for the driver's cycle */
static void use_cores(int which) { (void)which; }
static void live_sensor(struct live *l, struct light s)
{
	l->meter.sensor = s;
	l->meter.light = stops(s.time) + stops(s.gain) - 8 * STOP;
	l->c.shutter = LIVE_LINES - s.time * 3 / 40;
	l->c.gain = SENSOR_GAIN(s.gain);
	l->c.light = 1;
}
static struct exposure live_decide(struct live *l, const struct live_wish *w, int *off) { return decide(w, l->meter.need, l->lens, off); }
static unsigned int live_step(struct live *l);
static char work_file[60];
#define STROBE_FILE work_file
#include "strobe.h"

/* The scene: how much light it needs, in stops as light.h counts them, and how bright the flash makes the subject at level 16, f/1 and ISO 100, against BRIGHTNESS. The subject covers the middle, the rest is too far away. */
static int need, near_by, all_near, watches = 1, lens_at = 4 * STOP;
static struct live_shared *shared;
static struct light old[3];	/* what the sensor was told, the newest last. A picture has what was told two pictures before */

static double linear(int s) { return __builtin_exp2((double)s / STOP); }
static unsigned char value_of(double light)
{
	int s = light > 1e-9 ? (int)(__builtin_log2(light) * STOP) : -20 * STOP;
	unsigned int y = 0;

	while (y < 255 && brighter_than_wanted(y * y) < s)
		y++;
	return y;
}

static void picture_make(unsigned int began)
{
	unsigned int *to = (unsigned int *)((char *)shared + LIVE_START + (shared->newest + 1) % LIVE_PICTURES * 640 * 360 * 2);
	double gain = old[0].gain / 256.0;
	int lens = lens_at;

	for (int part = 0; part < STROBE_PARTS; part++) {
		int x = part % 16, y = part / 16, subject = all_near || (x >= 5 && x < 11 && y >= 3);
		unsigned int line = began + (y * 2 + 1) * 20000 / 18;	/* when its middle is read */
		double all = linear(stops(old[0].time) - lens - need) * gain;

		if (subject && flashed_at && flashed_at < line && flashed_at + old[0].time >= line)
			all += linear(near_by - lens + (levels[0] - 16) * STOP / 8) * gain;
		for (int row = 0, value = value_of(all); row < 40; row++)
			for (int col = 0; col < 20; col++)
				to[(y * 40 + row) * 320 + x * 20 + col] = 0x800080 | value << 8 | (unsigned int)value << 24;
	}
	shared->newest++;
	old[0] = old[1];
	old[1] = old[2];
}

static unsigned int live_step(struct live *l)
{
	static unsigned int ready, began;
	unsigned int done, took = 0;

	front_end_event();
	cycle_step(&l->c, 1);
	done = unit_interrupts(&l->c);
	old[2] = l->meter.sensor;
	if (watches && !strobe->busy)	/* the process that watches the driver */
		strobe->at = now_us();
	if (done >> WRITER_DONE & 1) {
		ready = now_us() + 8000;	/* corrected and copied */
		began = next_sync - 20000;
	}
	if (ready && now_us() >= ready) {
		picture_make(began);
		ready = 0;
		took = ++l->corrected;
	}
	return took;
}

static struct live l;
static struct live_wish wish;
static int copies[2];

static void begin(void)
{
	shared = mmap(0, LIVE_START + 640 * 360 * 2 * LIVE_PICTURES, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	strobe = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	shared->able = ABLE_FLASH | ABLE_SHUTTER;
	shared->time_least = SHUTTER_LEAST; shared->time_most = 30000000;
	shared->widest = 400; shared->narrowest = 2200;
	shared->state.focal = 160;
	turn_low = 5, turn_ready = 900;	/* a slow one, so that a message at a bad time disturbs live view */
	port[0] = 0x18000000, port[2] = port[3] = 0x7f000000;
	pin_out[5] = CA_SELECT;
	levels[0] = levels[1] = ~0u;
	flash = 1;
	l.lens = shared;
	l.copy = copies;
	l.aperture = 4 * STOP;
	l.meter.need = need;
	l.meter.white = (struct white){ 500, 650 };
	cycle_begin(&l.c);
	live_sensor(&l, live_split(need + l.aperture));
	old[0] = old[1] = old[2] = l.meter.sensor;
	while (l.corrected < 20)
		live_step(&l);
	strobe->allowed = STROBE_ON;
	strobe->up = strobe->charges = 1;
	strobe->good = 5;
	strobe->at = strobe->since = now_us();
}

static int watched(void)
{
	return strobe_before(&l, &wish, shared);
}

static int photo_ends(void)
{
	int r;

	talk = shutter.time;
	asks_now = asks_of(talk);
	memset(&l.c, 0, sizeof(l.c));	/* live view has stopped */
	r = shutter_begin(&shutter) || talks(&shutter) || shutter_light(&shutter) || shutter_dark(&shutter) || shutter_read(&shutter) || reads(&shutter, 67000) || shutter_end(&shutter);
	return r;
}

/* Each case in a process of its own. Its result: 0 good */
static int try(int (*what)(int), int with, const char *name)
{
	int status, child;

	fflush(stdout);
	child = fork();
	if (!child) {
		status = what(with);
		fflush(stdout);
		_exit(status);
	}
	waitpid(child, &status, 0);
	if (status)
		(printf)("BAD: %s %d (%x)\n", name, with, status);
	return !!status;
}

static const struct { int need, near_by, all, mode, brighter, more, level, tolerance; const char *name; } scenes[] = {
	/* need: light.h, 13.3 stops: 1/100 s at ISO 100 and f/1 is right. near_by: stops at level 16, f/1, ISO 100. Sony names no strength for a level. If its strongest light, guide number 4, were four stops above 16, then 0 would be a subject at 1 m, 3 at 35 cm, and -4 at 4 m */
	{ 20 * STOP, 0, 1, FLASH_ALWAYS, 0, 0, -1, STOP / 3, "a dark room, a wall" },
	{ 20 * STOP, 0, 0, FLASH_ALWAYS, 0, 0, -1, STOP / 3, "a dark room, a face" },
	{ 20 * STOP, -4 * STOP, 0, FLASH_IF_DARK, 0, 0, -1, STOP / 3, "further away" },
	{ 20 * STOP, 7 * STOP / 2, 0, FLASH_ALWAYS, 0, 0, -1, STOP / 3, "very near" },
	{ 17 * STOP, 0, 1, FLASH_ALWAYS, 0, 0, -1, STOP / 3, "a room with lamps" },
	{ 20 * STOP, 0, 1, FLASH_SLOW, 0, 0, -1, STOP / 3, "slow" },
	{ 20 * STOP, 0, 1, FLASH_ALWAYS, 0, 3, -1, STOP / 3, "the flash one stop more" },
	{ 20 * STOP, 0, 1, FLASH_ALWAYS, 0, -3, -1, STOP / 3, "the flash one stop less" },
	{ 20 * STOP, 0, 1, FLASH_ALWAYS, 3, 0, -1, STOP / 3, "all one stop more" },
	{ 13 * STOP, 1 * STOP, 1, FLASH_ALWAYS, 0, 0, -1, STOP / 3, "a bright room" },
	{ 9 * STOP, 1 * STOP, 1, FLASH_ALWAYS, 0, 0, -1, STOP / 3, "outside in the shade" },
	{ 5 * STOP, 3 * STOP, 1, FLASH_ALWAYS, 0, 0, -1, STOP / 3, "outside in the sun" },
	{ 5 * STOP, 3 * STOP, 1, FLASH_ALWAYS, 3, 0, -1, STOP / 3, "the sun, one stop more" },
	{ 20 * STOP, -12 * STOP, 1, FLASH_ALWAYS, 0, 0, 74, 0, "much too far" },
};
enum { SCENES = sizeof(scenes) / sizeof(*scenes) };

static int scene_try(int n)
{
	struct exposure x;
	double all, want;
	int off, share, iso, bad, r;
	unsigned int first;

	need = scenes[n].need, near_by = scenes[n].near_by, all_near = scenes[n].all;
	wish = (struct live_wish){ .flash = scenes[n].mode, .brighter = scenes[n].brighter, .flash_more = scenes[n].more };
	begin();
	strobe_plan(&l, &wish, shared);
	if (!strobe_photo.planned)
		return (printf)("no flash is planned\n"), 1;
	x = strobe_photo.x;
	l.aperture = lens_at = x.aperture;	/* aperture_wait() in serve.c */
	for (unsigned int n = l.corrected; l.corrected - n < 5;)
		live_step(&l);
	first = clock_us;
	r = watched();
	if (!r || strobe->broken || !strobe_photo.fires || !fired || missed || pulses_seen != 1 || pulse_half != 0)
		return (printf)("%s: result %d, broken %d, fired %d, missed %d, %u signals in half %u\n", scenes[n].name, r, strobe->broken, fired, missed, pulses_seen, pulse_half), 1;
	first = clock_us - first;
	if (l.c.late || l.c.jammed || jammed)
		return (printf)("live view was disturbed: %u late, %u jammed\n", l.c.late, l.c.jammed), 1;
	x = strobe_photo.x;	/* the ISO may be lower now */
	off = strobe_photo.off, share = strobe_photo.share, iso = ISO(x.gain);
	r = photo_ends();
	all = linear(x.time + x.gain - x.aperture - need) + linear(near_by + (int)(levels[1] - 16) * STOP / 8 + x.gain - x.aperture);
	want = linear(scenes[n].brighter * THIRD);
	if (scenes[n].more)	/* only the part of the flash changes */
		want = linear(off) + linear(share);
	r |= wrong || step != LAST || shutter.high || longest[S2REQ] > 1000000 || levels[0] != LEVEL_SONY || levels[1] > 128;
	bad = scenes[n].level >= 0 ? (int)levels[1] != scenes[n].level : __builtin_fabs(__builtin_log2(all / want)) * STOP > scenes[n].tolerance;
	(printf)("%-24s 1/%u s ISO %d f/%u, level %3u, %+.2f stops off, before the photo %u ms, S2REQ high %u ms%s\n", scenes[n].name, 1000000 / amount(x.time), iso, aperture_name(x.aperture) / 100, levels[1], __builtin_log2(all / want), first / 1000, longest[S2REQ] / 1000, r ? " WRONG" : bad ? " BADLY LIT" : "");
	return r || bad;
}

static void dark_wall(void)
{
	need = 20 * STOP, near_by = 0, all_near = 1;
	wish = (struct live_wish){ .flash = FLASH_ALWAYS };
	begin();
	strobe_plan(&l, &wish, shared);
}

/* Something is missing before the talk: not one message, not one signal */
static int missing_try(int n)
{
	int r;

	dark_wall();
	switch (n) {
	case 0: strobe->up = 0; break;
	case 1: strobe->good = 1; break;
	case 2: strobe->charges = 0; break;
	case 3: strobe->since = now_us() - 4100000; break;
	case 4: strobe->broken = 1; break;
	case 5: hold_fails = 1; break;
	case 6: fault = IN_A_PHOTO; break;
	case 7: strobe_photo.x.time = stops(FLASH_LEAST) - 30; break;
	case 8: watches = 0; break;	/* the process that watches the driver has ended */
	case 9: wobble = 80; break;	/* frames of another length: the place of the signal would be wrong */
	}
	r = watched();
	return r || strobe_photo.fires || longest[S2REQ] || raised[S2REQ] || step || pulses_seen || (strobe->broken && n != 4);
}

/* The CA stops or says something wrong at each of the first messages. Pins low, no flash, and no talk any more if it had begun. */
static int early_try(int n)
{
	int k = n % 10, r;

	dark_wall();
	fault = n < 10 ? k : n < 20 ? OTHER + k : n == 20 ? REFUSES : n == 21 ? PORT_STAYS : PORT_ERROR;
	r = watched();
	return r || strobe_photo.fires || fired || is_high(S2REQ) || is_high(READY) || is_high(READS) || longest[S2REQ] > 1000000 || !strobe_photo.electronic || strobe->broken != (n < 20 && k > 0);
}

/* No signal, or no light: the talk goes on to its end */
static int late_try(int n)
{
	int r;

	dark_wall();
	fault = n ? NO_SIGNAL : NO_FIRE;
	r = watched();
	if (!r || strobe->broken != n || (n && shutter.level))
		return (printf)("result %d, broken %d, level %u\n", r, strobe->broken, shutter.level), 1;
	r = photo_ends();
	return r || wrong || step != LAST || shutter.high || longest[S2REQ] > 1000000 || strobe_after(&l, 0) != n || strobe_photo.fires;
}

/* The picture with the pre-flash is not the one that flash.h names, but one or two later */
static int later_try(int n)
{
	dark_wall();
	later = 40000 * n;
	return !watched() || strobe->broken || shutter.level != 24;
}

static int low_try(int n)
{
	(void)n;
	dark_wall();
	strobe->allowed = STROBE_LOW;
	return !watched() || photo_ends() || levels[1] || !fired;
}

static int signals_try(int n)
{
	(void)n;
	dark_wall();
	quiet = 0;
	strobe_try(&l, shared);
	for (unsigned int from = now_us(); now_us() - from < 40000;)	/* the last signal comes at the end of its frame */
		live_step(&l);
	return pulses_seen != 100 || signalled || longest[S2REQ] || l.c.late || l.c.jammed || jammed;
}

static int plan_bad(void)
{
	static const struct { unsigned int mode, allowed, up, range, time, iso; int need, backlit, planned; } cases[] = {
		{ FLASH_ALWAYS, STROBE_ON, 1, 0, 0, 0, 13 * STOP, 0, 1 }, { FLASH_NEVER, STROBE_ON, 1, 0, 0, 0, 20 * STOP, 9, 0 }, { FLASH_IF_DARK, STROBE_ON, 1, 0, 0, 0, 13 * STOP, 0, 0 },
		{ FLASH_IF_DARK, STROBE_ON, 1, 0, 0, 0, 22 * STOP, 0, 1 }, { FLASH_IF_DARK, STROBE_ON, 1, 0, 0, 0, 13 * STOP, 5, 1 }, { FLASH_ALWAYS, STROBE_SIGNAL, 1, 0, 0, 0, 20 * STOP, 0, 0 },
		{ FLASH_ALWAYS, STROBE_OFF, 1, 0, 0, 0, 20 * STOP, 0, 0 }, { FLASH_ALWAYS, STROBE_ON, 0, 0, 0, 0, 20 * STOP, 0, 0 }, { FLASH_ALWAYS, STROBE_ON, 1, RANGE_HDR, 0, 0, 20 * STOP, 0, 0 },
		{ FLASH_ALWAYS, STROBE_ON, 1, 0, 1000, 400, 20 * STOP, 0, 1 }, { FLASH_SLOW, STROBE_ON, 1, 0, 0, 0, 20 * STOP, 0, 1 },
	};
	static struct strobe is;
	static struct live_shared s = { .time_least = SHUTTER_LEAST, .time_most = 30000000, .widest = 350, .narrowest = 2200, .state.focal = 160 };
	static struct live v;
	int bad = 0;

	strobe = &is;
	v.lens = &s;
	for (unsigned int i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		struct live_wish w = { .flash = cases[i].mode, .range = cases[i].range, .time_us = cases[i].time, .iso = cases[i].iso };
		unsigned int us;

		is = (struct strobe){ .allowed = cases[i].allowed, .up = cases[i].up };
		v.meter.need = cases[i].need;
		v.meter.scene.backlit = cases[i].backlit;
		strobe_plan(&v, &w, &s);
		us = amount(strobe_photo.x.time);
		if (strobe_photo.planned != cases[i].planned || (cases[i].planned && (us < FLASH_LEAST || (cases[i].mode != FLASH_SLOW && us > STROBE_STEADY + 20))))
			(printf)("plan %u: planned %d, %u us\n", i, strobe_photo.planned, us), bad++;
	}
	for (int n = 12 * STOP; n < 26 * STOP; n += 11)	/* never less time than the shutter needs, whatever the light */
		for (unsigned int time = 0; time < 20000; time = time ? time * 2 : 300) {
			struct live_wish w = { .flash = FLASH_ALWAYS, .time_us = time };

			is = (struct strobe){ .allowed = STROBE_ON, .up = 1 };
			v.meter.need = n;
			strobe_plan(&v, &w, &s);
			bad += shutter_set(&shutter, amount(strobe_photo.x.time), strobe_photo.x.aperture) || shutter_flash(&shutter, LEVEL_SONY) || strobe_photo.x.time < stops(FLASH_LEAST);
		}
	for (int seen = -30 * STOP; seen < 8 * STOP; seen += 37)
		for (int share = -9 * STOP; share < 9 * STOP; share += 41)
			bad += strobe_level(26, seen, share, 8 * STOP, -3 * STOP) > 128 || strobe_level(26, seen, share, -8 * STOP, 10 * STOP) > 128;
	bad += strobe_level(26, 0, 0, 0, 0) != 26 || strobe_level(26, -STOP, 0, 0, 0) != 34 || strobe_level(26, 0, 0, STOP, 0) != 18 || strobe_level(26, 0, 0, 0, STOP) != 34 || strobe_level(26, 0, -STOP, 0, 0) != 18;
	bad += strobe_exif(FLASH_NEVER, 0) != 16 || strobe_exif(FLASH_IF_DARK, 0) != 24 || strobe_exif(FLASH_IF_DARK, 1) != 25 || strobe_exif(FLASH_ALWAYS, 1) != 9 || strobe_exif(FLASH_SLOW, 0) != 8;
	strobe_photo = (struct strobe_photo){ 0 };
	return bad;
}

/* The windows for charging, with a pretend driver: its text, its 5 s, and a CA that needs CHARGE us */
static int window_bad(void)
{
	static struct strobe is;
	struct strobe_window w = { 0 };
	struct strobe_state s = { .sends = 1, .up = 1 };
	unsigned int longest_on = 0, on = 0, now = 0, two = 0, bad = 0;
	int full_at = -1;

	strobe = &is;
	is.allowed = STROBE_CHARGE;
	bad += strobe_read("sends 2 up 1 charger 1 ready 0 error 1 02 00000000 10 00000000\n", &s) || s.sends != 2 || s.up != 1 || s.charger != 1 || s.ready != 0 || s.error != 1;
	bad += !strobe_read("sends 9 up 1 charger 1 ready 1 error 0", &s) || !strobe_read("", &s) || !strobe_read("sends 1 up 1", &s);
	s = (struct strobe_state){ .sends = 1, .up = 1 };
	for (now = 1000; now < 20000000; now += 25000) {	/* the focus is asked for at 1 s, a photo at 8 s that is taken at 9 s */
		unsigned int focus = now > 1000000, again = now > 9000000;
		int photo = now > 8000000 && now < 9000000, wants = strobe_wants(&w, &s, 1, FLASH_ALWAYS, focus, again, photo, now);

		on = wants == 2 ? on + 25000 : 0;
		two += wants == 2;
		longest_on = on > longest_on ? on : longest_on;
		if (again && full_at < 0)
			s.charger = 2, s.ready = 0, full_at = now + 600000;
		s.sends = wants;
		if (wants == 2 && (full_at < 0 || (int)now > full_at))
			s.charger = 1, s.ready = 1;
		strobe_seen(&w, &s);
		if ((now < 1000000 || (now > 4000000 && now < 7900000) || now > 11000000) && wants == 2)
			bad++;
		if (photo && now > 8200000 && is.good < 2)
			bad++;
	}
	bad += !two || longest_on > 5000000 || strobe_wants(&w, &s, 1, FLASH_NEVER, 9, 1, 1, now) != 0;
	s.up = 0;
	bad += strobe_wants(&w, &s, 1, FLASH_ALWAYS, 10, 1, 1, now) != 1;	/* pushed down */
	s.up = 1, s.error = 1;
	strobe_seen(&w, &s);
	bad += !is.broken || strobe_wants(&w, &s, 1, FLASH_ALWAYS, 11, 1, 1, now) != 1;	/* after an error never again */
	return bad;
}

/* When may the driver say that the flash is up? Only with the argument, and only while live view runs and the lens has power. */
static int quiet_bad(void)
{
	static struct strobe is;
	struct strobe_calm c = { 0 };
	struct strobe_window w;
	struct strobe_state s = { .sends = 1, .up = 1 };
	unsigned int bad = 0, now = 5000000, picture = 7;
	int off;

	strobe = &is;
	for (int i = 0; i < 100; i++, now += 40000)	/* pictures come, one a time */
		bad += strobe_may(&c, ++picture, 1, 20000, now) != (i >= STROBE_CALM - 1);
	bad += !strobe_may(&c, picture, 1, 20000, now + 100000);
	bad += strobe_may(&c, picture, 1, 20000, now + 300000);	/* live view stands still */
	for (int i = 0; i < 100; i++, now += 40000)
		bad += strobe_may(&c, ++picture, i != 50, 20000, now) != (i >= STROBE_CALM - 1 && (i < 50 || i > 50 + STROBE_CALM - 1));	/* a moment without the lens */
	bad += strobe_may(&c, ++picture, 1, 100001, now) || strobe_may(&c, ++picture, 1, 20000, now);	/* and one without a sync */
	for (int allowed = STROBE_OFF; allowed <= STROBE_ON; allowed++)
		for (int i = 0; i < 4 * 2 * 2 * 2 * 2; i++) {
			unsigned int mode = i & 3, seen = 0;
			int may = i >> 2 & 1, photo = i >> 3 & 1, focus = i >> 4 & 1, again = i >> 5 & 1;

			is = (struct strobe){ .allowed = allowed, .up = 1 };
			w = (struct strobe_window){ 0 };
			for (now = 1000; now < 3000000; now += 25000)
				seen |= 1u << strobe_wants(&w, &s, may, mode, focus, again, photo, now);
			if (!allowed || !may || !mode)
				bad += seen != 1;
			else
				bad += !(seen & 6) || seen & 1 || (allowed == STROBE_UP && seen != 2) || (allowed > STROBE_UP && (photo || focus || again) && !(seen & 4));
		}
	for (int i = 0; i < 4 * STROBE_LOW; i++) {	/* and the talk about a photo, which says it too */
		static struct live v;
		struct live_wish wants = { .flash = i & 3 };

		is = (struct strobe){ .allowed = i >> 2, .up = 1, .charges = 1, .good = 0 };
		v.meter.need = 8 * STOP;
		v.lens = shared;
		strobe_plan(&v, &wants, shared);
		bad += strobe_photo.planned || strobe_awaited(&v, &wants, shared, 0) || strobe_would(&v, &wants, live_decide(&v, &wants, &off));
	}
	return bad;
}

/* The process itself, for one second. Returns the last thing that it wrote into the file, or the end of the driver's answer if it was nothing. */
static int work_writes(int allowed, int pictures)
{
	static const char answer[] = "sends 0 up 1 charger 0 ready 1 error 0 02 00000000 10 00000000\n";
	int fd = open(STROBE_FILE, O_RDWR | O_CREAT | O_TRUNC, 0644), child, status;
	char got = 0;

	if (fd < 0 || write(fd, answer, sizeof(answer) - 1) < 0)
		return -1;
	memset((void *)strobe, 0, sizeof(*strobe));
	strobe->allowed = allowed;
	shared->able |= ABLE_APERTURE | ABLE_FOCUS;
	shared->wish.flash = FLASH_ALWAYS;
	shared->photo_taken = 0;
	shared->photo_wanted = 1;
	shared->photo[1].flash = FLASH_ALWAYS;
	child = fork();
	if (!child)
		strobe_work(shared);
	for (int i = 0; i < 50; i++, usleep(26000)) {
		shared->newest += pictures;
		shared->wish.focus_start = i / 10;
	}
	kill(child, SIGKILL);
	waitpid(child, &status, 0);
	pread(fd, &got, 1, lseek(fd, 0, SEEK_END) - 1);	/* it reads the whole answer first, so its orders come behind that */
	close(fd);
	unlink(STROBE_FILE);
	return got;
}
static int work_bad(void)
{
	begin();
	snprintf(work_file, sizeof(work_file), "build/strobe_test.%d", getpid());
	return (work_writes(STROBE_OFF, 1) != '\n') + (work_writes(STROBE_ON, 0) != '\n') + (work_writes(STROBE_UP, 1) != '1') + (work_writes(STROBE_CHARGE, 1) != '2');
}

int main(void)
{
	int bad = 0;

	quiet = 1;
	if (plan_bad())
		(printf)("BAD: what is planned\n"), bad++;
	if (window_bad())
		(printf)("BAD: the windows for charging\n"), bad++;
	{
		int child = fork(), status = 1;	/* it begins a live view of its own */

		if (!child) {
			begin();
			_exit((quiet_bad() ? 1 : 0) | (work_bad() ? 2 : 0));
		}
		waitpid(child, &status, 0);
		if (status)
			(printf)("BAD: says that the flash is up when it must not, or does not when it may (%x)\n", status), bad++;
	}
	for (int i = 0; i < SCENES; i++)
		bad += try(scene_try, i, "scene");
	for (int i = 0; i < 10; i++)
		bad += try(missing_try, i, "missing");
	for (int i = 0; i < 23; i++)
		if (i % 10 < 5 || i >= 20)
			bad += try(early_try, i, "early fault");
	for (int i = 0; i < 2; i++)
		bad += try(late_try, i, "late fault");
	for (int i = 1; i < 3; i++)
		bad += try(later_try, i, "seen later");
	bad += try(low_try, 0, "flash=low");
	bad += try(signals_try, 0, "flash=signal");
	(printf)(bad ? "%d bad\n" : "photos with the flash in live view: good\n", bad);
	return !!bad;
}
