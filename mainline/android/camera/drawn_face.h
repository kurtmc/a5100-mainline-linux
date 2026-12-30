#pragma once
/* A drawn face for tests of mainline/initramfs/faces.h: an oval with hair, eyebrows, eyes, a nose and a mouth. No photo of anybody. */

/* How bright the point is, x and y from the middle, 100 is half of the face's width. below 0: outside of it */
static int face_point(int x, int y)
{
	int side = x < 0 ? -x : x;

	#define OVAL(cx, cy, w, h) ((side - (cx)) * (side - (cx)) * ((h) * (h)) + (y - (cy)) * (y - (cy)) * ((w) * (w)) < (w) * (w) * (h) * (h))
	if (!OVAL(0, 8, 104, 138))
		return OVAL(0, -10, 122, 142) && y < 40 ? 40 : -1;	/* hair */
	if (y < -92)
		return 40;
	if (OVAL(42, -30, 9, 9))
		return 20;	/* pupils */
	if (OVAL(42, -30, 22, 11))
		return 150;
	if (OVAL(42, -52, 28, 6))
		return 50;	/* eyebrows */
	if (OVAL(42, -34, 32, 22))
		return 135;	/* the eyes lie deeper */
	if (OVAL(10, 28, 7, 5))
		return 90;	/* nose */
	if (side < 9 && y > -40 && y < 24)
		return 225;
	if (OVAL(0, 66, 36, 8))
		return 85;	/* mouth */
	return OVAL(0, 82, 26, 5) ? 160 : 205 - side / 3;
	#undef OVAL
}

/* Into a picture with 640x360 points, U Y V Y. The middle and half of the width, in points */
static void face_draw(unsigned char *picture, int cx, int cy, int half)
{
	for (int y = cy - half * 3 / 2; y <= cy + half * 3 / 2; y++)
		for (int x = cx - half * 5 / 4; x <= cx + half * 5 / 4; x++) {
			int v = x < 0 || y < 0 || x >= 640 || y >= 360 ? -1 : face_point((x - cx) * 100 / half, (y - cy) * 100 / half);

			if (v < 0)
				continue;
			picture[(y * 640 + x) * 2 + 1] = v;
			picture[(y * 640 + x) * 2] = x & 1 ? 150 : 110;
		}
}
