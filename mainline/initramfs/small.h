#pragma once
/* A small copy of a photo, for its file. The includer has WIDTH and HEIGHT. */
#include "jpeg.h"
#include "style.h"

static const struct style *photo_style;	/* the look that the next file gets. 0: as the picture is */

static void (*small_finish)(unsigned char *uyvy, unsigned int width, unsigned int lines);	/* finish.h: what the photo gets, too */

/* The picture, with this many lines, with a 25th of its width and height, as a JPEG file. A pixel is the mean of 32 out of 625. Returns the size, or 0. */
static unsigned int picture_small(const volatile unsigned int *p, unsigned int lines, unsigned char *out, unsigned int size)
{
	enum { STEP = 25, W = WIDTH / STEP };
	static unsigned char small[W * (HEIGHT / STEP) * 2] __attribute__((aligned(4)));
	unsigned int high = (lines / STEP + 7) & ~7u;	/* for 3376 lines this reads 24 more. The picture has them */
	unsigned char *to = small;

	for (unsigned int y = 0; y < high; y++)
		for (unsigned int x = 0; x < W; x += 2, to += 4) {
			unsigned int colour = 0, light[2] = { 0 };

			for (unsigned int i = 0; i < 32; i++) {
				unsigned int w = p[(y * STEP + 3 + 6 * (i >> 2 & 3)) * (WIDTH / 2) + ((x + (i >> 4)) * STEP >> 1) + 1 + 3 * (i & 3)];

				colour += bytes02(w);
				light[i >> 4] += bytes13(w);
			}
			to[0] = (colour & 0xffff) >> 5;
			to[1] = ((light[0] & 0xffff) + (light[0] >> 16)) >> 5;
			to[2] = colour >> 21;
			to[3] = ((light[1] & 0xffff) + (light[1] >> 16)) >> 5;
		}
	/* as in the photo: first what still belongs to developing it, then the look */
	if (small_finish)
		small_finish(small, W, high);
	for (unsigned int y = 0; photo_style && y < high; y++)
		style_line(photo_style, (unsigned int *)small + y * W / 2, (unsigned int *)small + y * W / 2, 0, 0, W, y, high);
	return jpeg_write(out, size, small, W, high, 88, 0);
}
