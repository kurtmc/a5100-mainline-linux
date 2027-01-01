/*
 * serve LISTS [PICTURES] [flash=WHAT] [shutter=US] [cores=MASK] [together=BITS] [ring=1]: the camera for Android. Nothing of it appears on the screen, Android's camera service (mainline/android/camera/service.cc) takes the pictures from the folder in shared.h.
 * Live view runs while somebody asks for pictures. LISTS is a directory with the files of tools/still_replay.py, for full-size photos.
 * Photos wait for their files in a queue (queue.h), so the next one can be taken before. In between live view shows at least so many PICTURES: BETWEEN, if they are not given.
 * flash: off, as without it. up: the power chip hears that the flash is up when the photographer wants it, nothing more. charge: the flash is charged when the photographer wants it, but photos are taken without it. signal: that, and 100 signals for the pre-flash that the power chip ignores.
 * low: photos with the flash as weak as it can be. on: photos with the flash (strobe.h).
 * shutter: photos with more light than that get the electronic shutter. Without it SHUTTER_PROVED is the limit.
 * cores: where the photos' files are made, 15 for all four cores. 7 leaves the one that follows the sensor alone.
 * together: what of a photo goes on at the same time, as in Sony's software. 15, as without it: everything. 0: one after the other. 1, 2, 4 and 8 are TOGETHER_BACK, TOGETHER_TALK, TOGETHER_SYNC and TOGETHER_NEXT in photo.h. 8 only counts with "ring".
 * ring: 1: photos wait for their files as raw pictures, each in its own place (ring.h). 0, as without it: one place for each picture, and the processors copy the developed one before the next comes.
 *
 * Each photo says when everything happened: "times: order A, light B, dark C, live view D, developed E". A is the clock in ms when this program saw the order, and the others are ms after that:
 * the first line of the sensor begins to collect light, the shutter has closed, live view has its next picture, the photo is developed. 0: with "ring" that came later. "photo N developed" says so then.
 *
 * Five processes, six with the flash: this one follows the sensor on a core of its own, the second copies the small pictures out of the hardware's slow memory, the third works the lens (glass.h), the fourth looks for faces (people.h), and some more make each photo's file.
 */
#include <signal.h>
#include "photo.h"
#include "glass.h"
#include "dng.h"
#include "people.h"
#include "follow.h"
#include "trigger.h"
#include "review.h"
#include "ring.h"

#define FOLDER "/dev/a5100"
/* 25 a second. After a photo the sensor and the raw engine need a moment to be back in step with live view. Sony's software began its next photo 0.1 s after the first picture of live view, and so does this.
 * The light is measured with every fifth picture, whether there was a photo in between or not. */
#define BETWEEN	3
#define SEARCH_LONGEST	30	/* pictures. A photo waits so long at most until the focus is found, or the lens would be somewhere on its way. A search ends itself after SEARCH_MOST, glass.h, this is for one that does not. In AF-C this also happens between the photos of a series */
#define LIVE_LIGHTER	(4 * STOP)	/* more than that shows nothing but noise */
#define FACES_EVERY 250000	/* us of rest between two looks for faces. A look takes a few hundredths of a second */

static volatile struct live_shared *shared;
static volatile struct glass *glass;
static struct queue queue;
static struct ring ring;
static int saving;	/* the process that keeps one of the photos for HDR (hdr.h) */
static struct { unsigned int number; struct live_wish photo; struct exif details; int parts, process; } taking;	/* the photo that is taken now. parts: more of them follow for the same file */
static unsigned int file_cores = 15;	/* this process goes before all others on its core, so it loses nothing to them there */
static struct times { unsigned int number, order, light, dark, read, file, sync, view, since; int open; } times, followed;	/* now_us() of the last photo. view: 0 until live view has a picture. since: l.corrected before that. open: nothing was said about it yet. followed: the one before, if it is still developed */

static void folder_prepare(int shutter)
{
	unsigned int size = (LIVE_START + COLOUR_SIZE * LIVE_PICTURES + 4095) & ~4095u;
	int fd;

	mkdir(FOLDER, 0755);
	mkdir(FOLDER "/raw", 0777);
	chmod(FOLDER "/raw", 0777);	/* the app deletes what it has saved */
	fd = open(FOLDER "/live", O_RDWR | O_CREAT, 0666);	/* the camera service may have it open: without a moment of size 0, which would end that program */
	if (fd < 0 || syscall(__NR_fchmod, fd, 0666) || ftruncate(fd, size))
		stop("no room for the shared pictures", errno, 0);
	shared = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (shared == MAP_FAILED)
		stop("cannot map the shared pictures", 0, 0);
	memset((void *)shared, 0, sizeof(*shared));
	shared->width = 640; shared->height = 360;
	shared->photo_width = WIDTH; shared->photo_height = HEIGHT;
	shared->shape_width = 16; shared->shape_height = 9;	/* measured: all of the photo's width, and the middle 85% of its height. Sony's software sets the sensor up for this, probably because it is set to 16:9 photos */
	shared->time_least = shutter ? SHUTTER_LEAST : PHOTO_LEAST; shared->time_most = PHOTO_MOST;
	shared->widest = shared->narrowest = 350;	/* until the lens says something else */
	shared->able = shutter ? ABLE_SHUTTER : 0;
	shared->focal_least = shared->focal_most = 160;
	__sync_synchronize();
	shared->magic = LIVE_MAGIC;
}

/* Center Lock-on AF */
static void follow(const unsigned int *picture)
{
	static struct follower f;
	static unsigned int begun;
	unsigned int wanted = shared->wish.lock;

	if (wanted != begun) {
		begun = wanted;
		f.number = 0;
		if (wanted)
			follow_begin(&f, picture, wanted, shared->wish.lock_x, shared->wish.lock_y);
	} else if (f.number && shared->wish.closer < 2) {
		follow_picture(&f, picture, !glass->searching);
	}
	if (f.number)
		*(struct live_face *)&shared->state.locked = follow_place(&f);
	__sync_synchronize();
	shared->state.lock = f.number;
}

/* Live view in the dark: its light time ends at 20 ms and its gain at 16, the rest is done here. 32 instructions for two points, 8 ms for a picture. */
static void copy_lighter(unsigned int *picture, int steps)
{
	static struct tone tone;
	static int made;

	if (steps != made)
		tone_make(&tone, made = steps, 4 * STOP);
	tone_words(picture, COLOUR_SIZE / 4, &tone);
}

static void copier_looks(const unsigned int *picture, const struct live_face *one, unsigned int ready, unsigned int number)
{
	struct window places[WINDOWS];
	unsigned int count = places_wished(&shared->wish, one, places);

	sharpness(picture, places, count, glass->sharp);
	glass->places = one->size ? ONE : count;
	glass->picture_at = ready;
	__sync_synchronize();
	glass->picture = number;
}

static void copier(volatile int *copy)
{
	unsigned int *to, ready;
	const volatile unsigned int *cached = picture_cached(COLOUR, COLOUR_SIZE), *from;
	struct live_face one = { 0 };
	int lighter;

	use_cores(7);
	for (;;) {
		unsigned int next = shared->newest + 1, early;

		while (!*copy)
			sleep_while(copy, 0);
		__sync_synchronize();
		ready = now_us();
		to = (unsigned int *)((char *)shared + LIVE_START + next % LIVE_PICTURES * COLOUR_SIZE);
		from = cached && !picture_fresh(COLOUR, COLOUR_SIZE) ? cached : small_picture;
		early = glass->searching && from == cached;
		if (early)	/* the next order for the lens goes out in a few ms: one that comes later waits for 20 ms */
			copier_looks((const unsigned int *)from, &one, ready, next);
		copy_lines(to, from, COLOUR_SIZE);
		shared->picture_us[next % LIVE_PICTURES] = ready;
		lighter = copy[1];
		__sync_synchronize();
		if (!lighter) {
			shared->newest = next;
			wake(&shared->newest);
		}
		*copy = 0;
		follow(to);
		if (!glass->searching)	/* one search looks at one thing */
			one = shared->state.lock ? *(const struct live_face *)&shared->state.locked : place_parts(&shared->wish) && shared->state.face_main ? *(const struct live_face *)&shared->state.face[shared->state.face_main - 1] : (struct live_face){ 0 };
		if (!early)
			copier_looks(to, &one, ready, next);
		if (lighter) {
			copy_lighter(to, lighter);
			__sync_synchronize();
			shared->newest = next;
			wake(&shared->newest);
		}
	}
}

/* Looks for faces. Whatever else there is to do goes first. */
static void looker(void)
{
	static struct face_finder finder;
	struct live_face face[LIVE_FACES];
	unsigned int missed = 0, last = 0, spent = 0, looks = 0, n = 0;

	use_cores(7);
	syscall(__NR_setpriority, 0 /* PRIO_PROCESS */, 0, 15);
	faces_prepare(&finder);
	for (;; usleep(FACES_EVERY)) {
		struct live_wish wish = *(const struct live_wish *)&shared->wish;
		unsigned int number = shared->newest, begin = now_us();

		if (!wish.faces || wish.closer > 1) {	/* or it is only a part of the picture */
			people_forget(&shared->state);
			finder.again = 0;
			continue;
		}
		if (number == last || glass->resting || glass->searching)	/* there is no new picture, or it is not sharp */
			continue;
		last = number;
		faces_read(&finder, (const unsigned int *)((const char *)shared + LIVE_START + number % LIVE_PICTURES * 640 * 360 * 2));
		if (shared->newest - number >= LIVE_PICTURES - 1)	/* a new one was written over it meanwhile */
			continue;
		if (!faces_same(&finder)) {
			n = faces_find(&finder, face);
			if (n < shared->state.faces)	/* is a face really gone? */
				finder.again = 0;
		}
		people_seen(&shared->state, &wish, face, n, &missed);
		spent += now_us() - begin;
		if (++looks % 256 == 0) {
			printf("faces: %u now, each look took %u us\n", n, spent / 256);
			spent = 0;
		}
	}
}

/* One of the photos for HDR that do not become a file */
static int hdr_deliver(void)
{
	const volatile unsigned int *p = picture_cached(picture_at, PICTURE_SIZE);

	if (!p || picture_fresh(picture_at, PICTURE_SIZE))
		p = picture_memory(picture_at, (PICTURE_SIZE + 4095) & ~4095u);
	hdr_keep(p);
	return 0;
}

/* The raw picture, out of the place where the next photo puts its own. That one waits for picture_jpeg(), so this comes first. With "ring" it is only to have it in the cache. */
static const unsigned int *raw_keep(unsigned int at)
{
	enum { SIZE = RAW_LINES * RAW_STRIDE };
	unsigned int *copy = mmap(0, SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	if (copy == MAP_FAILED)
		return 0;
	copy_lines(copy, picture_memory(at, (SIZE + 4095) & ~4095u), SIZE);
	return copy;
}

/* Makes the file of a photo, after those of the photos before it. */
static int deliver(unsigned int number, const struct exif *e, const struct live_wish *w, volatile struct place *place)
{
	const unsigned int *raw;
	unsigned int begin = now_us(), size, at, lines = w->lines == LINES_16_9 ? w->lines : HEIGHT;
	struct target file = { .room = JPEG_ROOM };
	static struct style style;
	const unsigned char *jpeg;
	char name[40], new[40];	/* new: the next photo's file can begin before this one is finished */

	review_show(shared, number, w);
	if (queue.ring) {
		queue_last(place);
		picture_at = ring_wait(place);
		if (!picture_at)
			return 1;
		begin = now_us();
	}
	raw = w->raw ? raw_keep(queue.ring ? ring_raw(number) : RAW_AT) : 0;
	snprintf(new, sizeof(new), FOLDER "/new-%u", number % LIVE_PHOTOS);
	file.file = open(new, O_RDWR | O_CREAT | O_TRUNC, 0644);
	photo_style = style_make(&style, w) ? &style : 0;
	snprintf(name, sizeof(name), FOLDER "/raw/%u.dng", number % LIVE_PHOTOS);
	unlink(name);
	queue_last(place);
	size = file.file > 0 ? picture_file(&file, w->quality ? w->quality : 95, e, lines, w->raw == RAW_ALONE ? 1 : w->half <= 2 ? w->half : 0, queue.ring ? 0 : place) : 0;
	printf("photo %u: %u bytes, finished after %u ms, %s, %u MB left for programs\n", number, size, (now_us() - begin) / 1000, place->leave ? "from a copy" : "without a copy", memory_left() >> 10);
	snprintf(name, sizeof(name), FOLDER "/photo-%u.jpg", number % LIVE_PHOTOS);
	if (!size || syscall(__NR_rename, new, name)) {
		unlink(new);
		return 1;
	}
	if (!w->raw)
		return 0;
	begin = now_us();
	jpeg = mmap(0, size, PROT_READ, MAP_SHARED, file.file, 0);
	at = raw && jpeg != MAP_FAILED ? dng_write(FOLDER "/raw/new", raw, e, photo_used.white, photo_used.beyond, lines, jpeg, size) : 0;
	printf("photo %u: %u bytes with the raw picture, made in %u ms\n", number, at, (now_us() - begin) / 1000);
	snprintf(name, sizeof(name), FOLDER "/raw/%u.dng", number % LIVE_PHOTOS);
	if (at && !syscall(__NR_rename, FOLDER "/raw/new", name))
		return 0;
	unlink(FOLDER "/raw/new");
	return w->raw == RAW_ALONE;	/* a JPEG photo without its raw picture is better than none. The app sees that the file is missing */
}

/* Android has hundreds of threads. Go before all of them on this core, or most of the sensor's pictures are lost. Processes that start from here are ordinary ones. */
static void follow_first(void)
{
	int priority = 10;

	if (syscall(__NR_sched_setscheduler, 0, 1 /* SCHED_FIFO */ | 0x40000000 /* SCHED_RESET_ON_FORK */, &priority))
		printf("no priority: %d\n", errno);
}

/* If something kept this process from its work in the middle of a picture, the engine that writes the picture can wait for ever, and a new start of live view does not change that.
 * Call this all the time while live view runs. After half a second without a picture it changes to photo mode and back. */
static void keep_alive(struct live *l, const struct photo_lists *lists, int begins)
{
	static unsigned int taken, since, tried;
	struct photo_lists electronic = *lists;
	struct exif unused;

	if (begins || l->taken != taken) {
		if (tried && !begins)
			printf("pictures again after try %u\n", tried);
		if (!begins)
			tried = 0;
		taken = l->taken;
		since = now_us();
		return;
	}
	if (now_us() - since < 500000 || saving || photo_develops() || !(queue.ring ? ring_spare(&queue, &ring, &photo_raw, &photo_picture) : queue_free(&queue)))	/* photo mode develops a picture, too */
		return;
	printf("no pictures: %u syncs, %u starts, late %u, jammed %u, slips %u, writing %u, armed %u; start %x setup %x capture %x output %x request %x half %x\n", l->c.count[SYNC], l->c.pictures, l->c.late, l->c.jammed, l->c.slips, l->c.writing, l->c.armed,
	       rd(START), rd(SETUP_DONE), rd(CAPTURE), rd(OUTPUT), rd(FE_REQUEST), rd(HALF));
	tried++;
	electronic.shutter.count = 0;	/* no need to move the shutter for this */
	live_stop(l);
	printf("photo mode and back: %d\n", photo_take_automatic(l, &electronic, &l->wish, &unused));	/* sets everything. Setting up the engine again, or a new start of live view, did not help */
	live_begin(l);
	since = now_us();
}

/* The lens gets the aperture of the photo in live view, too, but not one that would make live view too dark. */
static void aperture_follow(struct exposure photo, int at_once)
{
	int most = stops(LIVE_MOST) + GAIN_STOPS * STOP - light_of(photo), open = photo.aperture < most ? photo.aperture : most;

	open = open < glass->widest ? glass->widest : open;
	if (at_once || !glass->open || open - glass->open > THIRD || glass->open - open > THIRD)	/* the light always changes a little */
		glass->open = open;
}

/* Before a photo: live view goes on until the lens has the photo's aperture. */
static void aperture_wait(struct live *l, const struct live_wish *w)
{
	unsigned int begin = now_us();
	int off, open;

	if (!(shared->able & ABLE_APERTURE))
		return;
	open = strobe_photo.planned ? strobe_photo.x.aperture : live_decide(l, w, &off).aperture;
	glass->open = open < glass->widest ? glass->widest : open;
	while (glass->steady != glass->open && now_us() - begin < 500000)
		live_step(l);
	l->aperture = glass->aperture;
	if (glass->steady != glass->open)
		printf("the lens is not ready: %d of %d\n", glass->aperture, glass->open);
}

static void tell(struct live *l)
{
	volatile struct live_state *s = &shared->state;
	struct exposure e = live_decide(l, &l->wish, &l->meter.off);
	int dark = light_of(e) + l->aperture - l->meter.light, lighter = l->copy[1];
	unsigned int bars[LIVE_BARS] = { 0 };
	int off;

	aperture_follow(e, 0);
	dark = dark < THIRD ? 0 : dark > LIVE_LIGHTER ? LIVE_LIGHTER : dark;
	if (!dark || abs(dark - lighter) > STOP / 8)	/* the light always changes a little */
		l->copy[1] = lighter = dark;
	s->exposure_us = l->meter.sensor.time;
	s->iso = ISO(l->meter.light - stops(l->meter.sensor.time) + lighter);
	s->aperture = aperture_name(l->aperture);
	if (strobe_would(l, &l->wish, e)) {	/* the subject gets what it needs from the flash */
		e = strobe_exposure(&l->wish, l->meter.need, shared, &off);
		l->meter.off = l->wish.brighter * THIRD;
	}
	s->photo_us = amount(e.time);
	s->photo_iso = ISO(e.gain);
	s->photo_aperture = aperture_name(e.aperture);
	s->off = thirds(l->meter.off);
	if (!l->meter.tries) {
		s->white_red = l->meter.found.red;
		s->white_blue = l->meter.found.blue;
		__sync_synchronize();
		s->white_measured = l->meter.number;
	}
	s->settled = l->meter.settled;
	s->moving = l->meter.scene.moving;
	s->backlit = l->meter.scene.backlit;
	for (int i = 0; i < LIVE_BARS; i++)
		bars[tone_with(i * 64 + 32, lighter) / 64] += l->meter.bars[i];
	for (int i = 0; i < LIVE_BARS; i++)
		s->bars[i] = bars[i];
}

/* While the photo waits for the last one's place. A process that ended without leaving it is found by queue_step(). */
static int place_free(void)
{
	queue_step(&queue, shared);
	return queue_free(&queue);
}

static void times_say(struct times *t, unsigned int developed)
{
	if (t->open)
		printf("times: order %u, light %u, dark %u, live view %u, developed %u; raw picture %u, its process began in %u us, live view %u us after a sync\n", t->order / 1000, (t->light - t->order) / 1000, (t->dark - t->order) / 1000, (t->view - t->order) / 1000, developed ? (developed - t->order) / 1000 : 0, (t->read - t->order) / 1000, t->file, t->sync);
	t->open = 0;
}

/* Says when everything of the last photo happened, as soon as all is over. */
static void times_tell(const struct live *l)
{
	if (!times.open)
		return;
	if (!times.view && l->corrected != times.since)
		times.view = now_us() | 1;
	if (!times.view || photo_develops())
		return;
	times_say(&times, photo_times.developed);
}

/* For photo_take(): which photo is developed behind this one */
static void photo_choose(struct development *d, int failed)
{
	d->photo = failed ? 0 : taking.number;
	if (!failed)
		ring_choose(&queue, &ring, d, taking.parts || taking.photo.range >= RANGE_HDR || strobe_photo.fires);
}

static void photo_over(const struct development *d, int failed)
{
	ring_over(&queue, &ring, d, failed);
	if (d->photo == followed.number && followed.open)
		times_say(&followed, now_us());
	else if (!d->last && d->photo)
		printf("photo %u developed at %x%s\n", d->photo, d->picture, failed ? ": NO" : "");
}

/* The next photo can begin before the last one is developed, but not one of three for HDR. The flash waits in main(). */
static int photo_waits(unsigned int next, int parts)
{
	const volatile struct live_wish *w = &shared->photo[next % LIVE_PHOTOS];

	return photo_develops() && !(queue.ring && !parts && w->range < RANGE_HDR && photo_may_follow());
}

/* Whether there is a place for the next photo. Without "ring" it becomes free while live view shows its pictures. */
static int photo_has_room(unsigned int next)
{
	const volatile struct live_wish *w = &shared->photo[next % LIVE_PHOTOS];

	if (!queue.ring)
		return queue_ready(&queue, taking.photo.raw);
	return !ring_full(&queue) && (w->range < RANGE_HDR || ring_place(&queue, &ring, next) >= 0);
}

/* Develops a photo that waits for it, if that is due. Returns 1 if live view was stopped for it. The lens needs live view's pictures while it looks for the focus, and who holds the button half way takes a photo soon. So this waits then, 2 s at most. */
static int photo_later(struct live *l, const struct photo_lists *lists)
{
	struct development d;

	if (photo_develops() || ((glass->searching || (trigger.half && !ring_full(&queue))) && now_us() - ring.since < 2000000) || !ring_later(&queue, &ring, &d))
		return 0;
	ring_begins(&ring, &d);
	develop_between(l, lists, &d);
	return 1;
}

/* Called just before a photo is taken, when all is known about it but the picture. With the flash after it */
static void taking_begin(void)
{
	static volatile int *answers;	/* each process has its own: one that is late must not take the next photo for its own */
	static unsigned int count;
	volatile struct place *place = taking.parts ? 0 : queue_next(&queue);

	if (!answers)
		answers = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	photo_file.done = answers + count++ % 64;
	*photo_file.done = 0;
	use_cores(file_cores);
	taking.process = fork();
	if (taking.process >= 0)
		setpgid(taking.process, taking.process);	/* a group with all that it starts, for queue_order(). Whoever comes first does it, this one or the new one */
	if (!taking.process) {
		while (!*photo_file.done)
			sleep_while(photo_file.done, 0);
		__sync_synchronize();
		picture_at = *photo_file.done;
		exit(picture_at == PHOTO_FAILED ? 1 : taking.parts ? hdr_deliver() : deliver(taking.number, &taking.details, &taking.photo, place));
	}
	use_cores(8);
}

/* A photo waits while the lens looks for the focus, and before that until the lens has heard that it should: the service writes the wish first and then asks for the photo.
 * The number first: finder_turn() sets "searching" and then the number, so whoever sees the new number sees the search, too. */
static int focus_awaited(void)
{
	__sync_synchronize();
	if ((shared->able & ABLE_FOCUS) && shared->state.focus_number != shared->wish.focus_start)
		return 1;
	__sync_synchronize();
	return glass->searching;
}

/*
 * SIGTERM: live view stops as if nobody looked any more, the files of all photos get ready, the lens goes to sleep.
 * It is asked for between the photos and interrupts nothing, or a sleep that times the shutter would be too short. "killall serve" also reaches the other processes, which wait for this one to end them.
 */
static int ending(void)
{
	unsigned long waits[2] = { 0 };

	return !syscall(__NR_rt_sigpending, waits, 8) && waits[0] >> (SIGTERM - 1) & 1;
}

int main(int argc, char **argv)
{
	unsigned int heard = 0, seen = 0, asked = 0, number = 0, since = 0, wished = 0, wanted = 0, faces = 0, between = BETWEEN, ordered = 0, later, orders[LIVE_PHOTOS] = { 0 };	/* orders: when this saw them */
	static struct photo_lists lists;
	static struct live l;
	static struct live_wish wish, photo;
	int running = 0, status;
	int parts = 0;	/* photos still to take for the one that is wanted: hdr.h */
	int flash = STROBE_OFF, tried = 0, again, others[4], count = 0;
	static const unsigned long term[2] = { 1ul << (SIGTERM - 1) };

	if (argc > 2 && !strncmp(argv[argc - 1], "ring=", 5))
		queue.ring = strtoul(argv[--argc] + 5, 0, 10) == 1;
	if (argc > 2 && !strncmp(argv[argc - 1], "together=", 9))
		photo_together = strtoul(argv[--argc] + 9, 0, 10) & TOGETHER_ALL;
	if (argc > 2 && !strncmp(argv[argc - 1], "cores=", 6))
		file_cores = strtoul(argv[--argc] + 6, 0, 10) & 15;
	if (!file_cores)
		return 2;
	if (argc > 2 && !strncmp(argv[argc - 1], "shutter=", 8)) {	/* for tries on the camera, see SHUTTER_PROVED */
		shutter_longest = strtoul(argv[--argc] + 8, 0, 10);
		if (shutter_longest > SHUTTER_MOST)
			return 2;
	}
	if (argc > 2 && !strcmp(argv[argc - 1], "focus=hasty")) {	/* for tries on the camera, see focus_hasty */
		focus_hasty = 1;
		argc--;
	}
	if (argc > 2 && !strncmp(argv[argc - 1], "flash=", 6))
		flash = strobe_argument(argv[--argc]);
	if (argc < 2 || argc > 3 || strlen(argv[1]) > 150 || flash < 0)
		return 2;
	if (argc > 2)
		between = strtoul(argv[2], 0, 10);
	photo_prepare(&lists, argv[1]);
	live_prepare(0);
	folder_prepare(!!lists.shutter.count);
	l.automatic = 1;
	l.lens = (const struct live_shared *)shared;
	l.aperture = aperture_stops(shared->widest);
	l.copy = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	glass = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	glass->resting = 1;
	strobe = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	strobe->allowed = flash;
	if (flash >= STROBE_LOW && lists.shutter.count)
		shared->able |= ABLE_FLASH;
	queue_begin(&queue);
	if (queue.ring)
		photo_file.over = photo_over;
	trigger_begin(shared);
	syscall(__NR_rt_sigprocmask, SIG_BLOCK, term, 0, 8);
	if (!(others[count++] = fork()))
		copier(l.copy);
	syscall(__NR_setpriority, 0 /* PRIO_PROCESS */, others[0], -10);	/* each picture of live view and each search for the focus waits for it, so it goes before the files and the apps */
	if (!(others[count++] = fork()))
		glass_work((struct glass *)glass, shared);
	if (!(others[count++] = fork()))
		looker();
	if (flash && !(others[count++] = fork()))
		strobe_work(shared);
	use_cores(8);
	follow_first();
	for (;;) {
		trigger_step();
		if (glass->aperture && glass->aperture != l.aperture)
			live_aperture(&l, glass->aperture);
		l.hold_light = glass->searching;
		if (wishes_read(shared, &wish, &heard)) {
			live_wishes(&l, &wish);
			if (shared->state.face_main)	/* the metering knows nothing about it now */
				faces = ~0u;
			aperture_follow(live_decide(&l, &wish, &l.meter.off), 1);
		}
		if (shared->state.faces_looked != faces) {
			faces = shared->state.faces_looked;
			people_meter(&l.meter.zones, wish, &shared->state);
		}
		if (shared->wanted != seen && !ending()) {
			seen = shared->wanted;
			asked = now_us();
			if (!running) {
				live_begin(&l);
				keep_alive(&l, &lists, 1);
			}
			glass->resting = parts > 0;
			running = 1;
		}
		shutter_release();
		strobe->busy = shutter_holds;
		status = 1;
		if (saving < 0 || (saving && waitpid(saving, &status, WNOHANG))) {
			saving = 0;
			if (status) {	/* without this part there is no photo */
				parts = 0;
				hdr_end();
				shared->photo_taken = number;
				queue_add(&queue, 0);
			}
		}
		queue_step(&queue, shared);
		if (!running) {
			if (ending())
				break;
			usleep(10000);
			continue;
		}
		if (now_us() - asked > 2000000 && queue.done == queue.taken && !saving && !parts && !photo_develops()) {
			glass->resting = 1;
			live_stop(&l);
			running = 0;
			printf("rests: %u pictures taken, %u corrected, %u not converted\n", l.taken, l.corrected, l.meter.failed);
			continue;
		}
		keep_alive(&l, &lists, 0);
		if (live_step(&l))
			tell(&l);
		times_tell(&l);
		if (flash == STROBE_SIGNAL && l.corrected > 100 && !tried++)
			strobe_try(&l, shared);
		later = (shared->photo_wanted == number && !parts && !trigger_in_row()) ||	/* without a next photo nobody may ask for its place: the file before would leave it, with a copy */
			(shared->photo_wanted != number && !parts && l.corrected - wished < SEARCH_LONGEST && focus_awaited()) ||
			saving || photo_waits(number + !parts, parts) || !photo_has_room(number + !parts) || l.corrected < 20 || l.corrected - since < between;
		if (!later && !parts && shared->photo_wanted == number)
			trigger_row();
		for (; ordered != shared->photo_wanted; ordered++)	/* the next one can come before the last one is taken */
			orders[(ordered + 1) % LIVE_PHOTOS] = now_us();
		if (shared->photo_wanted == number)
			wished = l.corrected;
		wanted = orders[(number + !parts) % LIVE_PHOTOS];
		if (queue.ring)
			ring_step(&queue, &ring);
		if (queue.ring && (shared->photo_wanted == number || ring_full(&queue)) && !parts && !saving && l.corrected - since >= between && photo_later(&l, &lists))	/* if a photo is wanted, this can be done behind it */
			since = l.corrected;
		if (later || (shared->photo_wanted == number && !parts) || (!parts && l.corrected - wished < SEARCH_LONGEST && focus_awaited()) ||
		    (!parts && strobe_awaited(&l, (const struct live_wish *)&shared->photo[(number + 1) % LIVE_PHOTOS], shared, now_us() - wanted))) {
			unsigned int rest = photo_free(&l);

			if (rest > 100)	/* the rest of Android needs this core, too. A picture waits at most this long for its next stage */
				usleep(rest < 1000 ? rest : 1000);
			continue;
		}
		number += !parts;
		__sync_synchronize();
		for (unsigned int i = 0; i < sizeof(photo) / 4; i++)
			((unsigned int *)&photo)[i] = ((const volatile unsigned int *)&shared->photo[number % LIVE_PHOTOS])[i];
		if (photo.raw && photo.range >= RANGE_HDR)	/* three raw pictures do not make one */
			photo.range = RANGE_OFF;
		if (!parts)
			parts = hdr_begin(photo.range, l.meter.bars);
		hdr.left = --parts;
		printf("photo %u waited %u ms\n", number, (now_us() - wanted) / 1000);
		shared->photo_began = number;
		wake(&shared->newest);	/* whoever waits for a picture waits no longer */
		strobe_plan(&l, &photo, shared);
		while (strobe_photo.planned && queue.ring && (photo_develops() || ring_place(&queue, &ring, number) < 0)) {
			live_step(&l);
			queue_step(&queue, shared);
		}
		aperture_wait(&l, &photo);
		glass->resting = 1;
		if (strobe_photo.planned && !strobe_before(&l, &photo, shared)) {	/* without the flash it has another aperture */
			glass->resting = 0;
			aperture_wait(&l, &photo);
			glass->resting = 1;
		}
		if (photo_develops())
			followed = times;
		times.open = 0;
		photo_stop(&l, &lists, &photo, &taking.details);
		taking.number = number;
		taking.photo = photo;
		taking.parts = parts;
		taking.process = 0;
		photo_file.begin = taking_begin;
		photo_file.free = queue.ring ? 0 : place_free;
		photo_file.choose = queue.ring ? photo_choose : 0;
		photo_raw = queue.ring ? ring_raw(number) : RAW_AT;
		photo_beside = 1;
		status = photo_take_automatic(&l, &lists, &photo, &taking.details) & 3;	/* if the development still runs, its process hears how it ends */
		photo_beside = 0;
		photo_file.free = 0;
		photo_file.choose = 0;
		photo_file.begin = 0;
		again = strobe_after(&l, status & 1);
		if (!taking.process && !status && !again) {
			taking_begin();
			*photo_file.done = queue.ring ? (int)spot_at[ring_has(&ring, number)] : PICTURE;
			wake(photo_file.done);
		} else if (taking.process > 0 && (status || again)) {
			waitpid(taking.process, 0, 0);	/* it ends at once, and the next photo does not wait for it */
		}
		if (strobe->broken) {
			strobe_give_up(shared);
			lists.shutter.count = 0;	/* and so the electronic curtains */
		}
		if (again) {	/* the same photo */
			number--;
			since = l.corrected;
			live_after_photo(&l);
			glass->resting = 0;
			continue;
		}
		if (!status && parts) {	/* it stays where it is until its process ends */
			saving = taking.process;
		} else {
			shared->photo_taken = number;
			queue_add(&queue, status ? 0 : taking.process);
			parts = 0;
			hdr_end();	/* the new process has its own hold on the other two */
		}
		since = wished = times.since = l.corrected;
		times.number = number;
		times.light = photo_times.light;
		times.dark = photo_times.dark;
		times.read = photo_times.read;
		times.file = photo_times.file;
		times.sync = photo_times.sync;
		times.order = wanted;
		times.view = 0;
		times.open = 1;
		live_after_photo(&l);
		glass->resting = parts > 0;	/* all photos for HDR with the same focus */
	}
	glass->leaving = 1;
	for (since = now_us(); !glass->left && now_us() - since < 6000000;)
		usleep(10000);
	printf("the lens %s\n", glass->left == 1 ? "sleeps" : glass->left == 3 ? "is not there" : "does not sleep");
	while (count)
		kill(others[--count], SIGKILL);
	return 0;
}
