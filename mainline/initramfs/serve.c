/*
 * serve LISTS: the camera for Android. Nothing of it appears on the screen, Android's camera service (mainline/android/camera/service.cc) takes the pictures from the folder in shared.h.
 * Live view runs while somebody asks for pictures. LISTS is a directory with the files of tools/still_replay.py, for full-size photos.
 *
 * Three processes: this one follows the sensor on a core of its own, the second copies the small pictures out of the hardware's slow memory, and a third one makes each photo's file.
 */
#include "photo.h"
#include "../android/camera/shared.h"

#define FOLDER "/dev/a5100"

static volatile struct live_shared *shared;

static void folder_prepare(void)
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
	shared->shape_width = shared->photo_width = WIDTH; shared->shape_height = shared->photo_height = HEIGHT;
	__sync_synchronize();
	shared->magic = LIVE_MAGIC;
}

static void copier(volatile int *copy)
{
	const volatile unsigned int *cached = picture_cached(COLOUR, COLOUR_SIZE);

	use_cores(7);
	for (;; usleep(*copy ? 0 : 1000)) {
		unsigned int next = shared->newest + 1;

		if (!*copy)
			continue;
		__sync_synchronize();
		copy_lines((unsigned int *)((char *)shared + LIVE_START + next % LIVE_PICTURES * COLOUR_SIZE), cached && !picture_fresh(COLOUR, COLOUR_SIZE) ? cached : small_picture, COLOUR_SIZE);
		__sync_synchronize();
		shared->newest = next;
		*copy = 0;
	}
}

static int deliver(const struct exif *e)
{
	unsigned char *file = room(JPEG_ROOM);
	unsigned int begin = now_us(), size, at = 0;
	int fd;

	use_cores(7);
	size = picture_jpeg(file, JPEG_ROOM, 95, e);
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
	live_stop(l);
	printf("photo mode and back: %d\n", photo_take_automatic(l, lists, &unused));	/* sets everything. Setting up the engine again, or a new start of live view, did not help */
	live_begin(l);
	since = now_us();
}

int main(int argc, char **argv)
{
	unsigned int seen = 0, asked = 0, number = 0;
	static struct photo_lists lists;
	static struct exif details;
	static struct live l;
	int running = 0, saving = 0, status;

	if (argc != 2 || strlen(argv[1]) > 150)
		return 2;
	photo_prepare(&lists, argv[1]);
	live_prepare(0);
	folder_prepare();
	l.automatic = 1;
	l.copy = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (!fork())
		copier(l.copy);
	use_cores(8);
	follow_first();
	for (;;) {
		if (shared->wanted != seen) {
			seen = shared->wanted;
			asked = now_us();
			if (!running) {
				live_begin(&l);
				keep_alive(&l, &lists, 1);
			}
			running = 1;
		}
		if (saving && waitpid(saving, &status, WNOHANG)) {
			if (status)
				shared->photo_error = number;
			else
				shared->photo_done = number;
			saving = 0;
		}
		if (!running) {
			usleep(10000);
			continue;
		}
		if (now_us() - asked > 2000000 && !saving) {
			live_stop(&l);
			running = 0;
			printf("rests: %u pictures taken, %u corrected, %u not converted\n", l.taken, l.corrected, l.meter.failed);
			continue;
		}
		keep_alive(&l, &lists, 0);
		if (live_step(&l)) {
			struct light now = light_split(l.meter.light, 14, STEADY, LIVE_MOST);

			shared->exposure_us = now.time;
			shared->iso = now.gain * 100 / GAIN_1;
		}
		if (shared->photo_wanted == number || saving || l.corrected < 20) {
			unsigned int rest = cycle_free(&l.c);

			if (rest > 100)	/* the rest of Android needs this core, too. A picture waits at most this long for its next stage */
				usleep(rest < 1000 ? rest : 1000);
			continue;
		}
		number = shared->photo_wanted;
		live_stop(&l);
		status = photo_take_automatic(&l, &lists, &details);
		if (status & 3)
			shared->photo_error = number;
		else if (use_cores(15), !(saving = fork()))	/* on this core the new process would never get a turn */
			exit(deliver(&details));
		use_cores(8);
		live_begin(&l);
	}
}
