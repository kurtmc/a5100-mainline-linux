/*
 * photo DIR SECONDS [EVERY]: a small camera. Shows live view, and when the shutter button is pressed all the way it makes a colour picture of what the screen shows (convert.h) and saves it as DIR/LNX_0001.JPG,
 * or the next free number. It never replaces a file. EVERY takes a picture every so many seconds without the button, for tests. Ends after SECONDS.
 *
 * The screen keeps the picture while a second process saves it.
 */
#include "liveview.h"
#include "convert.h"
#include "jpeg.h"

#define BUTTONS		0xf2910010	/* the pins of GPIO bank 0 */
#define SHUTTER		(1u << 13)	/* 0 while the button is pressed all the way */
#define SCALER_B	1		/* the one that Sony's live view uses */
#define QUALITY		95
#define HOLD_US		700000		/* the picture stays on the screen at least this long */

static unsigned char uyvy[COLOUR_SIZE], file[COLOUR_SIZE];

static int save(const char *dir)
{
	unsigned int begin = now_us(), size, encoded;
	const unsigned char *p;
	char name[200];
	int fd = -1;

	p = mmap(0, COLOUR_SIZE, PROT_READ, MAP_SHARED, open(MEM, O_RDONLY | O_SYNC, 0), COLOUR);
	if (p == MAP_FAILED)
		return 1;
	for (unsigned int i = 0; i < COLOUR_SIZE; i += 4)
		*(unsigned int *)(uyvy + i) = *(const volatile unsigned int *)(p + i);
	size = jpeg_write(file, sizeof(file), uyvy, 640, 360, QUALITY);
	encoded = now_us();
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
	printf("saved %s, %u bytes, JPEG made in %u ms, written in %u ms\n", name, size, (encoded - begin) / 1000, (now_us() - encoded) / 1000);
	return 0;
}

int main(int argc, char **argv)
{
	unsigned int seconds = argc > 2 ? strtoul(argv[2], 0, 10) : 0, every = argc > 3 ? strtoul(argv[3], 0, 10) : 0, begin, last, photos = 0, failed = 0, t;
	int was_pressed = 1, wanted = 0, status;	/* a button that is held from the start does not count */
	static struct live l;
	pid_t child;

	if (!seconds || seconds > 3600 || strlen(argv[1]) > 150)
		return 2;
	live_prepare();
	cycle_begin(&l.c);
	l.frame = rd(FRAMES);
	begin = last = now_us();
	while ((now_us() - begin) / 1000 < seconds * 1000) {
		int pressed = !(rd(BUTTONS) & SHUTTER);
		unsigned int picture;

		wanted |= (pressed && !was_pressed) || (every && now_us() - last > every * 1000000);
		was_pressed = pressed;
		picture = live_step(&l);
		if (!wanted || !picture)
			continue;
		wanted = 0;
		live_stop(&l);
		last = now_us();
		convert_start(l.shown, SCALER_B, 0);
		while (!(rd(0xf3040004) & CONVERT_DONE) && now_us() - last < 100000)
			live_show(&l);
		t = now_us() - last;
		if (!convert_end(SCALER_B)) {
			printf("no colour picture after %u us\n", t);
			failed++;
		} else {
			child = fork();
			if (!child)
				exit(save(argv[1]));
			status = 1;
			while (child > 0 && !waitpid(child, &status, WNOHANG))
				live_show(&l);
			photos += !status;
			failed += !!status;
		}
		while (now_us() - last < HOLD_US)
			live_show(&l);
		l.now = 0;
		cycle_begin(&l.c);
	}
	live_stop(&l);
	printf("%u photos saved, %u failed. %u pictures taken, %u corrected, %u screen frames\n", photos, failed, l.taken, l.corrected, l.frames);
	return failed ? 4 : 0;
}
