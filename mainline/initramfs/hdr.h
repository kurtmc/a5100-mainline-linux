#pragma once
/*
 * Auto HDR: three photos one after another, each taken like any other: a darker one, a brighter one, and at last the normal one. The first two are kept with half of their width and height, 24 MB for both.
 * The last one becomes the file: where its surroundings are dark (finish.h) it takes the brighter photo, where they are bright the darker one. Both only where they are close to what
 * the normal photo itself shows after the same change of light. So its details stay, the noise does not, and what moved in between leaves hardly a ghost. Only where the normal photo is white the darker one counts without a limit.
 * serve.c sets hdr.left before each photo.
 */
#include "finish.h"

enum { HDR_ROW = WIDTH / 2, HDR_LINES = HEIGHT / 2, HDR_FAR = 128 };	/* a hand can move the camera by this many points of the small pictures */
SATURATE2(whole_8, "ssat16", 4)
SATURATE2(whole_16, "ssat16", 5)
SATURATE2(whole_32, "ssat16", 6)

static struct hdr {
	int left;		/* photos that come after this one: 2 is the darker, 1 the brighter, 0 the normal one */
	int steps;		/* between them, 0: no HDR */
	unsigned int *pictures;	/* the brighter and the darker one */
	struct hdr_part {
		int steps;	/* how much more light it really got */
		int across, down;	/* where its points are, compared to the normal one */
		struct tone tone;
		unsigned short much[256];	/* how much of it, of 256, where the surroundings are this bright */
	} part[2];
} hdr;

static unsigned int *hdr_picture(int which)
{
	return hdr.pictures + which * (HDR_ROW / 2 * HDR_LINES);
}

/* What finish.h has to do with this photo of the three */
static struct finish hdr_finish(struct finish need)
{
	if (hdr.steps) {
		need.grain = hdr.left ? 0 : need.grain;
		need.around = !hdr.left;
	}
	return need;
}

static void hdr_end(void)
{
	if (hdr.steps)
		munmap(hdr.pictures, HDR_ROW * HDR_LINES * 4);
	hdr.steps = 0;
}

/* range: RANGE_HDR + the difference between the darkest and the brightest photo in stops, or + 0: as much as live view's bars ask for. Returns how many photos to take. */
static int hdr_begin(unsigned int range, const unsigned int *bars)
{
	unsigned int dark = 0, bright = 0, all = 0;

	hdr_end();
	if (range < RANGE_HDR || range > RANGE_HDR + 6)
		return 1;
	for (int i = 0; i < LIVE_BARS; i++) {
		all += bars[i];
		dark += i < LIVE_BARS / 8 ? bars[i] : 0;
		bright += i >= LIVE_BARS - 4 ? bars[i] : 0;
	}
	hdr.pictures = mmap(0, HDR_ROW * HDR_LINES * 4, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (hdr.pictures == MAP_FAILED)
		return 1;
	hdr.steps = range > RANGE_HDR ? (range - RANGE_HDR) * STOP / 2 : STOP + (dark * 8 > all) * STOP / 2 + (bright * 8 > all) * STOP / 2;
	return 3;
}

/* The exposure of this photo of the three: what the first one needs decides for all. The aperture stays, or they would not be equally sharp. The darker photo gets less gain, then less time. The brighter one gets more time, up to 1/8 s, then more gain. */
static struct exposure hdr_exposure(struct exposure x, int time_least)
{
	static struct exposure normal;
	int by;

	if (!hdr.steps)
		return x;
	if (hdr.left == 2)
		normal = x;
	x = normal;
	if (hdr.left == 2) {
		by = hdr.steps < x.gain ? hdr.steps : x.gain;
		x.gain -= by;
		x.time = x.time - (hdr.steps - by) > time_least ? x.time - (hdr.steps - by) : x.time < time_least ? x.time : time_least;
	} else if (hdr.left == 1) {
		by = stops(125000) - x.time;
		by = by < 0 ? 0 : by < hdr.steps ? by : hdr.steps;
		x.time += by;
		x.gain = x.gain + hdr.steps - by < GAIN_MOST ? x.gain + hdr.steps - by : GAIN_MOST;
	}
	if (hdr.left)
		hdr.part[hdr.left - 1].steps = x.time + x.gain - normal.time - normal.gain;
	return x;
}

static struct white hdr_white(struct white white)
{
	static struct white same;

	if (!hdr.steps || hdr.left == 2)
		same = white;
	return same;
}

/* Keep the photo that was just developed. */
static void hdr_keep_lines(const volatile unsigned int *p, unsigned int from, unsigned int to)
{
	static unsigned int band[WIDTH];
	unsigned int *begin = hdr_picture(hdr.left - 1) + from * (HDR_ROW / 2), *at = begin;

	for (; from < to; from++) {
		unbend_rough(band, p, from * 2, HEIGHT);
		unbend_rough(band + WIDTH / 2, p, from * 2 + 1, HEIGHT);
		for (unsigned int x = 0; x < HDR_ROW; x += 2, at++) {
			const unsigned int *a = band + x, *b = a + WIDTH / 2;
			unsigned int colour = bytes02(a[0]) + bytes02(a[1]) + bytes02(b[0]) + bytes02(b[1]) + 0x20002, left = bytes13(a[0]) + bytes13(b[0]), right = bytes13(a[1]) + bytes13(b[1]);

			*at = (colour >> 2 & 0xff00ff) | ((left & 0xffff) + (left >> 16) + 2) >> 2 << 8 | ((right & 0xffff) + (right >> 16) + 2) >> 2 << 24;
		}
	}
	if (finish.light)
		tone_words(begin, at - begin, &finish_tone);
}

static void hdr_keep(const volatile unsigned int *p)
{
	finish_cores(hdr_keep_lines, p, HDR_LINES);
}

/* How bright each column is, and each row. The normal photo first gets the other one's light. The other one shows no more than that can: what is white in the normal photo is flat in both. */
static void hdr_profiles(const volatile unsigned int *p, unsigned int row, const struct tone *t, int *across, int *down)
{
	static unsigned int line[WIDTH / 2];
	unsigned int step = row == WIDTH ? 2 : 1, white = t->bright[TONE_TOP];	/* step 2: a word is one point of the small picture, not two */

	memset(across, 0, HDR_ROW * sizeof(*across));
	for (unsigned int y = 0; y < HDR_LINES; y++) {
		unsigned int sum = 0;

		if (step == 2)
			unbend_rough(line, p, y * 2, HEIGHT);
		else
			copy_lines(line, p + y * (row / 2), row * 2);
		for (unsigned int x = 0; x < HDR_ROW; x++) {
			unsigned int two = bytes13(line[step == 2 ? x : x / 2]), v = step == 2 ? t->bright[finish_tone.bright[((two & 0xffff) + (two >> 16)) * 8] * 16] : x & 1 ? two >> 16 : two & 0xffff;

			v = v < white ? v : white;
			sum += v;
			if (!(y & 1))
				across[x] += v;
		}
		down[y] = sum;
	}
}

/* How far the second profile is moved: where its slopes differ least from those of the first. 0 if that is hardly better than where it is */
static int hdr_moved(const int *a, const int *b, int count)
{
	unsigned int least = ~0u, still = 0;
	int best = 0;

	for (int by = -HDR_FAR; by <= HDR_FAR; by++) {
		unsigned int differ = 0;

		for (int i = HDR_FAR; i < count - HDR_FAR - 4; i++)
			differ += abs((a[i + 4] - a[i]) - (b[i + by + 4] - b[i + by])) >> 8;
		if (!by)
			still = differ;
		if (differ < least) {
			least = differ;
			best = by;
		}
	}
	return least < still - still / 8 ? best : 0;
}

static void hdr_part_make(struct hdr_part *part, int darker)
{
	int steps = abs(part->steps), most = steps ? divide(256 * (darker ? 480 : 800), steps) : 0;	/* with more, bright would become darker than less bright */

	tone_make(&part->tone, part->steps, finish.gain);
	most = most < 256 ? most : 256;
	for (int k = 0; k < 256; k++) {
		int much = darker ? (k - 160) * 3 : (128 - k) * 5 / 2;

		part->much[k] = (much < 0 ? 0 : much < 256 ? much : 256) * most >> 8;
	}
}

/* Before the normal photo becomes a file. p: all of its lines */
static void hdr_prepare(const volatile unsigned int *p)
{
	static int across[2][HDR_ROW], down[2][HDR_LINES];

	for (int i = 0; i < 2; i++) {
		struct hdr_part *part = &hdr.part[i];

		hdr_part_make(part, i);
		hdr_profiles(p, WIDTH, &part->tone, across[0], down[0]);
		hdr_profiles(hdr_picture(i), HDR_ROW, &part->tone, across[1], down[1]);
		part->across = hdr_moved(across[0], across[1], HDR_ROW);
		part->down = hdr_moved(down[0], down[1], HDR_LINES);
		printf("HDR: %d steps, moved by %d %d\n", part->steps, part->across, part->down);
	}
	tone_make(&finish_lifted, finish.light + hdr.part[0].steps, finish.gain);	/* the small copy only gets its dark parts lifted */
	memcpy(finish_part, hdr.part[0].much, sizeof(finish_part));
	small_finish = finish_small;
}

/* A line of a small picture as large as the normal one, from the place where it was moved to. Points between two others are 1/4 of one and 3/4 of the other. */
static void hdr_line(unsigned int *to, const struct hdr_part *part, int y)
{
	enum { ROOM = HDR_FAR + 2 };
	static unsigned char row[(HDR_ROW + 2 * ROOM) * 2];
	int near = (y >> 1) + part->down, far = near + (y & 1 ? 1 : -1), at = part->across;
	const unsigned int *picture = hdr_picture(part - hdr.part), *a, *b;
	unsigned int *line = (unsigned int *)(row + ROOM * 2);

	near = near < 0 ? 0 : near < HDR_LINES ? near : HDR_LINES - 1;
	far = far < 0 ? 0 : far < HDR_LINES ? far : HDR_LINES - 1;
	a = picture + near * (HDR_ROW / 2);
	b = picture + far * (HDR_ROW / 2);
	for (int x = 0; x < HDR_ROW / 2; x++)
		line[x] = ((bytes02(a[x]) * 3 + bytes02(b[x]) + 0x20002) >> 2 & 0xff00ff) | ((bytes13(a[x]) * 3 + bytes13(b[x]) + 0x20002) >> 2 & 0xff00ff) << 8;
	for (int x = 1; x <= ROOM / 2; x++) {
		line[-x] = line[0];
		line[HDR_ROW / 2 - 1 + x] = line[HDR_ROW / 2 - 1];
	}
	for (int x = 0; x < HDR_ROW; x++, at++) {
		const unsigned char *point = (unsigned char *)line + at * 2 + 1, *colour = (unsigned char *)line + (at & ~1) * 2;

		to[x] = colour[0] | (point[-2] + 3 * point[0] + 2) >> 2 << 8 | colour[2] << 16 | (unsigned int)(3 * point[0] + point[2] + 2) >> 2 << 24;
	}
}

/* These lines of the normal photo, after finish_lines() */
static void hdr_lines(unsigned int *band, int first, int count, int lines)
{
	static unsigned int others[2][WIDTH / 2], arounds[ACROSS + 2];

	for (int y = first; y < first + count; y++, band += WIDTH / 2) {
		int cell = (y + 4) / 8, below = cell < lines / 8 ? cell : lines / 8 - 1, above = cell ? cell - 1 : 0;

		finish_between(arounds, finish_around[above], finish_around[below], (y + 4) & 7);
		for (int i = 0; i < 2; i++)
			hdr_line(others[i], &hdr.part[i], y + (HEIGHT - lines) / 2);
		for (unsigned int x = 0; x < WIDTH / 2; x++) {
			unsigned int k = (x + 4) >> 3, bright = bytes13(band[x]), uv = bytes02(band[x]), mean = ((bright & 0xffff) + (bright >> 16)) >> 1;
			unsigned int around = arounds[k] * 8 + (arounds[k + 1] - arounds[k]) * ((x + 4) & 7), here = ((around & 0xffff) * mean >> 14) + (around >> 22);
			int i = here < 255 && hdr.part[0].much[here] ? 0 : 1;
			const struct hdr_part *part = &hdr.part[i];
			unsigned int much = part->much[here < 255 ? here : 255], other = others[i][x], light, colour;

			if (!much)
				continue;
			light = bytes13(other);
			colour = bytes02(other);
			if (!i || mean < 240) {
				unsigned int own = part->tone.bright[(bright & 0xffff) << 4] | (unsigned int)part->tone.bright[bright >> 16 << 4] << 16, tint = tone_colour((uv << 4) + part->tone.rest, part->tone.colour[mean]);

				light = sub2(own, light);	/* a difference up to 16 is noise, one from 32 on is something else, in between it counts less and less. Colours: 8 and 16 */
				light = sub2(own, sub2(add2(whole_16(light), whole_16(light)), whole_32(light)));
				colour = sub2(tint, colour);
				colour = sub2(tint, sub2(add2(whole_8(colour), whole_8(colour)), whole_16(colour)));
			}
			band[x] = ((light * much + bright * (256 - much)) & 0xff00ff00) | ((colour * much + uv * (256 - much)) >> 8 & 0xff00ff);
		}
	}
}

/* For picture_jpeg() in still.h: the whole picture first, then each band of its lines */
static void finish_picture(const volatile unsigned int *p, unsigned int lines)
{
	finish_prepare(p, lines);
	if (finish.around)
		hdr_prepare(p - (HEIGHT - lines) / 2 * (WIDTH / 2));
}

static void finish_band(unsigned int *band, const volatile unsigned int *p, int first, int count, int lines)
{
	finish_lines(band, p, first, count, lines);
	if (finish.around)
		hdr_lines(band, first, count, lines);
}
