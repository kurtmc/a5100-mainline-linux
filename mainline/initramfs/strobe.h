#pragma once
/*
 * Photos with the built-in flash, for serve.c. It is off until serve gets an argument: strobe_argument(). flash.h says what the power chip (CA) does by itself, shutter.h has the talk about a photo.
 *
 * A process of its own (strobe_work) looks after the driver's file "flash": it lets the CA charge when the focus is asked for and around a photo, and it knows whether the flash is ready.
 * A photo with the flash then goes like this, all of it while live view runs (strobe_before):
 *	live view gets 20 ms of light for each line, and two stops less than before, so that the light of the pre-flash has room
 *	one picture without the pre-flash
 *	the talk up to the point where the CA waits for the signal, the signal, the pre-flash
 *	the brightest of the next pictures. What it has more than the one before is the light of the pre-flash, and from that follows how strong the flash has to be
 *	then the photo with the mechanical shutter. The CA fires the flash when the shutter is open.
 * If anything is missing before the talk, there is no talk, and the photo is taken without the flash. From the first message on it goes on to the end, also when no pre-flash is seen.
 * An error of the CA stays until the camera is switched off, and then its shutter does not work either. So after one all photos are taken with the electronic curtains.
 *
 * The includer has the live view of liveview.h.
 */
#include "flash.h"

#ifndef STROBE_FILE
#define STROBE_FILE	"/sys/bus/platform/devices/f2405600.front/flash"	/* drivers/front-cxd90014.c */
#endif

enum { STROBE_OFF, STROBE_UP, STROBE_CHARGE, STROBE_SIGNAL, STROBE_LOW, STROBE_ON };	/* UP: only the messages that the flash is up, it never charges. CHARGE: only what the driver does. SIGNAL: that, and 100 signals for the pre-flash without a talk, to see whether live view stays as it is. LOW: photos, but the flash is as weak as it can be */
static int strobe_argument(const char *a)
{
	static const char *const names[] = { "flash=off", "flash=up", "flash=charge", "flash=signal", "flash=low", "flash=on" };

	for (unsigned int i = 0; i < sizeof(names) / sizeof(*names); i++)
		if (!strcmp(a, names[i]))
			return i;
	return -1;
}

/* What both processes know. serve writes the upper part. */
static volatile struct strobe {
	int allowed;			/* STROBE_ */
	int busy;			/* a photo needs the port, the driver says nothing new */
	unsigned int again;		/* one more: the flash has fired, charge it */
	int broken;			/* the CA had an error. Either process may find out */
	unsigned int good;		/* so many answers in a row said: up, full, ready, no error */
	unsigned int at;		/* when the last of them came, now_us() */
	unsigned int since;		/* when the driver got the order to let the CA charge. It counts its 5 s from then on */
	int up, charges;		/* charges: it has the permission */
} *strobe;

struct strobe_state { unsigned int sends, up, charger, ready, error; };

/* The driver's words: "sends 2 up 1 charger 1 ready 1 error 0 02 00000000 10 00000000" */
static int strobe_read(const char *text, struct strobe_state *to)
{
	static const char *const names[] = { "sends ", " up ", " charger ", " ready ", " error " };

	for (unsigned int i = 0; i < 5; i++) {
		unsigned int n = strlen(names[i]);

		if (strncmp(text, names[i], n) || text[n] < '0' || text[n] > '3')
			return -1;
		((unsigned int *)to)[i] = text[n] - '0';
		text += n + 1;
	}
	return 0;
}

#define STROBE_WINDOW	2500000		/* us. How long the permission stays without a photo. Sony's longest was 2.48 s, and the driver ends it after 5 s */

/*
 * May the driver say that the flash is up? Sony's software was only ever seen to do it in live view and right after a photo, with power for the lens, and when we did it without live view the whole camera froze, for a reason that nobody knows yet (30 Dec 2026).
 * So live view has to run for a second without a break, with the sensor's syncs, and a lens has to answer. As soon as one of these ends, the answer is no.
 */
#define STROBE_CALM	25	/* pictures, 25 a second */
struct strobe_calm { unsigned int picture, at, count; };
static int strobe_may(struct strobe_calm *c, unsigned int newest, int lens, unsigned int since_sync, unsigned int now)
{
	if (newest != c->picture) {
		c->picture = newest;
		c->at = now;
		c->count += c->count < STROBE_CALM;
	}
	if (!lens || since_sync > 100000 || now - c->at > 200000)
		c->count = 0;
	return c->count == STROBE_CALM;
}

/* What the driver shall do: 0, 1 or 2 as in its file. Without the argument "flash=" that is always 0, whatever the app wishes. A window begins when the focus is asked for (the shutter button is half pressed), when a photo waits, and after a photo with the flash. It ends when the flash is full and nobody waits for it. */
struct strobe_window { unsigned int focus, again, told, since; int began, full; };
static int strobe_wants(struct strobe_window *w, const struct strobe_state *is, int may, unsigned int mode, unsigned int focus, unsigned int again, int photo, unsigned int now)
{
	int asked = focus != w->focus || photo;

	if (strobe->allowed < STROBE_UP || !may) {	/* what is asked for now counts later */
		w->began = w->full = 0;
		return 0;
	}
	if (mode == FLASH_NEVER || strobe->broken) {
		w->began = 0;
		w->focus = focus;
		w->again = again;
		return mode != FLASH_NEVER;
	}
	if (again != w->again)
		w->began = w->full = 0;	/* a new window, for the time after the photo */
	if (!w->began && is->up && (asked || again != w->again)) {
		w->began = 1;
		w->full = 0;
		w->told = again != w->again;	/* this one ends as soon as the flash is full */
		w->since = now;
	}
	w->focus = focus;
	if (is->up)
		w->again = again;
	if (w->began && !photo && ((w->full >= 3 && w->told) || now - w->since > STROBE_WINDOW))
		w->began = 0;
	if (w->began && (!is->up || now - w->since > 5000000))	/* the driver has ended it already */
		w->began = 0;
	return w->began && strobe->allowed >= STROBE_CHARGE ? 2 : 1;
}

/* One answer of the driver */
static void strobe_seen(struct strobe_window *w, const struct strobe_state *is)
{
	int good = is->sends == 2 && is->up && is->charger == FLASH_FULL && is->ready && !is->error;

	w->full = good ? w->full + 1 : 0;
	strobe->good = good ? strobe->good + 1 : 0;
	strobe->at = now_us();
	strobe->up = is->up;
	strobe->charges = is->sends == 2;
	if (is->error)
		strobe->broken = 1;
}

/* After an error of the CA: say it once, and nothing that needs the CA is possible any more. The lens's process writes "able", too, so it is done again and again. */
static void strobe_give_up(volatile struct live_shared *s)
{
	static int said;

	if (!strobe->broken)
		return;
	if (!said++)
		printf("THE POWER CHIP HAS AN ERROR. No photos with the flash and no mechanical shutter until the camera is switched off and on\n");
	if (s->able & (ABLE_FLASH | ABLE_SHUTTER))
		s->able &= ~(ABLE_FLASH | ABLE_SHUTTER);
	s->time_least = PHOTO_LEAST;
}

static void strobe_work(volatile struct live_shared *s)
{
	static struct strobe_window window;
	static struct strobe_state is;
	static struct strobe_calm calm;
	int fd = open(STROBE_FILE, O_RDWR), wrote = 0, charged = 0;
	unsigned int again = 0;
	char text[100] = { 0 };

	use_cores(7);
	if (fd < 0) {
		printf("flash: the driver of the buttons is not there, or it is too old\n");
		s->able &= ~ABLE_FLASH;
		exit(0);
	}
	window.focus = s->wish.focus_start;
	for (;; usleep(25000)) {	/* the CA has a new answer every 20 ms */
		int may = strobe_may(&calm, s->newest, s->able & (ABLE_APERTURE | ABLE_FOCUS), (ticks() - rd(0xf3c30038)) / 2, now_us()), wants, n;

		if (strobe->busy) {	/* the driver is silent, and after the photo it begins with 0. Say everything again then */
			wrote = -1;
			continue;
		}
		wants = strobe_wants(&window, &is, may, s->wish.flash, s->wish.focus_start, strobe->again, s->photo_wanted != s->photo_taken && s->photo[s->photo_wanted % LIVE_PHOTOS].flash, now_us());
		if (wants != wrote && write(fd, &"012"[wants], 1) == 1) {	/* it may refuse for a moment */
			wrote = wants;
			if (wants == 2)
				strobe->since = now_us();
		}
		lseek(fd, 0, SEEK_SET);
		n = read(fd, text, sizeof(text) - 1);
		if (n <= 0 || strobe_read(text, &is)) {
			strobe->good = 0;
			continue;
		}
		strobe_seen(&window, &is);
		if (is.up && (int)is.sends < wrote)
			wrote = is.sends;	/* it ended the window by itself, or there was a photo without the flash */
		if (strobe->again != again || !is.up)
			charged = 0;
		again = strobe->again;
		charged |= strobe->good > 1;
		s->state.flash_ready = !is.up || strobe->broken ? FLASH_IS_DOWN : charged ? FLASH_IS_READY : FLASH_IS_EMPTY;
		strobe_give_up(s);
	}
}

/* Is this a photo with the flash? In the dark: without it the photo would get more than ISO 800 at 1/60 s, or a longer time. Against the light: the middle is much darker than a bright rest. */
#define STROBE_STEADY	16667	/* us */
static int strobe_asked(const struct live_wish *w, struct exposure without, int backlit)
{
	if (w->flash != FLASH_IF_DARK)
		return w->flash != FLASH_NEVER;
	return without.time + without.gain > stops(STROBE_STEADY) + 3 * STOP || backlit >= 4;
}

/* The exposure of a photo with the flash. The time is as long as the shutter is fully open at least, 1/160 s, and 1/60 s at most if the camera chooses it. With Slow Sync. it chooses as without the flash. */
static struct exposure strobe_exposure(const struct live_wish *wish, int need, const volatile struct live_shared *s, int *off)
{
	static struct live_shared as;	/* decide() looks at these only */
	struct live_wish w = *wish;
	struct exposure x;

	as.time_least = FLASH_LEAST;
	as.time_most = s->time_most;
	as.widest = s->widest;
	as.narrowest = s->narrowest;
	as.state.focal = s->state.focal;
	if (w.flash != FLASH_SLOW) {
		w.time_first = w.time_most = STROBE_STEADY;
		w.iso_most = w.iso_most && w.iso_most < 800 ? w.iso_most : 800;	/* more only makes the background brighter */
	}
	x = decide(&w, need, &as, off);
	if (*off > (wish->brighter - 2) * THIRD) {	/* light enough without the flash: leave it a third of the light, or the sum would be too bright */
		w.brighter -= 2;
		x = decide(&w, need, &as, off);
	}
	return x;
}

/* How much light the flash has to give, in stops against BRIGHTNESS. off: how much brighter than metered the photo gets without it. wanted: how much brighter it should be. What is missing, but always a third of all. */
static int strobe_share(int off, int wanted, int more)
{
	unsigned int all = amount(wanted + 10 * STOP), there = amount(off + 10 * STOP), rest = there < all ? all - there : 0;

	return stops(rest > divide(all, 3) ? rest : divide(all, 3)) - 10 * STOP + more;
}

/* How strong the flash has to be. seen: the light that the pre-flash gave in live view, share: what the photo needs, both in stops against BRIGHTNESS. gain, aperture: of the photo, minus those of live view. The time does not matter, the flash is short. */
static unsigned int strobe_level(unsigned int pre, int seen, int share, int gain, int aperture)
{
	int more = share - seen - gain + aperture + STOP * LEVEL_MOST, level;	/* above 0, for the rounding */

	level = more < 0 ? 0 : (int)divide(more + STOP / 16, STOP / 8) - 8 * LEVEL_MOST + (int)pre;
	return level < 0 ? 0 : level > LEVEL_MOST ? LEVEL_MOST : level;
}

/* The light in each of 16x9 parts of live view's small picture, 1024 for BRIGHTNESS */
enum { STROBE_PARTS = 16 * 9, STROBE_DARK = -6 * STOP };	/* less than DARK is lost in the noise */
static void strobe_look(const unsigned int *picture, unsigned int *light)
{
	for (int part = 0; part < STROBE_PARTS; part++) {
		const unsigned int *line = picture + (part / 16 * 40 + 4) * 320 + part % 16 * 20 + 2;
		unsigned int sum = 0;
		int bright;

		for (int y = 0; y < 5; y++, line += 8 * 320)
			for (int x = 0; x < 20; x += 4)
				sum += (line[x] >> 8 & 255) * (line[x] >> 8 & 255);
		bright = brighter_than_wanted(sum / 25);
		light[part] = bright < -10 * STOP ? 1 : amount(bright + 10 * STOP);
	}
}

/* What the second picture has more, in stops. Parts that got more of it count more: what is near is the subject, and a dark background far away says nothing. */
static int strobe_more(const unsigned int *without, const unsigned int *with)
{
	unsigned int sum = 0, squares = 0;

	for (int i = 0; i < STROBE_PARTS; i++) {
		unsigned int more = with[i] > without[i] ? (with[i] - without[i]) / 4 : 0;	/* 4096 at most */

		sum += more;
		squares += more * more;
	}
	sum = sum ? divide(squares, sum) * 4 : 0;
	return sum <= amount(STROBE_DARK + 10 * STOP) ? STROBE_DARK : stops(sum) - 10 * STOP;
}

/* Is most of the picture so bright that more light changes nothing? Then the pre-flash cannot be measured, and the photo gets the level that Sony was recorded with. */
static int strobe_bright(const unsigned int *light)
{
	unsigned int bright = 0;

	for (int i = 0; i < STROBE_PARTS; i++)
		bright += light[i] > amount(13 * STOP);
	return bright > STROBE_PARTS / 2;
}

/* Live view while it is measured: all lines collect light at the end of the frame, when the pre-flash comes. The scene is two stops darker than it should be, so that there is room for more, and in the dark ISO 800 at most:
 * this flash is weak, so most subjects give little light, but one at arm's length must not become white. need: light.h */
static struct light strobe_sensor(int need, int aperture)
{
	int gain = need + aperture - stops(LIVE_MOST) - 2 * STOP;

	return (struct light){ LIVE_MOST, amount((gain < 0 ? 0 : gain > 3 * STOP ? 3 * STOP : gain) + 8 * STOP) };
}

/* The level for the photo x. If even the least is too much, the photo gets a lower ISO, unless the photographer chose it: then the background is darker, but the subject is right.
 * seen, gain, aperture: what the pre-flash gave in live view, with these. */
static unsigned int strobe_choose(struct exposure *x, int *off, int *share, const struct live_wish *w, int seen, int gain, int aperture)
{
	int least = w->iso_least > 100 ? stops(w->iso_least) - stops(100) : 0, over = 0;

	for (int i = 0; i < 2; i++) {
		*share = strobe_share(*off, w->brighter * THIRD, w->flash_more * THIRD);
		over = seen + x->gain - gain - x->aperture + aperture - LEVEL_SONY * STOP / 8 - *share;	/* how much too bright level 0 would be */
		if (over > x->gain - least)
			over = x->gain - least;
		if (i || over <= 0 || w->iso)
			break;
		x->gain -= over;
		*off -= over;
	}
	return strobe_level(LEVEL_SONY, seen, *share, x->gain - gain, x->aperture - aperture);
}

/* White balance: the light of the flash is like daylight at 5500 K. Its share of all light counts. */
static struct white strobe_white(struct white around, int off, int share)
{
	unsigned int there = amount(off + 8 * STOP), flash = amount(share + 8 * STOP);
	struct white own = white_kelvin(5500);

	for (; there + flash > 0x1000; there /= 2)
		flash /= 2;
	return (struct white){ divide(around.red * there + own.red * flash, there + flash + !(there + flash)), divide(around.blue * there + own.blue * flash, there + flash + !(there + flash)) };
}

/* For the photo's file: did it fire (bit 0), and what the photographer had set: 8 always, 16 never, 24 when it is dark */
static unsigned int strobe_exif(unsigned int mode, int fired)
{
	return (mode == FLASH_NEVER ? 16 : mode == FLASH_IF_DARK ? 24 : 8) | !!fired;
}

static struct strobe_photo {
	int planned, fires;		/* the next photo shall be one with the flash. It is one: the CA waits for the photo */
	int electronic;			/* a talk has ended too early, so this photo leaves the CA alone */
	struct exposure x;
	int off, share;			/* how much brighter than metered the photo would be without the flash, and what the flash gives. In stops */
} strobe_photo;

/* The syncs of live view, in ticks of 2 MHz. The signal's place is counted for 20 ms. */
struct strobe_watch { unsigned int at, count, shortest, longest, picture; };
enum { STROBE_SYNC = 40000, STROBE_EXACT = 100 };

/* One turn of live view. Returns whether there is a new small picture. */
static int strobe_turn(struct live *l, struct strobe_watch *w, const volatile struct live_shared *s)
{
	unsigned int newest;

	live_step(l);
	if (l->c.synced == 1 && l->c.sync_at != w->at) {
		unsigned int took = l->c.sync_at - w->at;

		if (w->count++) {
			w->shortest = w->count == 2 || took < w->shortest ? took : w->shortest;
			w->longest = w->count == 2 || took > w->longest ? took : w->longest;
		}
		w->at = l->c.sync_at;
	}
	newest = s->newest;
	if (newest == w->picture)
		return 0;
	w->picture = newest;
	return 1;
}

static const unsigned int *strobe_picture(const volatile struct live_shared *s, unsigned int number)
{
	return (const unsigned int *)((const char *)s + LIVE_START + number % LIVE_PICTURES * 640 * 360 * 2);
}

static unsigned int strobe_us(const struct live *l) { return l->c.synced == 1 ? (ticks() - l->c.sync_at) / 2 : ~0u; }	/* after the last sync */

/* Is a photo with these wishes one with the flash? x: its exposure without. */
static int strobe_would(const struct live *l, const struct live_wish *w, struct exposure x)
{
	return strobe->allowed >= STROBE_LOW && !strobe->broken && strobe->up && w->range < RANGE_HDR && strobe_asked(w, x, l->meter.scene.backlit);
}

/* Before the lens gets the photo's aperture. The photo in the queue has its own wish. */
static void strobe_plan(struct live *l, const struct live_wish *w, const volatile struct live_shared *s)
{
	struct strobe_photo *p = &strobe_photo;
	int off;

	*p = (struct strobe_photo){ 0 };
	if (strobe->allowed < STROBE_LOW || !strobe_would(l, w, live_decide(l, w, &off)))
		return;
	p->planned = 1;
	p->x = strobe_exposure(w, l->meter.need, s, &p->off);
}

/* A photo waits for the flash like Sony's, but not for ever. waits: us since it was wanted */
#define STROBE_PATIENCE	6000000		/* us. The driver charges for 5 s at most */
static int strobe_awaited(struct live *l, const struct live_wish *w, const volatile struct live_shared *s, unsigned int waits)
{
	if (strobe->allowed < STROBE_LOW || waits > STROBE_PATIENCE || strobe->good > 1)
		return 0;
	strobe_plan(l, w, s);
	return strobe_photo.planned;
}

/* What is missing for a photo with the flash? 0: nothing. The permission has to last until the photo is over. */
static const char *strobe_missing(const struct live *l, const struct strobe_watch *w)
{
	unsigned int at = strobe->at, since = strobe->since, now = now_us();	/* in this order: the other process may change them at any time, and then they would be later than now */

	return strobe->broken ? "the power chip had an error" : !strobe->up ? "it is down" : strobe->good < 2 || now - at > 100000 ? "it is not charged" : !strobe->charges || now - since > 4000000 ? "the time for charging is over" :
	       w->count < 8 || w->shortest < STROBE_SYNC - STROBE_EXACT || w->longest > STROBE_SYNC + STROBE_EXACT || strobe_us(l) > SIGNAL_FRAME ? "live view has no regular sync" :
	       strobe_photo.x.time < stops(FLASH_LEAST) ? "the time is too short" : 0;
}

/* Live view goes on until it has nothing to do for 3 ms, which is enough for a message. Not cycle_free(): the messages stay at the places after a sync where they were tried. After more than one picture it has to do without: the CA does not wait for ever. */
static void strobe_gap(struct live *l, struct strobe_watch *w, const volatile struct live_shared *s)
{
	unsigned int begin = now_us();

	do
		strobe_turn(l, w, s);
	while (cycle_quiet(&l->c, 3000, HALF_PERIOD) < 3000 && now_us() - begin < 45000);
}

/* Everything of a photo with the flash that comes before the photo. Returns 1 if the photo has to be taken now with shutter.ops, 0 if it is one without the flash. Live view has to stop afterwards, its light is not the right one. */
static int strobe_before(struct live *l, const struct live_wish *w, const volatile struct live_shared *s)
{
	static unsigned int without[STROBE_PARTS], with[STROBE_PARTS];
	struct strobe_photo *p = &strobe_photo;
	struct strobe_watch watch = { .picture = s->newest };
	struct signal wire = { 0 };
	struct light sensor = strobe_sensor(l->meter.need, l->aperture);
	unsigned int begin = now_us(), first = watch.picture, ready, due = 0, asked = 0, level;
	const char *missing;
	int light = l->meter.light, r = 1, seen = STROBE_DARK, more;

	if (!p->planned)
		return 0;
	p->planned = 0;
	l->flashes = 1;		/* the exposure of live view stays as it is set here */
	l->copy[1] = 0;
	live_sensor(l, sensor);
	while (watch.picture - first < 8 && now_us() - begin < 800000)	/* the first five may still have the old light */
		strobe_turn(l, &watch, s);
	missing = watch.picture - first < 8 ? "live view gives no pictures" : strobe_missing(l, &watch);
	if (!missing) {
		strobe_look(strobe_picture(s, watch.picture), without);
		strobe->busy = 1;
		strobe_gap(l, &watch, s);
		shutter_hold(1);
		for (begin = now_us(); !shutter_rested() && now_us() - begin < 50000;)
			strobe_turn(l, &watch, s);
		if (!shutter_holds || !shutter_rested())
			missing = "the port is not free";
		else if (shutter_set(&shutter, amount(p->x.time), l->lens && l->lens->able & ABLE_APERTURE ? p->x.aperture : 4 * STOP) || shutter_flash(&shutter, LEVEL_SONY))
			missing = "the photo's time or aperture is not possible";
	}
	if (!missing) {
		signal_off();	/* whatever was left there */
		while (r > 0) {
			strobe_gap(l, &watch, s);
			r = shutter_flash_step(&shutter);
		}
		if (r) {	/* its pins are low again. After the first message the CA is in the middle of something, and that is an error for it */
			missing = "the talk with the power chip ended too early";
			p->electronic = 1;
			strobe->broken |= shutter.asked > 0;
		}
	}
	if (missing) {
		printf("no flash: %s\n", missing);
		l->meter.light = light;
		return 0;
	}
	ready = now_us();
	first = watch.picture;
	while (now_us() - ready < 450000 && !(wire.state == SIGNAL_OVER && watch.picture - first >= 5 && (asked || now_us() - ready > 330000))) {
		if (strobe_turn(l, &watch, s) && wire.state == SIGNAL_OVER) {
			strobe_look(strobe_picture(s, watch.picture), with);
			more = strobe_more(without, with);
			seen = more > seen ? more : seen;
		}
		if (wire.state != SIGNAL_OVER && signal_step(&wire, l->c.half, strobe_us(l)) == SIGNAL_OVER) {
			due = now_us() + SIGNAL_FROM - strobe_us(l);
			first = watch.picture;
		}
		ca_look(&shutter);
		if (!asked && shutter.turned && rd(PIN_BANK(0) + PIN_IN) & CA_WANTS)
			asked = now_us();
	}
	if (wire.state == SIGNAL_ON)
		signal_off();
	level = strobe_choose(&p->x, &p->off, &p->share, w, seen, stops(sensor.gain) - 8 * STOP, l->aperture);
	if (seen == STROBE_DARK && strobe_bright(without))
		level = LEVEL_SONY;
	printf("flash: the power chip asked %d us after the message, %d us after the signal; the pre-flash gave %d/384 stops, the photo needs %d: level %u\n", asked ? (int)(asked - ready) : -1, asked && due ? (int)(asked - due) : -1, seen, p->share, level);
	if (!asked || !due || asked - ready > 250000) {	/* it waited for the signal in vain. That is an error for it. The photo is still begun, so that the talk comes to its end */
		printf("flash: THE SIGNAL DID NOT ARRIVE\n");
		strobe->broken = 1;
		level = 0;
	}
	shutter_level(&shutter, strobe->allowed == STROBE_LOW ? 0 : level);
	l->meter.light = light;
	p->fires = 1;
	return 1;
}

/* After each photo. failed: the capture did not work. Returns 1 if it has to be taken again without the flash, because the CA had an error. */
static int strobe_after(struct live *l, int failed)
{
	int fired = strobe_photo.fires;

	l->flashes = 0;
	strobe_photo = (struct strobe_photo){ 0 };	/* keep_alive() in serve.c takes photos, too */
	if (!fired)
		return 0;
	strobe->broken |= failed;
	strobe->again++;
	return strobe->broken;
}

/* 100 signals without a talk. The CA does not look at them then, live view should not either. */
static void strobe_try(struct live *l, const volatile struct live_shared *s)
{
	static unsigned int light[STROBE_PARTS];
	struct cycle was = l->c;

	for (int signals = 0; signals < 2; signals++) {	/* first without them, to compare */
		struct strobe_watch watch = { .picture = s->newest };
		unsigned int begin = now_us(), first = watch.picture, darkest = ~0u, brightest = 0, count = 0;
		struct signal wire = { 0 };

		was = l->c;
		signal_off();
		while (count < 100 && now_us() - begin < 20000000) {
			if (strobe_turn(l, &watch, s)) {
				unsigned int sum = 0;

				strobe_look(strobe_picture(s, watch.picture), light);
				for (int i = 0; i < STROBE_PARTS; i++)
					sum += light[i];
				darkest = sum < darkest ? sum : darkest;
				brightest = sum > brightest ? sum : brightest;
				count += !signals;
			}
			if (signals && signal_step(&wire, l->c.half, strobe_us(l)) == SIGNAL_OVER) {
				wire = (struct signal){ 0 };
				count++;
			}
		}
		signal_off();
		printf("%s: %u in %u ms, %u small pictures, %u syncs of %u to %u ticks, %u late, %u jammed, %u slips, light %u to %u\n", signals ? "signals" : "no signals", count, (now_us() - begin) / 1000, watch.picture - first, watch.count,
		       watch.shortest, watch.longest, l->c.late - was.late, l->c.jammed - was.jammed, l->c.slips - was.slips, darkest / STROBE_PARTS, brightest / STROBE_PARTS);
	}
}
