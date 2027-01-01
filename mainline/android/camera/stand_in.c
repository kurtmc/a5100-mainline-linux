/*
 * Plays the camera program in the emulator, where there is no camera: stand_in PHOTO.jpg WIDTH HEIGHT [PICTURES-A-SECOND [SECONDS-FOR-A-FILE [LIGHT [ABLE]]]]
 * Photos are taken while the files of the photos before them are still made, as serve.c does it. The shutter button works it directly, as the camera (trigger.h). Each photo's picture for Auto Review is violet.
 * Live view is a grey ramp with coloured bars below it and a white bar that moves one step to the right with every picture. The steps are 16 pixels.
 * The scene looks as described if the sensor gets LIGHT us of light at ISO 100 and f/1, and brighter or darker with more or less. Its lamp has 5200 K. Everything is 1 m away, so the picture is only sharp if the lens is set to that.
 * With PHOTO.jpg goes PHOTO.dng, for photos with a raw picture (tools/dng_test.c).
 * A file /dev/a5100/scene changes that: LIGHT, thousandths of the picture that move, thirds of a stop that the middle is darker, and the distance in thousandths of a dioptre.
 * The focus follows if it should: the scene moves 3 s after half a press.
 * With a file /dev/a5100/face, "X Y HALF-WIDTH" in points of live view, there is a drawn face, which is found as on the camera.
 * It says when live view should show a part of the picture, but shows all of it. The focus is found, but not in the upper left quarter. Every photo's settings are printed. ABLE: what the camera can do, the ABLE_ bits of shared.h.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "decide.h"
#include "../../initramfs/people.h"
#include "../../initramfs/follow.h"
#include "../../initramfs/trigger.h"
#include "../../initramfs/review.h"
#include "drawn_face.h"

enum { W = 640, H = 360 };
static int here = 1000;
static const uint8_t bars[8][3] = { {235, 128, 128}, {210, 16, 146}, {170, 166, 16}, {145, 54, 34}, {106, 202, 222}, {81, 90, 240}, {41, 240, 110}, {16, 128, 128} };	/* Y U V of white, yellow, cyan, green, magenta, red, blue, black */

static int give(const char *photo, const char *name)
{
	static char part[1 << 16];
	int from = open(photo, O_RDONLY), to = open("/dev/a5100/new", O_WRONLY | O_CREAT | O_TRUNC, 0644), n;

	while (from >= 0 && to >= 0 && (n = read(from, part, sizeof(part))) > 0)
		if (write(to, part, n) != n)
			break;
	close(from); close(to);
	return from < 0 || to < 0 || n || rename("/dev/a5100/new", name);
}

/* The files of a photo. A raw picture lies beside the photo that this program was started with. */
static int give_all(const char *photo, unsigned number, unsigned raw)
{
	char name[40], from[200];
	int bad;

	snprintf(name, sizeof(name), "/dev/a5100/photo-%u.jpg", number % LIVE_PHOTOS);
	bad = give(photo, name);
	snprintf(name, sizeof(name), "/dev/a5100/raw/%u.dng", number % LIVE_PHOTOS);
	unlink(name);
	snprintf(from, sizeof(from), "%.*s.dng", (int)strlen(photo) - 4, photo);
	return bad || (raw && give(from, name) && raw == RAW_ALONE);
}

static unsigned now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static uint8_t limit(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

/* The memcpy() of Android's C library uses NEON, which the kernel emulates one instruction at a time. A picture took seconds with it. */
__attribute__((no_builtin("memcpy"))) static void draw(uint8_t *p, unsigned at, unsigned bright, struct white white, int blur)
{
	static uint8_t line[2][W * 2] __attribute__((aligned(4)));	/* the upper half is the same in all lines, and so is the lower one */
	const struct white right = white_kelvin(5200);
	int red = ((int)white.red - (int)right.red) / 6, blue = ((int)white.blue - (int)right.blue) / 6;

	for (int half = 0; half < 2; half++) {
		int y[W], sum = 0;

		for (int x = 0; x < W; x++) {
			int v = (unsigned)x - at < 16 ? 255 : !half ? x * 255 / W : bars[x * 8 / W][0];

			y[x] = limit(v * (int)bright / 256);
		}
		for (int x = 0; x < W; x++) {	/* the average of the last "blur" points */
			const uint8_t *c = bars[x * 8 / W];
			int grey = !half || (unsigned)x - at < 16;

			sum += y[x] - (x >= blur ? y[x - blur] : 0);
			line[half][x * 2 + 1] = sum / (x < blur ? x + 1 : blur);
			line[half][x * 2] = limit((x & 1 ? grey ? 128 : c[2] : grey ? 128 : c[1]) + (x & 1 ? red : blue));
		}
	}
	for (int y = 0; y < H; y++, p += W * 2)
		for (int i = 0; i < W / 2; i++)
			((unsigned *)p)[i] = ((unsigned *)line[y >= H / 2])[i];
}

/* Draws the face into the next picture and looks for it */
static void face(struct live_shared *l, const struct live_wish *w, unsigned char *picture)
{
	static struct face_finder finder;
	static unsigned missed, pictures, said;
	struct live_face found[LIVE_FACES];
	FILE *f = fopen("/dev/a5100/face", "r");
	int x, y, half, there = f && fscanf(f, "%d %d %d", &x, &y, &half) == 3;

	if (f)
		fclose(f);
	if (there)
		face_draw(picture, x, y, half);
	if (!w->faces || (!there && !l->state.faces))
		people_forget(&l->state);
	else if (++pictures % 3 == 0) {
		faces_prepare(&finder);
		faces_read(&finder, (const unsigned int *)picture);
		people_seen(&l->state, w, found, faces_find(&finder, found), &missed);
	}
	if (l->state.face_main != said) {
		volatile struct live_face *m = &l->state.face[(said = l->state.face_main) ? said - 1 : 0];

		printf("face %u of %u at %u %u, size %u\n", said, l->state.faces, m->x, m->y, m->size);
	}
}

/* Center Lock-on AF */
static void follow(struct live_shared *l, const struct live_wish *w, const unsigned char *picture)
{
	static struct follower f;
	static unsigned begun;

	if (w->lock != begun) {
		if ((begun = w->lock))
			follow_begin(&f, (const unsigned int *)picture, w->lock, w->lock_x, w->lock_y);
		f.number = w->lock;
		printf("lock %u at %u %u\n", w->lock, w->lock_x, w->lock_y);
	} else if (f.number && !follow_picture(&f, (const unsigned int *)picture, 1)) {
		printf("lock %u is lost\n", w->lock);
	}
	if (f.number)
		*(struct live_face *)&l->state.locked = follow_place(&f);
	l->state.lock = f.number;
}

static void review(struct live_shared *l, unsigned number)
{
	char name[40];
	unsigned *p = l->ready.armed & ARM_REVIEW && l->photo_wanted == number ? review_new(number, name, sizeof(name)) : 0;

	if (!p)
		return;
	for (int i = 0; i < REVIEW_WIDTH * REVIEW_HEIGHT; i++)
		p[i] = 0xffc04080;
	review_done(l, p, name);
	printf("photo %u: to look at\n", number);
}

int main(int n, char **a)
{
	unsigned count = 0, seen = 0, heard = 0, size = LIVE_START + W * H * 2 * LIVE_PICTURES, focus_from = 0, focus_seen = 0, focus_stop = 0, flash_from = 0, finished[LIVE_PHOTOS] = { 0 };
	int fd, rate = n > 4 ? atoi(a[4]) : 10, wait = n > 5 ? atoi(a[5]) : 2, need = stops(n > 6 ? atoi(a[6]) : 8000), off, distance = 300, found_at = 0, moved = 0, up = 1;
	unsigned white_from = 0;
	const struct white found = white_kelvin(5200);	/* by the camera, which is always right here */
	struct live_wish wish = { 0 };
	struct live_shared *l;

	if (n < 4)
		return 2;
	setlinebuf(stdout);
	mkdir("/dev/a5100", 0755);	/* a RAM disk */
	mkdir("/dev/a5100/raw", 0777);
	chmod("/dev/a5100/raw", 0777);
	fd = open("/dev/a5100/live", O_RDWR | O_CREAT | O_TRUNC, 0666);
	if (fd < 0 || fchmod(fd, 0666) || ftruncate(fd, size) || (l = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED)
		return printf("cannot make the shared file: %s\n", strerror(errno)), 1;
	l->width = W; l->height = H; l->photo_width = atoi(a[2]); l->photo_height = atoi(a[3]); l->shape_width = 16; l->shape_height = 9;
	l->able = n > 7 ? atoi(a[7]) : ABLE_APERTURE | ABLE_FOCUS | ABLE_ZOOM | ABLE_FLASH | ABLE_SHUTTER;
	l->time_least = l->able & ABLE_SHUTTER ? 250 : 13760; l->time_most = 30000000;
	l->widest = 350; l->narrowest = l->able & ABLE_APERTURE ? 2200 : 350; l->focal_least = 160; l->focal_most = l->able & ABLE_ZOOM ? 500 : 160; l->closest = l->able & ABLE_FOCUS ? 4000 : 0;
	l->state.focal = 160;
	l->magic = LIVE_MAGIC;
	unlink("/dev/a5100/scene");
	trigger_begin(l);
	for (unsigned next = now_ms();; next += 1000 / rate) {
		struct exposure e;
		int focal;
		unsigned at;
		FILE *scene;

		for (next = (int)(next - now_ms()) < 0 ? now_ms() : next; ; usleep(4000)) {	/* until it is time for the next picture, or for a photo */
			trigger_step();
			if ((int)(now_ms() - next) >= 0 || (l->photo_wanted != l->photo_taken && l->state.focus != FOCUS_SEARCHES && focus_seen == l->wish.focus_start))
				break;
		}
		scene = fopen("/dev/a5100/scene", "r");
		if (scene) {
			unsigned light = 0;

			up = 1;
			if (fscanf(scene, "%u %u %d %d %d %d", &light, &l->state.moving, &l->state.backlit, &here, &wait, &up) > 0)	/* wait: seconds that a file takes. up: 0 pushes the flash down */
				need = stops(light);
			if (l->state.focus == FOCUS_RESTS)
				distance = here;
			fclose(scene);
		}

		if (l->photo_done != l->photo_taken && (int)(now_ms() - finished[(l->photo_done + 1) % LIVE_PHOTOS]) >= 0) {	/* before the next photo, so that a photo is seen as late as it may come */
			unsigned number = l->photo_done + 1;

			if (give_all(a[1], number, l->photo[number % LIVE_PHOTOS].raw))
				l->photo_error[number % LIVE_PHOTOS] = number;
			l->photo_done = number;
			syscall(SYS_futex, &l->photo_done, 1 /* wake */, 100, 0, 0, 0);
		}
		trigger_row();
		if (l->photo_wanted != l->photo_taken && l->state.focus != FOCUS_SEARCHES && focus_seen == l->wish.focus_start) {	/* else it waits for the focus */
			unsigned number = l->photo_taken + 1, before = finished[(number - 1) % LIVE_PHOTOS];
			struct live_wish photo;

			memcpy(&photo, (void *)&l->photo[number % LIVE_PHOTOS], sizeof(photo));
			e = decide(&photo, need, l, &off);
			printf("photo %u: %u us, ISO %u, f/%u, %d thirds off, white %u, flash %u, quality %u, distance %d, lines %u, half %u, focus at %u %u\n", number, amount(e.time), ISO(e.gain), aperture_name(e.aperture), thirds(off), photo.kelvin, photo.flash, photo.quality, photo.focus == FOCUS_BY_HAND ? photo.distance : distance, photo.lines, photo.half, photo.focus_x, photo.focus_y);
			printf("photo %u raw: %u\n", number, photo.raw);
			printf("photo %u looks: style %u, contrast %d, saturation %d, sharpness %d, effect %u\n", number, photo.style, photo.contrast, photo.saturation, photo.sharpness, photo.effect);
			printf("photo %u light: noise %u, range %u\n", number, photo.noise, photo.range);
			printf("photo %u measure: red %u, blue %u, amber %d, green %d\n", number, white_wished(&photo, found).red, white_wished(&photo, found).blue, photo.white_amber, photo.white_green);
			printf("photo %u focus: mode %u, size %u %u, on %u, early %u, by %d, live view holds %u, locked %u at %u %u\n", number, photo.focus, photo.focus_size, photo.focus_high, photo.focus_on, photo.focus_early, photo.focus_by, wish.hold, l->state.lock, l->state.locked.x, l->state.locked.y);
			printf("photo %u flash: more %d, ready %u\n", number, photo.flash_more, l->state.flash_ready);
			if (up && (photo.flash >= FLASH_ALWAYS || (photo.flash == FLASH_IF_DARK && ISO(e.gain) > 800)))
				flash_from = now_ms();
			printf("photo %u drive: warmer %d, %u photos wait, first %u, most %u, ISO most %u\n", number, photo.warmer, l->photo_taken - l->photo_done, photo.time_first, photo.time_most, photo.iso_most);
			l->photo_began = number;
			usleep(100000 + amount(e.time));
			finished[number % LIVE_PHOTOS] = (number > 1 && (int)(before - now_ms()) > 0 ? before : now_ms()) + wait * 1000;
			l->photo_taken = number;
			review(l, number);
		}
		{
			struct live_wish old = wish;

			wishes_read(l, &wish, &heard);
			if (wish.closer != old.closer || wish.closer && (wish.closer_x != old.closer_x || wish.closer_y != old.closer_y))
				printf("closer %u at %u %u\n", wish.closer, wish.closer_x, wish.closer_y);
			if (wish.white_measure != old.white_measure)
				white_from = now_ms();
			if (wish.hold != old.hold)
				printf("controls: hold %u\n", wish.hold);
		}
		if (l->wanted == seen)
			continue;
		seen = l->wanted;
		if (wish.focus_start != focus_seen) {
			focus_seen = wish.focus_start;
			moved = 0;
			focus_from = now_ms();
			l->state.focus = FOCUS_SEARCHES;
		}
		if (wish.focus_stop != focus_stop) {
			focus_stop = wish.focus_stop;
			l->state.focus = FOCUS_RESTS;
		}
		if (wish.focus == FOCUS_ONCE && wish.focus_on && l->state.focus == FOCUS_SHARP && !moved && now_ms() - focus_from > 3000) {	/* the subject moves once, and the camera follows it */
			moved = 1;
			focus_from = now_ms();
			l->state.focus = FOCUS_SEARCHES;
		}
		if (l->state.focus == FOCUS_SEARCHES && now_ms() - focus_from > (moved ? 3000 : 600)) {	/* moved: the app has to see a picture with this state, and a busy machine makes less than two in a second */
			int found = wish.focus_x >= 500 || wish.focus_y >= 500;

			distance = found_at = found ? here : 0;
			l->state.focus_windows = (l->state.face_main && place_parts(&wish)) || l->state.lock ? FOCUS_ON_ONE : !wish.focus_size ? 3 << 7 : wish.focus_size < 250 ? 1 : 1 << 4;	/* the camera chose two of 5 x 3 places, or one of 3 x 3 */
			l->state.focus = found ? FOCUS_SHARP : FOCUS_NOT_FOUND;
		}
		if (wish.focus == FOCUS_ONCE && wish.focus_by && l->state.focus != FOCUS_SEARCHES)
			distance = found_at + wish.focus_by;
		if (wish.focus == FOCUS_BY_HAND)
			distance = wish.distance;
		else if (wish.focus == FOCUS_FOLLOW && l->state.focus == FOCUS_RESTS) {
			distance = here;
			l->state.focus = FOCUS_SHARP;
		}
		if (l->state.white_measured != wish.white_measure && now_ms() - white_from > 600) {
			l->state.white_red = found.red;
			l->state.white_blue = found.blue;
			l->state.white_measured = wish.white_measure;
		}
		focal = l->state.focal + wish.zoom * 5;
		l->state.focal = focal < (int)l->focal_least ? (int)l->focal_least : focal > (int)l->focal_most ? (int)l->focal_most : focal;
		e = decide(&wish, need, l, &off);
		l->state.photo_us = amount(e.time); l->state.photo_iso = ISO(e.gain); l->state.photo_aperture = aperture_name(e.aperture);
		l->state.exposure_us = 10000; l->state.iso = 400; l->state.aperture = 350;
		l->state.off = thirds(off); l->state.settled = 1; l->state.distance = distance; l->state.flash_ready = !up ? FLASH_IS_DOWN : !flash_from || now_ms() - flash_from > 3000 ? FLASH_IS_READY : FLASH_IS_EMPTY;
		l->state.focus_number = focus_seen;
		off = off < -8 * STOP ? -8 * STOP : off > 6 * STOP ? 6 * STOP : off;
		at = now_ms();	/* the white bar goes over the picture in 4 s, so each picture shows when it was made. tools/movie_test.py reads that */
		draw((uint8_t *)l + LIVE_START + W * H * 2 * ((count + 1) % LIVE_PICTURES), at % 4000 * W / 4000, amount(off / 2 + 8 * STOP), white_wished(&wish, found), 1 + abs(distance - here) / 100);
		face(l, &wish, (uint8_t *)l + LIVE_START + W * H * 2 * ((count + 1) % LIVE_PICTURES));
		follow(l, &wish, (uint8_t *)l + LIVE_START + W * H * 2 * ((count + 1) % LIVE_PICTURES));
		memset((void *)l->state.bars, 0, sizeof(l->state.bars));
		for (unsigned i = 0; i < W * H; i += 97)
			l->state.bars[((uint8_t *)l)[LIVE_START + W * H * 2 * ((count + 1) % LIVE_PICTURES) + i * 2 + 1] / 4]++;
		l->picture_us[(count + 1) % LIVE_PICTURES] = at * 1000;
		__sync_synchronize();
		l->newest = ++count;
		syscall(SYS_futex, &l->newest, 1, 100, 0, 0, 0);
	}
}
