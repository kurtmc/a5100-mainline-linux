/* Make the photo that the emulated machine "takes", with the camera's own encoder, details and small picture: test_photo OUT.jpg < 6000x4000 pixels as uyvy422. Runs on a PC. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIDTH	6000
#define HEIGHT	4000
#include "../mainline/initramfs/small.h"

int main(int argc, char **argv)
{
	enum { IN = WIDTH * HEIGHT * 2, ROOM = 24 << 20 };
	unsigned char *picture = malloc(IN), *out = malloc(ROOM), small[60000];
	struct exif e;
	unsigned int size;
	FILE *f;

	if (argc != 2 || !picture || !out || fread(picture, 1, IN, stdin) != IN)
		return 1;
	exif_make(&e, 1798500000, &(struct facts){ .us = 20000, .iso = 400, .aperture = 560, .focal = 350, .program = 3, .brighter = -2, .metering = 5, .flash = 16, .lens = "test lens" });
	exif_small(&e, small, picture_small((unsigned int *)picture, HEIGHT, small, sizeof(small)));
	size = jpeg_write(out, ROOM, picture, WIDTH, HEIGHT, 95, &e);
	f = fopen(argv[1], "wb");
	return !size || !f || fwrite(out, 1, size, f) != size || fclose(f);
}
