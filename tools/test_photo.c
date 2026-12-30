/* Make the photo that the emulated machine "takes", with the camera's own encoder, details and small picture, and in four parts like picture_jpeg in still.h: test_photo OUT.jpg < 6000x4000 pixels as uyvy422. Runs on a PC. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIDTH	6000
#define HEIGHT	4000
#include "../mainline/initramfs/small.h"

int main(int argc, char **argv)
{
	enum { IN = WIDTH * HEIGHT * 2, ROOM = 24 << 20, EACH = HEIGHT / 4 };
	unsigned char *picture = malloc(IN), *out = malloc(ROOM), small[60000];
	struct exif e;
	static struct jpeg j;
	FILE *f;

	if (argc != 2 || !picture || !out || fread(picture, 1, IN, stdin) != IN)
		return 1;
	exif_make(&e, 1798500000, &(struct facts){ .us = 20000, .iso = 400, .aperture = 560, .focal = 350, .program = 3, .brighter = -2, .metering = 5, .flash = 16, .lens = "test lens" });
	exif_small(&e, small, picture_small((unsigned int *)picture, HEIGHT, small, sizeof(small)));
	j = (struct jpeg){ .out = out, .room = ROOM };
	jpeg_head(&j, WIDTH, HEIGHT, 95, &e, WIDTH / 16 * (EACH / 8));
	for (int n = 0; n < 4; n++) {
		int last[3] = { 0 };

		jpeg_lines(&j, picture + n * EACH * WIDTH * 2, WIDTH, EACH, last);
		jpeg_end(&j, n < 3 ? 0xffd0 + n : 0xffd9);
	}
	f = fopen(argv[1], "wb");
	return j.size > ROOM || !f || fwrite(out, 1, j.size, f) != j.size || fclose(f);
}
