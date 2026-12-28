/*
 * photo DIR SECONDS [EVERY [LISTS]]: a small camera. Shows live view, and when the shutter button is pressed all the way it takes a photo and saves it as DIR/LNX_0001.JPG, or the next free number. It never replaces a file.
 * With LISTS, a directory with the files of tools/still_replay.py, the photo is 6000x4000 (still.h). Without, it is what the screen shows, 640x360 (convert.h).
 * Exposure and white balance are automatic (light.h, white.h). EVERY takes a photo every so many seconds without the button, for tests, 0 does not. Ends after SECONDS.
 *
 * A second process makes the file. The screen keeps a small picture as long as that takes, live view goes on after a full-size photo. A press during the 0.4 s that such a photo takes does not count, one while its file is being saved does.
 */
#include "liveview.h"
#include "still.h"

#define BUTTONS		0xf2910010	/* the pins of GPIO bank 0 */
#define SHUTTER		(1u << 13)	/* 0 while the button is pressed all the way */
#define QUALITY		95
#define HOLD_US		700000		/* the picture stays on the screen at least this long */

struct photo_lists { struct list capture, develop, back; };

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
	p->develop = list_from(dir, "develop.ops");
	p->back = list_from(dir, "back.ops");
	snprintf(path, sizeof(path), "%s/table.bin", dir);
	if (load_file(TABLE, path) != 3 * 0x2760)
		stop("the table for the development is not complete", 0, 0);
}

/* Take a photo and develop it, while live view rests. A second process keeps the last picture on the screen. Then live view can begin again, also after an error. Returns 0, or which step failed: 1 capture, 2 develop, 4 back. */
static int photo_take(struct live *l, const struct photo_lists *p)
{
	static volatile int *busy;
	int child, status, failed;

	if (!busy)
		busy = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	*busy = 1;
	child = fork();
	if (!child) {
		use_cores(7);
		while (*busy)
			live_show(l);
		_exit(0);
	}
	request();
	failed = play(&p->capture) ? 1 : play(&p->develop) ? 2 : 0;
	if (play(&p->back))
		failed |= 4;
	*busy = 0;
	if (child > 0)
		waitpid(child, &status, 0);
	return failed;
}

/* Save a file under the next free name. Returns 0 if all of it is on the card. */
static int save(const char *dir, const unsigned char *file, unsigned int size, unsigned int made_in)
{
	unsigned int begin = now_us();
	char name[200];
	int fd = -1;

	for (int n = 1; n < 10000 && fd < 0; n++) {
		snprintf(name, sizeof(name), "%s/LNX_%04d.JPG", dir, n);
		fd = open(name, O_WRONLY | O_CREAT | O_EXCL | O_SYNC, 0644);
		if (fd < 0 && errno != EEXIST)
			break;
	}
	if (fd < 0 || !size) {
		printf("cannot save %s: error %d, size %u\n", name, errno, size);
		return 1;
	}
	for (unsigned int at = 0; at < size;) {
		int n = write(fd, file + at, size - at);

		if (n <= 0) {
			printf("%s is not complete: error %d after %u of %u bytes\n", name, errno, at, size);
			return 1;
		}
		at += n;
	}
	if (close(fd))
		return 1;
	printf("saved %s, %u bytes, JPEG made in %u ms, written in %u ms\n", name, size, made_in / 1000, (now_us() - begin) / 1000);
	return 0;
}

static int save_small(const char *dir, const struct exif *e)
{
	static unsigned char uyvy[COLOUR_SIZE], file[COLOUR_SIZE];
	unsigned int begin = now_us(), size;
	const unsigned char *p = mmap(0, COLOUR_SIZE, PROT_READ, MAP_SHARED, open(MEM, O_RDONLY | O_SYNC, 0), COLOUR);

	if (p == MAP_FAILED)
		return 1;
	for (unsigned int i = 0; i < COLOUR_SIZE; i += 4)
		*(unsigned int *)(uyvy + i) = *(const volatile unsigned int *)(p + i);
	size = jpeg_write(file, sizeof(file), uyvy, 640, 360, QUALITY, e);
	return save(dir, file, size, now_us() - begin);
}

static int save_full(const char *dir, const struct exif *e)
{
	unsigned char *file = room(JPEG_ROOM);
	unsigned int begin = now_us(), size;

	use_cores(7);	/* the fourth one runs live view */
	size = picture_jpeg(file, JPEG_ROOM, QUALITY, e);
	return save(dir, file, size, now_us() - begin);
}

/* A photo of what the screen shows. Returns 0 if it is saved. */
static int take_small(struct live *l, const char *dir, const struct exif *e)
{
	unsigned int begin = now_us();
	int status, child;

	convert_start(l->shown, SCALER_B, 0);
	while (!CONVERTED() && now_us() - begin < 100000)
		live_show(l);
	begin = now_us() - begin;
	status = !!CONVERTED();
	convert_end(SCALER_B, status);
	if (!status) {
		printf("no colour picture after %u us\n", begin);
		return 1;
	}
	child = fork();
	if (!child)
		exit(save_small(dir, e));
	while (child > 0 && !waitpid(child, &status, WNOHANG))
		live_show(l);
	return status;
}

int main(int argc, char **argv)
{
	unsigned int seconds = argc > 2 ? strtoul(argv[2], 0, 10) : 0, every = argc > 3 ? strtoul(argv[3], 0, 10) : 0, begin, last, photos = 0, failed = 0;
	int was_pressed = 1, wanted = 0, full = argc > 4, saving = 0, status;	/* a button that is held from the start does not count */
	static struct photo_lists lists;
	static struct exif details;
	struct light light;
	static struct live l;

	if (!seconds || seconds > 3600 || strlen(argv[1]) > 150 || (full && strlen(argv[4]) > 150))
		return 2;
	if (full) {
		photo_prepare(&lists, argv[4]);
		use_cores(8);
	}
	live_prepare();
	l.automatic = 1;
	live_begin(&l);
	begin = last = now_us();
	while (saving || (now_us() - begin) / 1000 < seconds * 1000) {
		int pressed = !(rd(BUTTONS) & SHUTTER);
		unsigned int picture;

		wanted |= (pressed && !was_pressed) || (every && now_us() - last > every * 1000000);
		was_pressed = pressed;
		picture = live_step(&l);
		if (saving && waitpid(saving, &status, WNOHANG)) {
			photos += !status;
			failed += !!status;
			saving = 0;
		}
		if (!wanted || !picture || saving || (now_us() - begin) / 1000 >= seconds * 1000)
			continue;
		wanted = 0;
		live_stop(&l);
		last = now_us();
		light = full ? photo_light(&lists.capture, l.meter.wanted ? l.meter.wanted : l.meter.light) : light_split(l.meter.light, 14, STEADY, LIVE_MOST);
		exif_make(&details, time(0), light.time, light.gain * 100 / GAIN_1);
		if (full) {
			photo_white(&lists.capture, l.meter.white);
			photo_white(&lists.develop, l.meter.white);
			photo_white(&lists.back, l.meter.white);
			status = photo_take(&l, &lists);
			printf("photo taken in %u ms, %d: %u us of light, ISO %u, white balance %u %u\n", (now_us() - last) / 1000, status, light.time, light.gain * 100 / GAIN_1, l.meter.white.red, l.meter.white.blue);
			if (status & 3)
				failed++;
			else if (!(saving = fork()))
				exit(save_full(argv[1], &details));
			if (saving < 0) {
				failed++;
				saving = 0;
			}
		} else {
			status = take_small(&l, argv[1], &details);
			photos += !status;
			failed += !!status;
			while (now_us() - last < HOLD_US)
				live_show(&l);
		}
		live_begin(&l);
	}
	live_stop(&l);
	printf("%u photos saved, %u failed. %u pictures taken, %u corrected, %u screen frames\n", photos, failed, l.taken, l.corrected, l.frames);
	return failed ? 4 : 0;
}
