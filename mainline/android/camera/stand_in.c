/*
 * Plays the camera program in the emulator, where there is no camera: stand_in PHOTO.jpg WIDTH HEIGHT [PICTURES-A-SECOND [SECONDS-FOR-A-PHOTO]]
 * Live view is a grey ramp with coloured bars below it and a white bar that moves one step to the right with every picture. The steps are 16 pixels.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "shared.h"

static const uint8_t bars[8][3] = { {235, 128, 128}, {210, 16, 146}, {170, 166, 16}, {145, 54, 34}, {106, 202, 222}, {81, 90, 240}, {41, 240, 110}, {16, 128, 128} };	/* Y U V of white, yellow, cyan, green, magenta, red, blue, black */

static int give(const char *photo)
{
	static char part[1 << 16];
	int from = open(photo, O_RDONLY), to = open("/dev/a5100/new", O_WRONLY | O_CREAT | O_TRUNC, 0644), n;

	while (from >= 0 && to >= 0 && (n = read(from, part, sizeof(part))) > 0)
		if (write(to, part, n) != n)
			break;
	close(from); close(to);
	return from < 0 || to < 0 || n || rename("/dev/a5100/new", "/dev/a5100/photo.jpg");
}

int main(int n, char **a)
{
	unsigned w = 640, h = 360, x, y, count = 0, seen = 0, size = LIVE_START + w * h * 2 * LIVE_PICTURES;
	int fd, rate = n > 4 ? atoi(a[4]) : 10, wait = n > 5 ? atoi(a[5]) : 2;
	struct live_shared *l;

	if (n < 4)
		return 2;
	mkdir("/dev/a5100", 0755);	/* a RAM disk */
	fd = open("/dev/a5100/live", O_RDWR | O_CREAT | O_TRUNC, 0666);
	if (fd < 0 || fchmod(fd, 0666) || ftruncate(fd, size) || (l = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED)
		return printf("cannot make the shared file: %s\n", strerror(errno)), 1;
	l->width = w; l->height = h; l->exposure_us = 20000; l->iso = 400; l->shape_width = l->photo_width = atoi(a[2]); l->shape_height = l->photo_height = atoi(a[3]);
	l->magic = LIVE_MAGIC;
	for (;; usleep(1000000 / rate)) {
		uint8_t *p = (uint8_t *)l + LIVE_START + w * h * 2 * ((count + 1) % LIVE_PICTURES);
		unsigned at = count * 16 % w;

		if (l->photo_wanted != l->photo_done && l->photo_wanted != l->photo_error) {
			unsigned number = l->photo_wanted;

			sleep(wait);
			if (give(a[1])) l->photo_error = number; else l->photo_done = number;
		}
		if (l->wanted == seen)
			continue;
		seen = l->wanted;
		for (y = 0; y < h; y++)
			for (x = 0; x < w; x += 2, p += 4) {
				const uint8_t *c = bars[x * 8 / w];
				int ramp = y < h / 2, line = x >= at && x < at + 16;

				p[0] = ramp || line ? 128 : c[1]; p[2] = ramp || line ? 128 : c[2];
				p[1] = p[3] = line ? 255 : ramp ? x * 255 / w : c[0];
			}
		__sync_synchronize();
		l->newest = ++count;
	}
}
