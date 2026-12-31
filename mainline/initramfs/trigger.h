#pragma once
/*
 * The shutter button works the camera itself, and Android hears of it afterwards. Through Android a press needs 0.16 s when nothing else happens and more than a second when files are being saved.
 *
 * Who does what
 *   One thread decides: the one of the camera program that calls trigger_step(). Only this file changes shared->wish, photo[] and photo_wanted, so nothing can come twice and nobody waits for a lock. The service writes
 *   what Android wants into places of its own: "asked" and "ready", and a list of orders for photos. trigger_step() takes those in first and looks at the button afterwards.
 *   A press is known by the time when the button went down. The kernel gives each reader the same time, so the app sends it back with what it asks for (KeyEvent.getDownTime()), and both sides know that they mean the same press.
 *
 * All the way down, for one press P. A photo never belongs to two presses, and a press never gets two photos:
 *   NEW      the button went down. May the camera take the photo itself (trigger_may_not() and trigger_press())?  yes: TAKEN, no: LEFT
 *   TAKEN    photo n was begun with the settings that Android had told last. press[n] is P
 *              Android asks for a photo for P, soon or late:  CLAIMED, order_photo is n, nothing more is taken. What this order says about the settings does not count any more
 *              Android does not ask within a second (the app was busy with something else, or it was ended and is back):  the app sees press[] in each result and asks then. The file waits in the folder. CLAIMED
 *              LIVE_PHOTOS photos later nobody has asked:  the button takes no more, and Android's next photo replaces the file. FORGOTTEN
 *   LEFT     only Android decides, as if this file did not exist. It asks for a photo for P:  a new photo. It does not (a menu used the button, or too many presses came at once):  no photo
 *   Android can be faster than this program, which hears nothing while it takes a photo. That needs no state: Android has the press before it can ask, so the press is there when the order is, and trigger_step() looks at the
 *   orders first. With the order's photo still to be taken, the press is LEFT.
 *
 * Half way down, for one press H. focus_press is the newest press that the camera has focused for:
 *   NEW      May the camera focus by itself?  yes: a search begins, focus_press = "ahead" = H. no: Android's start will come
 *   AHEAD    Android's start for H:  nothing happens, the search is there already. ahead = 0, RUNS
 *            Android's start or stop for a press before H:  too late, nothing happens
 *            Android says nothing for AHEAD_LONGEST:  the focus is let go. NONE
 *   RUNS     Android's stop for H:  the focus is let go, but not before a photo that is wanted was taken. NONE
 *   A start without a press (a finger on the screen, another app) always begins a search. When the button goes all the way down and nothing was started for its half way yet, that comes first.
 *
 * The button only works directly while all of this is true. Otherwise the photo comes as slowly as before, but it is the right one:
 *   - "ready" says so, and said so before the press. The service clears it when an app closes the camera. Only our own app sets it, not when something else is in front of the picture.
 *   - Live view was looked at within the last second: app and service live.
 *   - Android has seen all other buttons, clicks and touches before the press. They may have changed the settings, opened a menu or started a movie. After UNSEEN_LONGEST one that it has not seen went elsewhere.
 *   - No other photo waits. Of several presses during one photo the first is the next photo, and for the others the app has its own rules.
 *   - The file that lies where this one will go was fetched. So there is room, too.
 */
#include "../android/camera/shared.h"

#ifndef TRIGGER_FOLDER
#define TRIGGER_FOLDER "/dev/a5100"
#endif
#define TRIGGER_NAME "keys-gpio"	/* the input device with the shutter button, and the one that press.c makes */
enum { TRIGGER_HALF = 0x210, TRIGGER_FULL = 212, TRIGGER_DEVICES = 16 };
enum { UNSEEN_LONGEST = 3000, AHEAD_LONGEST = 3000, LOOKED_AT = 1000 };	/* ms */

/* struct epoll_event. Android's C library has it with other names, and nolibc has not */
struct trigger_news {
	unsigned int events;
	unsigned long long device;
}
#ifdef __x86_64__
__attribute__((packed))
#endif
;

static struct trigger {
	volatile struct live_shared *s;
	struct live_wish asked;			/* and what is ready: as Android said it last */
	struct live_ready ready;
	unsigned int asks, stop_heard;
	unsigned int armed_since, wanted, wanted_at;
	unsigned int half;			/* the press that holds the button half way down now, or 0 */
	unsigned int other;			/* when another button was used last, or 0 */
	unsigned int focus_press;
	unsigned int start, stop;		/* what the lens hears as focus_start and focus_stop */
	int let_go;				/* the next focus_stop waits */
	unsigned int gone[LIVE_PHOTOS];		/* fetched[], as far as the files are deleted */
	int ready_to_hear, watched;		/* epoll, and the news about /dev/input */
	struct { int fd, shutter; unsigned int is; } device[TRIGGER_DEVICES];
} trigger;

static unsigned int trigger_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (unsigned int)t.tv_sec * 1000u + (unsigned int)t.tv_nsec / 1000000u;
}

static int trigger_later(unsigned int a, unsigned int b) { return (int)(a - b) > 0; }

/* Live view's wish: what Android asked for last, with our own counts for the focus */
static void trigger_wish(void)
{
	struct trigger *t = &trigger;
	volatile unsigned int *to = (volatile unsigned int *)&t->s->wish;
	struct live_wish w = t->asked;
	unsigned int i;

	w.focus_start = t->start;
	w.focus_stop = t->stop;
	if (t->s->ahead) {	/* what the app says at a half press */
		w.hold |= t->ready.hold;
		w.focus_by = 0;
	}
	for (i = 0; i < sizeof(w) / 4 && to[i] == ((unsigned int *)&w)[i]; i++)
		;
	if (i == sizeof(w) / 4)
		return;
	t->s->wishes++;
	__sync_synchronize();
	for (i = 0; i < sizeof(w) / 4; i++)
		to[i] = ((unsigned int *)&w)[i];
	__sync_synchronize();
	t->s->wishes++;
}

/* A search begins, for this press. trigger_wish() comes after it */
static void trigger_focus(unsigned int press)
{
	trigger.start++;
	trigger.focus_press = press;
	trigger.let_go = 0;
}

/* What Android wants, if it has changed */
static void trigger_asked(void)
{
	struct trigger *t = &trigger;
	volatile struct live_shared *s = t->s;
	unsigned int number = s->asks, armed = t->ready.armed, ahead = s->ahead, press, stops;
	struct live_wish wish;
	struct live_ready ready;

	if (number == t->asks || number & 1)
		return;
	__sync_synchronize();
	for (unsigned int i = 0; i < sizeof(wish) / 4; i++)
		((unsigned int *)&wish)[i] = ((volatile unsigned int *)&s->asked)[i];
	for (unsigned int i = 0; i < sizeof(ready) / 4; i++)
		((unsigned int *)&ready)[i] = ((volatile unsigned int *)&s->ready)[i];
	__sync_synchronize();
	if (s->asks != number)	/* it changes right now. The next time */
		return;
	t->asks = number;
	t->asked = wish;
	t->ready = ready;
	if (ready.armed & ~armed)
		t->armed_since = trigger_ms();
	stops = wish.focus_stop != t->stop_heard;	/* both can come at once. Then the stop is for the search before, if it does not say something else */
	if (stops && (!ready.stop_press || !ahead || !trigger_later(ahead, ready.stop_press)))
		t->let_go = 1;
	if (wish.focus_start != s->start_heard) {
		press = ready.start_press;
		if (!press || !ahead || trigger_later(press, ahead)) {
			trigger_focus(press ? press : t->focus_press);
			t->let_go = stops && press && press == ready.stop_press;
			s->ahead = 0;
		}
		s->start_heard = wish.focus_start;
		__sync_synchronize();
		if (press == ahead)
			s->ahead = 0;
	}
	t->stop_heard = wish.focus_stop;
	trigger_wish();
}

static unsigned int trigger_photo(const volatile struct live_wish *wish, unsigned int press)
{
	volatile struct live_shared *s = trigger.s;
	unsigned int number = s->photo_wanted + 1;

	for (unsigned int i = 0; i < sizeof(*wish) / 4; i++)
		((volatile unsigned int *)&s->photo[number % LIVE_PHOTOS])[i] = ((const volatile unsigned int *)wish)[i];
	s->press[number % LIVE_PHOTOS] = press;
	__sync_synchronize();
	s->photo_wanted = number;
	return number;
}

/* The photo that was taken for this press already, or 0. Only once. */
static unsigned int trigger_claim(unsigned int press)
{
	volatile struct live_shared *s = trigger.s;

	for (unsigned int i = 0, number = s->photo_wanted; press && number && i < LIVE_PHOTOS; i++, number--)
		if (s->press[number % LIVE_PHOTOS] == press) {
			s->press[number % LIVE_PHOTOS] = 0;
			printf("press %u: Android asks for photo %u, %u ms after the button\n", press, number, trigger_ms() - press);
			return number;
		}
	return 0;
}

/* The photos that Android asks for */
static void trigger_orders(void)
{
	volatile struct live_shared *s = trigger.s;

	while (s->orders_heard != s->orders) {
		unsigned int k = s->orders_heard + 1, press, number;

		__sync_synchronize();
		press = s->order[k % LIVE_PHOTOS].press;
		number = trigger_claim(press);
		if (!number) {
			if (s->photo_wanted - s->photo_done >= LIVE_PHOTOS)	/* the button took the last place. It waits until a file is finished */
				return;
			number = trigger_photo(&s->order[k % LIVE_PHOTOS].wish, 0);
			if (press)
				printf("press %u: Android asks for photo %u, a new one, %u ms after the button\n", press, number, trigger_ms() - press);
		}
		s->order_photo[k % LIVE_PHOTOS] = number;
		__sync_synchronize();
		s->orders_heard = k;
	}
}

/* Files that were fetched. They lie in memory. If the next one with this name is on its way already, it takes the place. */
static void trigger_tidy(void)
{
	volatile struct live_shared *s = trigger.s;
	char file[60];

	for (unsigned int i = 0; i < LIVE_PHOTOS; i++) {
		if (s->fetched[i] == trigger.gone[i])
			continue;
		trigger.gone[i] = s->fetched[i];
		snprintf(file, sizeof(file), TRIGGER_FOLDER "/photo-%u.jpg", i);
		if (!trigger_later(s->photo_wanted + 1, trigger.gone[i] + LIVE_PHOTOS))
			unlink(file);
	}
}

/* A photo is wanted and not taken yet, or an order waits for room */
static int trigger_busy(void) { return trigger.s->photo_taken != trigger.s->photo_wanted || trigger.s->orders_heard != trigger.s->orders; }

/* Why this press has to go through Android, or 0 */
static const char *trigger_may_not(unsigned int when)
{
	struct trigger *t = &trigger;
	unsigned int now = trigger_ms();

	return t->s->by_android ? "so wished" : !trigger_later(when, t->armed_since) ? "only since then" : now - t->wanted_at > LOOKED_AT ? "nobody looks" :
	       t->other && trigger_later(t->other, t->ready.seen) && now - t->other < UNSEEN_LONGEST ? "another button first" : trigger_busy() ? "a photo first" : 0;
}

static void trigger_press(int full, unsigned int when)
{
	struct trigger *t = &trigger;
	volatile struct live_shared *s = t->s;
	unsigned int half = t->half ? t->half : when, next = s->photo_wanted + 1;
	const char *why = trigger_may_not(when);

	if (!why && t->ready.armed & ARM_FOCUS && t->focus_press != half) {
		trigger_focus(half);
		s->ahead = half;
		trigger_wish();
		printf("press %u: the focus at once, after %u ms\n", half, trigger_ms() - half);
	}
	if (!full)
		return;
	if (!why)
		why = !(t->ready.armed & ARM_PHOTO) ? "no photo now" : next > LIVE_PHOTOS && s->fetched[next % LIVE_PHOTOS] != next - LIVE_PHOTOS ? "a file waits" : 0;
	if (why) {
		printf("press %u: left to Android: %s\n", when, why);
		return;
	}
	{
		struct live_wish wish = *(const struct live_wish *)&s->wish;

		wish.hold = 0;	/* these two are for live view only */
		wish.zoom = 0;
		next = trigger_photo(&wish, when);
	}
	printf("press %u: photo %u at once, after %u ms\n", when, next, trigger_ms() - when);
}

/* After the button was heard. A photo needs its focus until it is taken, and the lens does not know which of two orders was the first. */
static void trigger_let_go(void)
{
	struct trigger *t = &trigger;
	volatile struct live_shared *s = t->s;

	if (s->ahead && trigger_ms() - s->ahead > AHEAD_LONGEST) {
		printf("press %u: the focus is let go, Android says nothing\n", s->ahead);
		s->ahead = 0;
		t->let_go = 1;
	}
	if (!t->let_go || trigger_busy() || (s->state.focus_number != t->start && s->able & ABLE_FOCUS))
		return;
	t->let_go = 0;
	t->focus_press = 0;
	t->stop++;
	trigger_wish();
}

/* Something from an input device. when: ms */
static void trigger_event(int shutter, unsigned int type, unsigned int code, int value, unsigned int when)
{
	when += !when;
	if (shutter && type == 1 /* EV_KEY */ && (code == TRIGGER_HALF || code == TRIGGER_FULL)) {
		if (code == TRIGGER_HALF && value < 2)	/* 2: it is still down */
			trigger.half = value ? when : 0;
		if (value == 1)
			trigger_press(code == TRIGGER_FULL, when);
	} else if ((type == 1 && value == 1) || type == 2 /* EV_REL */ || (type == 3 && code == 0x39 && value >= 0) /* a finger */ || (!type && code == 3) /* more than this program has read */) {
		trigger.other = when;
	}
}

static void trigger_open(const char *name)
{
	char path[80], is[20] = "";
	int fd, clock = CLOCK_MONOTONIC, n = 0;
	struct stat about;
	struct trigger_news e = { .events = 1 /* EPOLLIN */ };

	snprintf(path, sizeof(path), "/dev/input/%s", name);
	fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return;
	if (fstat(fd, &about))
		n = TRIGGER_DEVICES;
	for (int i = 0; i < TRIGGER_DEVICES; i++)	/* press.c gives its device a second name */
		if (trigger.device[i].fd && trigger.device[i].is == (unsigned int)about.st_rdev)
			n = TRIGGER_DEVICES;
	while (n < TRIGGER_DEVICES && trigger.device[n].fd)
		n++;
	if (n >= TRIGGER_DEVICES || ioctl(fd, 0x80004506u | (sizeof(is) - 1) << 16 /* EVIOCGNAME */, is) < 0 || ioctl(fd, 0x400445a0 /* EVIOCSCLOCKID */, &clock)) {
		close(fd);
		return;
	}
	trigger.device[n].fd = fd;
	trigger.device[n].is = about.st_rdev;
	trigger.device[n].shutter = !strcmp(is, TRIGGER_NAME);
	e.device = n;
	syscall(__NR_epoll_ctl, trigger.ready_to_hear, 1 /* EPOLL_CTL_ADD */, fd, &e);
}

/* Reads what a device has to say. It is closed when it is gone. */
static void trigger_read(unsigned int n)
{
	struct { unsigned long s, us; unsigned short type, code; int value; } e[16];
	int got;

	while ((got = read(trigger.device[n].fd, e, sizeof(e))) > 0)
		for (unsigned int i = 0; i < got / sizeof(*e); i++)
			trigger_event(trigger.device[n].shutter, e[i].type, e[i].code, e[i].value, (unsigned int)e[i].s * 1000u + (unsigned int)e[i].us / 1000u);
	if (!got || errno == ENODEV) {
		syscall(__NR_epoll_ctl, trigger.ready_to_hear, 2 /* EPOLL_CTL_DEL */, trigger.device[n].fd, 0);	/* close() alone does not end the news while a process that makes a file has it open, too */
		close(trigger.device[n].fd);
		trigger.device[n].fd = 0;
	}
}

/* Before the first trigger_step(). shared is filled with zeros and has its magic. */
static void trigger_begin(volatile struct live_shared *s)
{
	struct trigger_news e = { .events = 1, .device = TRIGGER_DEVICES };
	char name[20];

	trigger.s = s;
	trigger.ready_to_hear = syscall(__NR_epoll_create1, O_CLOEXEC);
	trigger.watched = syscall(__NR_inotify_init1, O_NONBLOCK | O_CLOEXEC);
	syscall(__NR_inotify_add_watch, trigger.watched, "/dev/input", 0x180 /* IN_CREATE | IN_MOVED_TO */);
	syscall(__NR_epoll_ctl, trigger.ready_to_hear, 1 /* EPOLL_CTL_ADD */, trigger.watched, &e);
	for (int i = 0; i < TRIGGER_DEVICES; i++) {
		snprintf(name, sizeof(name), "event%d", i);
		trigger_open(name);
	}
}

/* Call it all the time, before the wish is read. Without news it is one system call. */
static void trigger_step(void)
{
	struct trigger *t = &trigger;
	volatile struct live_shared *s = t->s;
	struct trigger_news e[4];
	int count;

	if (s->wanted != t->wanted) {
		t->wanted = s->wanted;
		t->wanted_at = trigger_ms();
	}
	if (s->photo_taken != s->photo_wanted) {	/* live view may not rest before the photo is taken, even if the app looks at it no more */
		s->wanted++;
		t->wanted++;
	}
	trigger_asked();
	trigger_orders();
	trigger_tidy();
	count = syscall(__NR_epoll_wait, t->ready_to_hear, e, 4, 0);
	for (int i = 0; i < count; i++) {
		static char news[600] __attribute__((aligned(4)));
		struct { int watch; unsigned int mask, cookie, length; } *one;
		int got;

		if (e[i].device < TRIGGER_DEVICES) {
			trigger_read(e[i].device);
			continue;
		}
		got = read(t->watched, news, sizeof(news));
		for (int at = 0; at + (int)sizeof(*one) <= got; at += sizeof(*one) + one->length) {
			one = (void *)(news + at);
			trigger_open(news + at + sizeof(*one));
		}
	}
	trigger_let_go();
}
