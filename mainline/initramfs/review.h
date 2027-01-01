#pragma once
/*
 * Auto Review: the photo on the screen while its file is still being made. That takes seconds, and this a few hundredths of one.
 *
 * review_show() reads two of every eleven lines of the developed picture, gives them the photo's look and leaves them as the file "review" (shared.h) for the app. The curved lines of the lens (unbend.h), less noise and
 * D-Range Optimizer are missing: they need all of the picture. The three photos of HDR are nothing to look at before they are one, so there the app waits for the file, as it did for all photos.
 */
#include "../android/camera/shared.h"
#include "wait.h"

#ifndef REVIEW_FOLDER
#define REVIEW_FOLDER "/dev/a5100"
#endif

/* An empty review for the photo with this number, and who has filled it hands it over with review_done(). */
static unsigned int *review_new(unsigned int number, char *name, unsigned int room)
{
	const unsigned int size = REVIEW_WIDTH * REVIEW_HEIGHT * 4;
	unsigned int *p;
	int fd;

	snprintf(name, room, REVIEW_FOLDER "/review-%u", number % LIVE_PHOTOS);
	fd = open(name, O_RDWR | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return 0;
	p = ftruncate(fd, size) ? MAP_FAILED : mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	return p == MAP_FAILED ? 0 : p;
}

static void review_done(volatile struct live_shared *s, unsigned int *p, const char *name)
{
	munmap(p, REVIEW_WIDTH * REVIEW_HEIGHT * 4);
	if (syscall(__NR_rename, name, REVIEW_FOLDER "/review"))
		return;
	__sync_add_and_fetch(&s->shown, 1);
	wake(&s->newest);
}

#ifdef WIDTH
static unsigned int *review_to;
static const struct style *review_style;
static unsigned int review_lines;	/* of the photo, from its middle */

static unsigned int review_byte(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

/* For finish_cores() */
static void review_rows(const volatile unsigned int *p, unsigned int from, unsigned int to)
{
	enum { ROW = WIDTH / 2, PAIRS = REVIEW_WIDTH / 2 };	/* words of the picture, and of one line here */
	unsigned int line[PAIRS];

	for (unsigned int y = from; y < to; y++) {
		unsigned int *out = review_to + y * REVIEW_WIDTH, above = divide(y * 100, 9) + 2, first = (HEIGHT - review_lines) / 2;
		const unsigned int *one = (const unsigned int *)p + above * ROW, *two = one + 5 * ROW;

		if (above < first || above + 5 >= first + review_lines) {	/* a photo with 16:9 */
			for (unsigned int x = 0; x < REVIEW_WIDTH; x++)
				out[x] = 0xff000000;
			continue;
		}
		picture_fresh(picture_at + above * ROW * 4, ROW * 4);
		picture_fresh(picture_at + (above + 5) * ROW * 4, ROW * 4);
		for (unsigned int x = 0, at = 0; x < PAIRS; x++, at += 100) {	/* 100 ninths of a word for each two points */
			const unsigned int *a = one + (at * 7282 >> 16), *b = two + (at * 7282 >> 16);
			unsigned int colour = 0, light[2] = { 0 };

			__builtin_prefetch(a + 24);
			__builtin_prefetch(b + 24);
			for (int i = 0; i < 6; i += 2) {	/* three of the five words for each point */
				colour += bytes02(a[i]) + bytes02(b[i]) + bytes02(a[i + 5]) + bytes02(b[i + 5]);
				light[0] += bytes13(a[i]) + bytes13(b[i]);
				light[1] += bytes13(a[i + 5]) + bytes13(b[i + 5]);
			}
			for (int i = 0; i < 2; i++)
				light[i] = ((light[i] & 0xffff) + (light[i] >> 16) + 6) * 5462 >> 16;	/* the mean of 12 */
			line[x] = ((colour & 0xffff) + 6) * 5462 >> 16 | light[0] << 8 | (((colour >> 16) + 6) * 5462 >> 16) << 16 | light[1] << 24;
		}
		if (finish.light)
			tone_words(line, PAIRS, &finish_tone);
		if (review_style)
			style_line(review_style, line, line, 0, 0, REVIEW_WIDTH, y, REVIEW_HEIGHT);
		for (unsigned int x = 0; x < PAIRS; x++) {
			int u = (int)(line[x] & 255) - 128, v = (int)(line[x] >> 16 & 255) - 128, red = v * 359 >> 8, green = (u * 88 + v * 183) >> 8, blue = u * 454 >> 8;

			for (int i = 0; i < 2; i++) {
				int bright = line[x] >> (8 + 16 * i) & 255;

				*out++ = review_byte(bright + red) | review_byte(bright - green) << 8 | review_byte(bright + blue) << 16 | 0xff000000;
			}
		}
	}
}

/* Call it in the process that makes the file, as soon as the picture is developed. Nothing happens if nobody wants to see it, or if the next photo is wanted already. */
static void review_show(volatile struct live_shared *s, unsigned int number, const struct live_wish *w)
{
	static struct style style;
	const volatile unsigned int *p;
	unsigned int begin = now_us();
	int before = 20 - (int)syscall(__NR_getpriority, 0 /* this process */, 0);
	char name[40];

	if (s->by_android || !(s->ready.armed & ARM_REVIEW) || w->range >= RANGE_HDR || s->photo_wanted != number)
		return;
	p = picture_cached(picture_at, PICTURE_SIZE);
	if (!p)
		p = picture_memory(picture_at, (PICTURE_SIZE + 4095) & ~4095u);
	review_to = review_new(number, name, sizeof(name));
	if (!review_to)
		return;
	review_style = style_make(&style, w) ? &style : 0;
	review_lines = w->lines == LINES_16_9 ? w->lines : HEIGHT;
	syscall(__NR_setpriority, 0, 0, -10);	/* before the files of older photos and most of Android */
	finish_cores(review_rows, p, REVIEW_HEIGHT);
	if (syscall(__NR_getpriority, 0, 0) == 30)	/* else the next photo has just sent this one behind it */
		syscall(__NR_setpriority, 0, 0, before);
	review_done(s, review_to, name);
	munmap((void *)p, PICTURE_SIZE);
	printf("photo %u: to look at after %u ms\n", number, (now_us() - begin) / 1000);
}
#endif
