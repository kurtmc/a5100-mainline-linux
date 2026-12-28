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
	fd = open(FOLDER "/live", O_RDWR | O_CREAT | O_TRUNC, 0666);
	if (fd < 0 || syscall(__NR_fchmod, fd, 0666) || ftruncate(fd, size))
		stop("no room for the shared pictures", errno, 0);
	shared = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (shared == MAP_FAILED)
		stop("cannot map the shared pictures", 0, 0);
	shared->width = 640; shared->height = 360;
	shared->shape_width = shared->photo_width = WIDTH; shared->shape_height = shared->photo_height = HEIGHT;
	__sync_synchronize();
	shared->magic = LIVE_MAGIC;
}

static void copier(volatile int *copy)
{
	use_cores(7);
	for (;; usleep(*copy ? 0 : 1000)) {
		unsigned int next = shared->newest + 1;

		if (!*copy)
			continue;
		__sync_synchronize();
		copy_lines((unsigned int *)((char *)shared + LIVE_START + next % LIVE_PICTURES * COLOUR_SIZE), small_picture, COLOUR_SIZE);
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
	for (;;) {
		if (shared->wanted != seen) {
			seen = shared->wanted;
			asked = now_us();
			if (!running)
				live_begin(&l);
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
		if (live_step(&l)) {
			struct light now = light_split(l.meter.light, 14, STEADY, LIVE_MOST);

			shared->exposure_us = now.time;
			shared->iso = now.gain * 100 / GAIN_1;
		}
		if (shared->photo_wanted == number || saving || l.corrected < 20)
			continue;
		number = shared->photo_wanted;
		live_stop(&l);
		status = photo_take_automatic(&l, &lists, &details);
		if (status & 3)
			shared->photo_error = number;
		else if (!(saving = fork()))
			exit(deliver(&details));
		live_begin(&l);
	}
}
