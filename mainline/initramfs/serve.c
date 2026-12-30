/*
 * serve LISTS: the camera for Android. Nothing of it appears on the screen, Android's camera service (mainline/android/camera/service.cc) takes the pictures from the folder in shared.h.
 * Live view runs while somebody asks for pictures. LISTS is a directory with the files of tools/still_replay.py, for full-size photos.
 *
 * Five processes: this one follows the sensor on a core of its own, the second copies the small pictures out of the hardware's slow memory, the third works the lens (glass.h), the fourth looks for faces (people.h), and one more makes each photo's file.
 */
#include "photo.h"
#include "glass.h"
#include "people.h"
#include "follow.h"

#define FOLDER "/dev/a5100"
#define LIVE_LIGHTER	(4 * STOP)	/* more than that shows nothing but noise */
#define FACES_EVERY 250000	/* us of rest between two looks for faces. A look takes a few hundredths of a second */

static volatile struct live_shared *shared;
static volatile struct glass *glass;

static void folder_prepare(int shutter)
{
	unsigned int size = (LIVE_START + COLOUR_SIZE * LIVE_PICTURES + 4095) & ~4095u;
	int fd;

	mkdir(FOLDER, 0755);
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
		tone_make(&tone, made = steps);
	tone_words(picture, COLOUR_SIZE / 4, &tone);
}

static void copier(volatile int *copy)
{
	unsigned int *to, ready;
	const volatile unsigned int *cached = picture_cached(COLOUR, COLOUR_SIZE);
	struct place places[WINDOWS];
	struct live_face one = { 0 };
	int lighter;

	use_cores(7);
	for (;; usleep(*copy ? 0 : 1000)) {
		unsigned int next = shared->newest + 1, count;

		if (!*copy)
			continue;
		__sync_synchronize();
		ready = now_us();
		to = (unsigned int *)((char *)shared + LIVE_START + next % LIVE_PICTURES * COLOUR_SIZE);
		copy_lines(to, cached && !picture_fresh(COLOUR, COLOUR_SIZE) ? cached : small_picture, COLOUR_SIZE);
		lighter = copy[1];
		__sync_synchronize();
		if (!lighter)
			shared->newest = next;
		*copy = 0;
		follow(to);
		if (!glass->searching)	/* one search looks at one thing */
			one = shared->state.lock ? *(const struct live_face *)&shared->state.locked : place_parts(&shared->wish) && shared->state.face_main ? *(const struct live_face *)&shared->state.face[shared->state.face_main - 1] : (struct live_face){ 0 };
		count = places_wished(&shared->wish, &one, places);
		sharpness(to, places, count, glass->sharp);
		glass->places = one.size ? ONE : count;
		if (lighter) {
			copy_lighter(to, lighter);
			__sync_synchronize();
			shared->newest = next;
		}
		glass->picture_at = ready;
		__sync_synchronize();
		glass->picture = next;
	}
}

/* Looks for faces. Whatever else there is to do goes first. */
static void looker(void)
{
	static struct face_finder finder;
	unsigned int missed = 0, last = 0, spent = 0, looks = 0;

	use_cores(7);
	syscall(__NR_setpriority, 0 /* PRIO_PROCESS */, 0, 15);
	faces_prepare(&finder);
	for (;; usleep(FACES_EVERY)) {
		struct live_wish wish = *(const struct live_wish *)&shared->wish;
		struct live_face face[LIVE_FACES];
		unsigned int number = shared->newest, begin = now_us(), n;

		if (!wish.faces || wish.closer > 1) {	/* or it is only a part of the picture */
			people_forget(&shared->state);
			continue;
		}
		if (number == last || glass->resting || glass->searching)	/* there is no new picture, or it is not sharp */
			continue;
		last = number;
		faces_read(&finder, (const unsigned int *)((const char *)shared + LIVE_START + number % LIVE_PICTURES * 640 * 360 * 2));
		if (shared->newest - number >= LIVE_PICTURES - 1)	/* a new one was written over it meanwhile */
			continue;
		n = faces_find(&finder, face);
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
	const volatile unsigned int *p = picture_cached(PICTURE, PICTURE_SIZE);

	use_cores(7);
	if (!p || picture_fresh(PICTURE, PICTURE_SIZE))
		p = picture_memory(PICTURE, (PICTURE_SIZE + 4095) & ~4095u);
	hdr_keep(p);
	return 0;
}

static int deliver(const struct exif *e, const struct live_wish *w)
{
	unsigned char *file = room(JPEG_ROOM);
	unsigned int begin = now_us(), size, at = 0;
	int fd;

	use_cores(7);
	size = picture_jpeg(file, JPEG_ROOM, w->quality ? w->quality : 95, e, w->lines == LINES_16_9 ? w->lines : HEIGHT, w->half == 1);
	fd = open(FOLDER "/new", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	for (int n; at < size && (n = write(fd, file + at, size - at)) > 0;)
		at += n;
	close(fd);
	printf("photo: %u of %u bytes, made in %u ms\n", at, size, (now_us() - begin) / 1000);
	return !size || at < size || syscall(__NR_rename, FOLDER "/new", FOLDER "/photo.jpg");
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
	if (now_us() - since < 500000)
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
	open = live_decide(l, w, &off).aperture;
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

	aperture_follow(e, 0);
	dark = dark < THIRD ? 0 : dark > LIVE_LIGHTER ? LIVE_LIGHTER : dark;
	if (!dark || abs(dark - lighter) > STOP / 8)	/* the light always changes a little */
		l->copy[1] = lighter = dark;
	s->exposure_us = l->meter.sensor.time;
	s->iso = ISO(l->meter.light - stops(l->meter.sensor.time) + lighter);
	s->aperture = aperture_name(l->aperture);
	s->photo_us = amount(e.time);
	s->photo_iso = ISO(e.gain);
	s->photo_aperture = aperture_name(e.aperture);
	s->off = thirds(l->meter.off);
	s->settled = l->meter.settled;
	for (int i = 0; i < LIVE_BARS; i++)
		bars[tone_with(i * 64 + 32, lighter) / 64] += l->meter.bars[i];
	for (int i = 0; i < LIVE_BARS; i++)
		s->bars[i] = bars[i];
}

int main(int argc, char **argv)
{
	unsigned int heard = 0, seen = 0, asked = 0, number = 0, faces = 0;
	static struct photo_lists lists;
	static struct exif details;
	static struct live l;
	static struct live_wish wish, photo;
	int running = 0, saving = 0, status;
	int parts = 0;	/* photos still to take for the one that is wanted: hdr.h */

	if (argc != 2 || strlen(argv[1]) > 150)
		return 2;
	photo_prepare(&lists, argv[1]);
	live_prepare(0);
	folder_prepare(!!lists.shutter.count);
	l.automatic = 1;
	l.lens = (const struct live_shared *)shared;
	l.aperture = aperture_stops(shared->widest);
	l.copy = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	glass = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	glass->resting = 1;
	if (!fork())
		copier(l.copy);
	if (!fork())
		glass_work((struct glass *)glass, shared);
	if (!fork())
		looker();
	use_cores(8);
	follow_first();
	for (;;) {
		if (glass->aperture && glass->aperture != l.aperture)
			live_aperture(&l, glass->aperture);
		l.hold_light = glass->searching;
		if (wishes_read(shared, &wish, &heard)) {
			live_wishes(&l, &wish);
			if (shared->state.face_main)	/* those weights know nothing about it */
				faces = ~0u;
			aperture_follow(live_decide(&l, &wish, &l.meter.off), 1);
		}
		if (shared->state.faces_looked != faces) {
			faces = shared->state.faces_looked;
			weights_make(l.meter.weight, &wish);
			if (shared->state.face_main && wish.metering == METER_ALL)
				people_weigh(l.meter.weight, (const struct live_face *)&shared->state.face[shared->state.face_main - 1]);
		}
		if (shared->wanted != seen) {
			seen = shared->wanted;
			asked = now_us();
			if (!running) {
				live_begin(&l);
				keep_alive(&l, &lists, 1);
			}
			glass->resting = 0;
			running = 1;
		}
		shutter_release();
		if (saving && waitpid(saving, &status, WNOHANG)) {
			if (status)
				shared->photo_error = number;
			else if (!parts)
				shared->photo_done = number;
			if (status || !parts)
				parts = 0, hdr_end();
			saving = 0;
		}
		if (!running) {
			usleep(10000);
			continue;
		}
		if (now_us() - asked > 2000000 && !saving) {
			glass->resting = 1;
			live_stop(&l);
			running = 0;
			printf("rests: %u pictures taken, %u corrected, %u not converted\n", l.taken, l.corrected, l.meter.failed);
			continue;
		}
		keep_alive(&l, &lists, 0);
		if (live_step(&l))
			tell(&l);
		if ((shared->photo_wanted == number && !parts) || saving || l.corrected < 20) {
			unsigned int rest = cycle_free(&l.c);

			if (rest > 100)	/* the rest of Android needs this core, too. A picture waits at most this long for its next stage */
				usleep(rest < 1000 ? rest : 1000);
			continue;
		}
		number = shared->photo_wanted;
		__sync_synchronize();
		for (unsigned int i = 0; i < sizeof(photo) / 4; i++)
			((unsigned int *)&photo)[i] = ((const volatile unsigned int *)&shared->photo)[i];
		if (!parts)
			parts = hdr_begin(photo.range, l.meter.bars);
		hdr.left = --parts;
		aperture_wait(&l, &photo);
		glass->resting = 1;
		live_stop(&l);
		status = photo_take_automatic(&l, &lists, &photo, &details);
		if (status & 3)
			shared->photo_error = number, parts = 0;
		else if (use_cores(15), !(saving = fork()))	/* on this core the new process would never get a turn */
			exit(parts ? hdr_deliver() : deliver(&details, &photo));
		use_cores(8);
		live_begin(&l);
		glass->resting = parts > 0;	/* all photos for HDR with the same focus */
	}
}
