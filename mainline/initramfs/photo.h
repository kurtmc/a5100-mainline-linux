#pragma once
/* A full-size photo in the middle of live view: which lists of register writes it needs, and the order of the steps. */
#include "liveview.h"
#include "still.h"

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

/* Set the lists to the light and the white balance that live view found, then take the photo. */
static int photo_take_automatic(struct live *l, const struct photo_lists *p, struct exif *e)
{
	struct light light = photo_light(&p->capture, l->meter.wanted ? l->meter.wanted : l->meter.light);
	unsigned int begin = now_us();
	int status;

	exif_make(e, time(0), light.time, light.gain * 100 / GAIN_1);
	photo_white(&p->capture, l->meter.white);
	photo_white(&p->develop, l->meter.white);
	photo_white(&p->back, l->meter.white);
	status = photo_take(l, p);
	printf("photo taken in %u ms, %d: %u us of light, ISO %u, white balance %u %u\n", (now_us() - begin) / 1000, status, light.time, light.gain * 100 / GAIN_1, l->meter.white.red, l->meter.white.blue);
	return status;
}
