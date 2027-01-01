/*
 * Tests the queue of photos (mainline/initramfs/queue.h) with the real maker of JPEG files (still.h) and a pretend sensor, on a PC. In the project's folder:
 * gcc -O2 -Wall -Wno-unused -Wno-int-to-pointer-cast -o build/queue_test tools/queue_test.c && build/queue_test
 * The pretend sensor puts every photo in the one place that the hardware uses, as soon as the queue allows it, so photos are asked for much faster than files are made. Each photo has one brightness, its number, all over.
 * As in the camera it needs that place only after its light. So a photo begins while the one before it still leaves, but not if that one's file needs the raw picture, too, whose place is needed at once.
 * What queue_nice() is told is checked: the files hold back, but not while a photo waits for them, and not when the queue is nearly full.
 * A file with two of them was made while the next photo went over the picture. Checked are also the order, that no photo is lost or there twice, and that one that fails harms no other one.
 * With "ring" it is ring.h: each photo has its own raw picture, and the pretend hardware makes developed ones of them in two places. The raw picture is only the photo's number there, which is read when the development begins. So a raw or a developed picture that
 * somebody else still needed gives a wrong file, or a wrong picture in the look that each process takes first. Checked is also that no photo ever waits for a file as long as there are less than LIVE_PHOTOS of them.
 * With a style (style.h), less noise (finish.h) or HDR (hdr.h, three photos for a file) the pictures have noise, and every file must be the one that the same photo gives when nothing else happens.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MEM	"memory"	/* the camera's memory from address 0 on. Only the place of the picture takes room on the disk */
#define PRETEND	1
#define SIMULATE
static void sim_op_write(unsigned int what, unsigned int kind, unsigned int at, unsigned int value, unsigned int left) { }
static int sim_op_true(unsigned int what, unsigned int at, unsigned int value, int set) { return 1; }
static void stop(const char *why, unsigned int a, unsigned int b) { printf("STOP: %s %x %x\n", why, a, b); exit(1); }
static unsigned int now_us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000u + t.tv_nsec / 1000;
}
#include "../mainline/initramfs/light.h"
#include "../mainline/android/camera/decide.h"
#include "../mainline/initramfs/exif.h"
#include "../mainline/initramfs/jpeg.h"
static unsigned int slow_us;	/* the camera needs 20 times longer than a PC for a file */
#define jpeg_lines(...) (usleep(slow_us), jpeg_lines(__VA_ARGS__))
/* A part's copy ends at memory that nobody may read: a part that needs lines beside its own must have asked for them. */
static void *guarded(void *at, size_t size, int how, int flags, int fd, off_t from)
{
	enum { GUARD = 1 << 20 };
	char *p;

	if (!(flags & MAP_PRIVATE) || fd >= 0)
		return mmap(at, size, how, flags, fd, from);
	size = (size + 4095) & ~4095ul;
	p = mmap(0, size + 2 * GUARD, PROT_NONE, flags, fd, from);
	return p == MAP_FAILED || mprotect(p + GUARD, size, how) ? MAP_FAILED : p + GUARD;
}
static struct { int process, nice; } told[256];	/* what the processes of the last files have heard */
static void queue_nice(int process, int nice)
{
	static unsigned int next;

	for (int i = 0; i < 256; i++)
		if (told[i].process == process) {
			told[i].nice = nice;
			return;
		}
	told[next % 256].process = process;
	told[next++ % 256].nice = nice;
}
static int nice_of(int process)
{
	for (int i = 0; i < 256; i++)
		if (told[i].process == process)
			return told[i].nice;
	return 0;
}
#define mmap guarded
#include "../mainline/initramfs/still.h"
#include "../mainline/initramfs/ring.h"
#undef mmap

#define MEMINFO "meminfo"
static int bad;
#define CHECK(ok, ...) do { if (!(ok)) { bad++; printf("  BAD: " __VA_ARGS__); } } while (0)

enum { SENSOR_US = 20000, DEVELOPS_US = 30000 };
enum { FINE, SENSOR_FAILS, MAKER_DIES };
struct run {
	const char *name;
	unsigned int photos, half, memory;	/* memory: MB that the system says are left */
	unsigned int fails, how;		/* this photo does not work */
	unsigned int slow;			/* the asking side sleeps this long, in ms, between two photos */
	int bend, wide;				/* the lens correction, and 16:9. Only together with grain, the pictures without have nothing that could move */
	int grain, hdr;				/* less noise, and every photo with a number that hdr divides is one of three */
	int raw;				/* the files need the raw pictures, too */
	int style;				/* a Creative Style (style.h) with more sharpness, which needs lines of the parts beside it. Only together with grain */
	int ring;				/* 1: with ring.h. 2: and somebody looks at each photo first, for 50 ms */
};
static struct { unsigned int size, sum; } alone[40];

static volatile unsigned int *raw_place;	/* the number of the photo whose raw picture is there */

static unsigned char shade(unsigned int number) { return 40 + number * 5; }

/* Reads the brightness of all blocks back from a file: every one must have the same. Not a general decoder, it uses the marks between the parts and our own encoder: the same picture gives the same bytes. */
static int right(const char *name, unsigned int number, unsigned int half)
{
	static unsigned char got[JPEG_ROOM], want[JPEG_ROOM];
	static unsigned int lines[8 * WIDTH / 2];
	static struct jpeg j;
	unsigned int high = half == 2 ? MEDIUM_HEIGHT : half ? HEIGHT / 2 : HEIGHT, row = half == 2 ? MEDIUM_WIDTH : half ? HALF_ROW : WIDTH, size;
	int fd = open(name, O_RDONLY), last[3] = { 0 };

	if (fd < 0)
		return 0;
	size = read(fd, got, sizeof(got));
	close(fd);
	memset(lines, 0, sizeof(lines));
	for (unsigned int i = 0; i < 8 * WIDTH / 2; i++)
		lines[i] = 0x00800080 | shade(number) << 8 | (unsigned int)shade(number) << 24;
	j = (struct jpeg){ .out = want, .room = sizeof(want) };
	jpeg_head(&j, half == 2 ? MEDIUM_WIDTH : half ? WIDTH / 2 : WIDTH, high, 95, 0, row / 16 * (PIECE / 8));
	for (unsigned int n = 0; n * PIECE < high; n++) {
		memset(last, 0, sizeof(last));
		for (unsigned int y = n * PIECE; y < (n + 1) * PIECE && y < high; y += 8)
			(jpeg_lines)(&j, (unsigned char *)lines, row, 8, last);
		jpeg_end(&j, (n + 1) * PIECE < high ? 0xffd0 + (n & 7) : 0xffd9);
		j.bits = j.held = 0;
	}
	return size == j.size && !memcmp(got, want, size);
}

static unsigned int sum_of(const unsigned char *file, unsigned int size)
{
	unsigned int sum = 2166136261u;

	while (size--)
		sum = (sum ^ *file++) * 16777619;
	return sum;
}

static int same(const char *name, unsigned int number)
{
	static unsigned char got[JPEG_ROOM];
	int fd = open(name, O_RDONLY), size = fd < 0 ? 0 : read(fd, got, sizeof(got));

	close(fd);
	return size > 0 && size == (int)alone[number].size && sum_of(got, size) == alone[number].sum;
}

/* part: which of the three photos for HDR, or 0. They are 0, 1 and 2 stops apart. */
static void sensor(const struct run *r, unsigned int number, int part)
{
	static unsigned int *places[SPOTS], *place;
	unsigned int w = number * 4 + part, flat = shade(number) + part * 20, which = picture_at != PICTURE;

	if (!places[which])
		places[which] = (unsigned int *)picture_memory(picture_at, (PICTURE_SIZE + 4095) & ~4095u);
	place = places[which];
	for (unsigned int i = 0; i < PICTURE_SIZE / 4; i++) {
		unsigned int noise = r->grain || r->hdr ? (w = w * 1664525 + 1013904223) >> 8 & 0x0f070f07 : 0;

		place[i] = (0x00800080 | flat << 8 | flat << 24) + noise + (noise ? i / 750 % 100 * 0x01000100 : 0);
	}
}

/* What photo_take_automatic() in photo.h does with hdr.h and finish.h */
static void exposed(const struct run *r)
{
	hdr_exposure((struct exposure){ stops(10000), 2 * STOP, 0 }, stops(250));
	finish_set(hdr_finish((struct finish){ .grain = r->grain }));
}

static int parts_of(const struct run *r, unsigned int number)
{
	static const unsigned int bars[LIVE_BARS];

	return hdr_begin(r->hdr && !(number % r->hdr) ? RANGE_HDR + 2 : RANGE_OFF, bars);
}

/* What the file says about the photo. Only with noise: right() makes its files without. With it there is a small picture, which looks at all of the photo, too */
static const struct exif *details(const struct run *r)
{
	static struct exif e;

	exif_make(&e, 1798500000, &(struct facts){ .us = 20000, .iso = 400 });
	return r->grain || r->hdr ? &e : 0;
}

/* The files of all photos, each made in peace */
static void reference(const struct run *r)
{
	static unsigned char file[JPEG_ROOM];

	slow_us = 0;
	for (unsigned int n = 1; n <= r->photos; n++) {
		for (int parts = parts_of(r, n); parts--;) {
			hdr.left = parts;
			exposed(r);
			sensor(r, n, parts);
			if (parts)
				hdr_keep(picture_memory(picture_at, (PICTURE_SIZE + 4095) & ~4095u));
		}
		alone[n].size = picture_jpeg(file, JPEG_ROOM, 95, details(r), r->wide ? LINES_16_9 : HEIGHT, r->half, 0);
		alone[n].sum = sum_of(file, alone[n].size);
		CHECK(alone[n].size && (n == 1 || alone[n].sum != alone[n - 1].sum), "no reference for photo %u\n", n);
	}
}

/* The look at a photo before its file is made: nothing may change it meanwhile. */
static int looked(unsigned int number)
{
	const volatile unsigned int *p = picture_memory(picture_at, (PICTURE_SIZE + 4095) & ~4095u);
	int good = 1;

	for (int i = 0; i < 50; i++, usleep(1000))
		for (unsigned int at = i * 1000; at < PICTURE_SIZE / 4; at += PICTURE_SIZE / 40)
			good &= (p[at] >> 8 & 255) == shade(number);
	return good;
}

/* What serve.c does with a photo */
static int deliver(unsigned int number, const struct run *r, volatile struct place *place)
{
	if (r->raw) {
		usleep(30000);
		if (*raw_place != number)
			return 3;
	}
	queue_last(place);
	unsigned char *file = room(JPEG_ROOM);
	unsigned int size = picture_jpeg(file, JPEG_ROOM, 95, details(r), r->wide ? LINES_16_9 : HEIGHT, r->half, place);
	char name[40];
	int fd = open("new", O_WRONLY | O_CREAT | O_TRUNC, 0644);

	snprintf(name, sizeof(name), "photo%u", number % LIVE_PHOTOS);
	if (!place->turn)	/* two files at once would take twice as long, and both write "new" */
		return 2;
	return write(fd, file, size) != (int)size || !size || rename("new", name);
}

/* The pretend hardware develops: what was there is gone at once, and the picture is there at the end. It reads the raw picture all the time. */
static unsigned int develops(const struct development *d, unsigned int raw)
{
	picture_at = d->picture;
	if (!raw) {
		memset((void *)picture_memory(picture_at, (PICTURE_SIZE + 4095) & ~4095u), 0x55, PICTURE_SIZE);
		return raw_place[(d->raw - RAW_AT) / RAW_NEXT];
	}
	CHECK(raw == raw_place[(d->raw - RAW_AT) / RAW_NEXT], "photo %u lost its raw picture while it was developed\n", raw / 4);
	return 0;
}

/* serve.c with "ring=1" and a sensor that is much faster than the files */
static void test_ring(const struct run *r)
{
	static struct live_shared shared;
	static struct queue q;
	static struct ring ring;
	static volatile unsigned int *answers;
	struct development now = { 0 };
	unsigned int number = 0, seen = 0, most = 0, asked = 0, begin = now_us(), files = 0, ends = 0, count = 0, ready_at = 0, longest = 0, again = 0, file_from = 0, idle = 0, ahead = 0, raw = 0;
	int parts = 0, saving = 0, status, before = bad;

	memset(&shared, 0, sizeof(shared));
	memset(&q, 0, sizeof(q));
	memset(&ring, 0, sizeof(ring));
	if (!answers)
		answers = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	queue_begin(&q);
	q.ring = 1;
	slow_us = r->half ? 4000 : 3000;
	while (seen < r->photos && now_us() - begin < 60000000) {
		if (shared.photo_wanted < r->photos && shared.photo_wanted - seen < LIVE_PHOTOS && now_us() - asked >= r->slow * 1000) {
			shared.photo_wanted++;
			asked = now_us();
		}
		for (; seen != shared.photo_done; seen++) {
			unsigned int n = seen + 1, failed = shared.photo_error[n % LIVE_PHOTOS] == n;
			char name[40];

			snprintf(name, sizeof(name), "photo%u", n % LIVE_PHOTOS);
			CHECK(failed == (n == r->fails), "photo %u %s\n", n, failed ? "failed" : "should have failed");
			if (!failed)
				CHECK(r->grain || r->hdr ? same(name, n) : right(name, n, r->half), "the file of photo %u is not photo %u\n", n, n);
			files += !unlink(name);
		}
		queue_step(&q, &shared);
		ring_step(&q, &ring);
		most = q.taken - q.done > most ? q.taken - q.done : most;
		if (q.taken != q.done && !q.place[(q.done + 1) % LIVE_PHOTOS].turn && q.process[(q.done + 1) % LIVE_PHOTOS]) {
			idle += file_from ? now_us() - file_from : 0;	/* no file is made now */
			file_from = now_us();
		} else {
			file_from = 0;
		}
		if (saving && waitpid(saving, &status, WNOHANG))
			saving = 0;
		if (ends && (int)(now_us() - ends) >= 0) {
			sensor(r, raw / 4, raw % 4);
			develops(&now, raw);
			ring_over(&q, &ring, &now, 0);
			if (now.done) {
				*now.done = now.picture;
				wake(now.done);
			}
			ends = 0;
		}
		if (!ends && !saving && !parts && (shared.photo_wanted == number || ring_full(&q)) && ring_later(&q, &ring, &now)) {
			ahead += now.photo != q.done + 1;
			again += !now.done;
			ring_begins(&ring, &now);
			raw = develops(&now, 0);
			ends = (now_us() + DEVELOPS_US) | 1;
		}
		if ((shared.photo_wanted == number && !parts) || saving || ends) {
			ready_at = 0;
			usleep(300);
			continue;
		}
		ready_at = ready_at ? ready_at : now_us();
		if (ring_full(&q) || (r->hdr && ring_place(&q, &ring, number + !parts) < 0)) {
			usleep(300);
			continue;
		}
		if (now_us() - ready_at > longest)
			longest = now_us() - ready_at;
		ready_at = 0;
		number += !parts;
		if (!parts)
			parts = parts_of(r, number);
		hdr.left = --parts;
		exposed(r);
		raw_place[(ring_raw(number) - RAW_AT) / RAW_NEXT] = number * 4 + parts;
		volatile struct place *place = parts ? 0 : queue_next(&q);
		volatile unsigned int *done = answers + count++ % 64;
		int process = 0, fails = number == r->fails && r->how == SENSOR_FAILS;
		*done = 0;
		if (!(process = fork())) {
			while (!*done)
				sleep_while(done, 0);
			picture_at = *done;
			if (picture_at == PHOTO_FAILED)
				exit(1);
			if (parts) {
				hdr_keep(picture_memory(picture_at, (PICTURE_SIZE + 4095) & ~4095u));
				exit(0);
			}
			if (number == r->fails)
				raise(SIGKILL);
			if (r->ring == 2 && !looked(number))
				exit(4);
			picture_at = ring_wait(place);
			exit(!picture_at ? 5 : deliver(number, r, place));
		}
		usleep(SENSOR_US);
		now = (struct development){ .photo = fails ? 0 : number, .raw = ring_raw(number), .done = (volatile int *)done };
		if (fails) {
			*done = PHOTO_FAILED;
			wake(done);
			waitpid(process, 0, 0);
			process = 0;
		} else {
			ring_choose(&q, &ring, &now, parts || hdr.steps);
			if (now.picture) {
				raw = develops(&now, 0);
				ends = (now_us() + DEVELOPS_US) | 1;
			}
		}
		if (parts) {
			saving = process;
			continue;
		}
		shared.photo_taken = number;
		queue_add(&q, process);
		hdr_end();
	}
	picture_at = PICTURE;
	CHECK(seen == r->photos, "only %u of %u photos came\n", seen, r->photos);
	CHECK(files == r->photos - !!r->fails, "%u files\n", files);
	CHECK(waitpid(-1, 0, WNOHANG) < 0 && errno == ECHILD, "a process is left\n");
	CHECK(r->photos > LIVE_PHOTOS || r->hdr || longest < 20000, "a photo waited %u ms, and only files were in its way\n", longest / 1000);
	CHECK(most == (r->slow ? 1 : r->photos < LIVE_PHOTOS ? r->photos : LIVE_PHOTOS) || r->hdr || r->fails, "only %u at once\n", most);
	CHECK(r->slow || r->hdr || r->fails || again, "nothing was developed again, so this tested nothing\n");
	printf("%s ring, %s: %u photos in %u ms, up to %u at once, %u developed again and %u ahead of time, no file was made for %u ms, the longest wait %u ms\n", bad == before ? "good" : "BAD ", r->name, seen, (now_us() - begin) / 1000, most, again, ahead, idle / 1000, longest / 1000);
	munmap((void *)q.place, 4096);
}

static void test(struct run r)
{
	static struct live_shared shared;
	static struct queue q;
	int parts = 0, saving = 0, status, lazy = 0;
	unsigned int number = 0, seen = 0, most = 0, copies = 0, asked = 0, begin = now_us(), files = 0, longest = 0, last = 0, left = 0, slowest = 0, refused = 0, poor = 0;
	int before = bad;
	FILE *f = fopen(MEMINFO, "w");

	fprintf(f, "MemTotal:         672000 kB\nMemFree:           40000 kB\nMemAvailable:   %8u kB\n", r.memory << 10);
	fclose(f);
	queue_memory = MEMINFO;
	unbend = r.bend ? BEND_ALL : 0;
	static struct style style;
	photo_style = style_make(&style, &(struct live_wish){ .style = r.style, .sharpness = r.style ? 3 : 0 }) ? &style : 0;
	if (r.grain || r.hdr)
		reference(&r);
	if (r.ring) {
		test_ring(&r);
		return;
	}
	begin = now_us();
	memset(&shared, 0, sizeof(shared));
	memset(&q, 0, sizeof(q));
	queue_begin(&q);
	slow_us = r.half ? 4000 : 3000;	/* a quarter of a second for a file with 6 megapixels, 0.4 s with 24 */
	while (seen < r.photos && now_us() - begin < 60000000) {
		/* the side of Android */
		if (shared.photo_wanted < r.photos && shared.photo_wanted - seen < LIVE_PHOTOS && now_us() - asked >= r.slow * 1000) {
			shared.photo_wanted++;
			asked = now_us();
		}
		for (; seen != shared.photo_done; seen++) {
			unsigned int n = seen + 1, failed = shared.photo_error[n % LIVE_PHOTOS] == n;
			char name[40];

			snprintf(name, sizeof(name), "photo%u", n % LIVE_PHOTOS);
			CHECK(failed == (n == r.fails), "photo %u %s\n", n, failed ? "failed" : "should have failed");
			if (failed)
				CHECK(access(name, F_OK), "photo %u failed, but there is a file\n", n);
			else
				CHECK(r.grain || r.hdr ? same(name, n) : right(name, n, r.half), "the file of photo %u is not photo %u\n", n, n);
			files += !unlink(name);
		}
		/* the side of the camera */
		queue_step(&q, &shared);
		most = q.taken - q.done > most ? q.taken - q.done : most;
		if (saving && waitpid(saving, &status, WNOHANG))
			saving = 0;
		unsigned int was = q.poor;
		int ready = queue_ready(&q, r.raw), busy = !queue_free(&q), leaves = busy && q.place[q.taken % LIVE_PHOTOS].leave;
		refused += leaves && !ready;
		poor += !was && q.poor;
		for (unsigned int n = q.done + 1; n - 1 != q.taken; n++) {
			int process = q.process[n % LIVE_PHOTOS], waiting = q.taken - q.done;

			if (!process || !q.nice[n % LIVE_PHOTOS])	/* or it has not begun */
				continue;
			CHECK(nice_of(process) == q.nice[n % LIVE_PHOTOS], "photo %u heard %d instead of %d\n", n, nice_of(process), q.nice[n % LIVE_PHOTOS]);
			if (n == q.taken && leaves)
				CHECK(nice_of(process) < 0, "photo %u holds back with %d, although the next one waits for its place\n", n, nice_of(process));
			else if (waiting > 4)
				CHECK(nice_of(process) < 0, "%d photos wait, and photo %u holds back with %d\n", waiting, n, nice_of(process));
			else if (waiting < 3 && q.place[n % LIVE_PHOTOS].left[0] + !q.place[n % LIVE_PHOTOS].leave)
				lazy += nice_of(process) == 10;
		}
		if (busy && !left && q.place[q.taken % LIVE_PHOTOS].leave)
			left = now_us();
		if (!busy && left) {
			slowest = now_us() - left > slowest ? now_us() - left : slowest;
			left = 0;
		}
		if ((shared.photo_wanted == number && !parts) || saving || !ready) {
			usleep(300);
			continue;
		}
		number += !parts;
		if (!parts)
			parts = parts_of(&r, number);
		hdr.left = --parts;
		exposed(&r);
		CHECK(shared.photo_wanted - shared.photo_done <= LIVE_PHOTOS, "too many photos at once\n");
		if (last && now_us() - last > longest)
			longest = now_us() - last;
		if (q.taken == number - 1 && (!hdr.steps || parts == 2))
			copies += q.taken != q.done && q.process[q.taken % LIVE_PHOTOS] && q.place[q.taken % LIVE_PHOTOS].leave;
		*raw_place = number;			/* at once */
		usleep(SENSOR_US);
		for (; queue_step(&q, &shared), !queue_free(&q); usleep(300)) ;	/* photo_take() in photo.h, and place_free() in serve.c */
		if (left) {
			slowest = now_us() - left > slowest ? now_us() - left : slowest;
			left = 0;
		}
		sensor(&r, number, parts);		/* whoever still reads there gets a wrong picture */
		if (parts) {
			saving = fork();
			if (!saving) {
				hdr_keep(picture_memory(PICTURE, (PICTURE_SIZE + 4095) & ~4095u));
				exit(0);
			}
			continue;
		}
		shared.photo_taken = number;
		volatile struct place *place = queue_next(&q);
		int process = 0;
		if (!(number == r.fails && r.how == SENSOR_FAILS) && !(process = fork())) {
			if (number == r.fails)
				raise(SIGKILL);
			exit(deliver(number, &r, place));
		}
		queue_add(&q, process);
		hdr_end();
		last = now_us();
	}
	CHECK(seen == r.photos, "only %u of %u photos came\n", seen, r.photos);
	CHECK(files == r.photos - !!r.fails, "%u files\n", files);
	CHECK(waitpid(-1, 0, WNOHANG) < 0 && errno == ECHILD, "a process is left\n");
	CHECK(r.raw ? refused : !refused, "%u times a photo %s for the place of the picture\n", refused, r.raw ? "did not wait" : "waited before its light");
	CHECK(lazy, "one or two files never held back\n");
	if (r.bend)
		CHECK(slowest < (now_us() - begin) / r.photos / 6, "the next photo waited %u ms for the copy: work that could come later was done before it\n", slowest / 1000);	/* compared with the time for a file, because other programs make both longer */
	CHECK(r.memory < 200 ? poor >= r.photos - 1 && q.least == r.memory << 10 : !poor, "%u times a photo waited for memory, with %u MB, and the log says %u\n", poor, r.memory, q.least >> 10);
	if (r.memory < 200)
		CHECK(!copies && most == 1, "copies without memory for them\n");
	else if (!r.slow)
		CHECK(copies >= r.photos / 2 && most > 1 + (r.hdr != 1), "only %u copies: the files were not slower than the photos, so this tested nothing\n", copies);
	else
		CHECK(!copies, "%u copies, although every photo had time\n", copies);
	printf("%s %s: %u photos in %u ms, up to %u at once, %u copies, the longest wait for the place %u ms, for a copy %u ms\n", bad == before ? "good" : "BAD ", r.name, seen, (now_us() - begin) / 1000, most, copies, longest / 1000, slowest / 1000);
	munmap((void *)q.place, 4096);
}

/* The size M against exact maths: each new point has the mean of what it covers, and nothing is read from beyond the picture. */
static void test_medium(unsigned int lines, unsigned int high)
{
	static unsigned int in[WIDTH / 2 * (HEIGHT + 1)], out[8 * MEDIUM_WIDTH / 2];
	const double across = (double)WIDTH / MEDIUM_WIDTH, down = (double)lines / high;
	unsigned int most = 0, before = bad;

	for (unsigned int i = 0; i < WIDTH / 2 * lines; i++)
		in[i] = rand() ^ rand() << 16;
	for (unsigned int i = WIDTH / 2 * lines; i < WIDTH / 2 * (HEIGHT + 1); i++)
		in[i] = 0;
	for (unsigned int y = 0; y < high; y += 8) {
		if (y > 40 && y < high - 40 && y % 400)
			continue;
		lines_read_medium(out, in, y, lines);
		for (unsigned int i = 0; i < 8 * MEDIUM_WIDTH * 2; i++) {
			unsigned int row = y + i / (MEDIUM_WIDTH * 2), byte = i % (MEDIUM_WIDTH * 2), by = byte & 1 ? 2 : 4, from = byte & 1 ? 1 : byte & 3, x = byte / by;
			double sum = 0;

			for (int r = row * down; r < (row + 1) * down && r < (int)lines; r++)
				for (int c = x * across; c < (x + 1) * across && c < WIDTH * 2 / (int)by; c++) {
					double high_part = (r + 1 < (row + 1) * down ? r + 1 : (row + 1) * down) - (r > row * down ? r : row * down), wide_part = (c + 1 < (x + 1) * across ? c + 1 : (x + 1) * across) - (c > x * across ? c : x * across);

					sum += high_part * wide_part * ((unsigned char *)in)[r * WIDTH * 2 + c * by + from];
				}
			sum = sum / across / down - ((unsigned char *)out)[i];
			sum = sum < 0 ? -sum : sum;
			most = sum > most ? sum : most;
		}
	}
	CHECK(most <= 5, "%u lines: a point is %u away from the right value\n", lines, most);
	printf("%s size M from %u lines, at most %u away from the exact values\n", bad == before ? "good" : "BAD ", lines, most);
}

int main(int count, char **words)
{
	int only = count > 1 && !strcmp(words[1], "ring");
	static const struct run runs[] = {
		{ "24 megapixels", 12, 0, 1000 }, { "6 megapixels", 30, 1, 1000 }, { "12 megapixels", 12, 2, 1000 }, { "no memory for copies", 6, 0, 150 }, { "single photos", 4, 0, 1000, .slow = 1500 }, { "raw pictures", 6, 0, 1000, .raw = 1 },
		{ "less noise", 8, 0, 1000, .grain = 2 }, { "less noise, 6 megapixels", 10, 1, 1000, .grain = 3 }, { "less noise, 12 megapixels", 8, 2, 1000, .grain = 1 }, { "all work", 6, 0, 1000, .bend = 1, .grain = 3 }, { "all work, 16:9", 6, 0, 1000, .bend = 1, .wide = 1, .grain = 3 },
		{ "all work, 6 megapixels", 6, 1, 1000, .bend = 1, .grain = 3 }, { "all work, 12 megapixels, 16:9", 6, 2, 1000, .bend = 1, .wide = 1, .grain = 3 }, { "every third photo HDR", 9, 0, 1000, .grain = 1, .hdr = 3 }, { "only HDR", 5, 1, 1000, .hdr = 1 },
		{ "all work and a style", 6, 0, 1000, .bend = 1, .grain = 3, .style = 1 }, { "all work and a style, 16:9", 6, 0, 1000, .bend = 1, .wide = 1, .grain = 3, .style = 1 },
		{ "less noise and a style, 6 megapixels", 10, 1, 1000, .grain = 3, .style = 1 }, { "all work and a style, 12 megapixels", 6, 2, 1000, .bend = 1, .grain = 3, .style = 1 }, { "HDR and a style", 5, 0, 1000, .grain = 1, .hdr = 2, .style = 5 },
		{ "the sensor fails", 9, 1, 1000, 4, SENSOR_FAILS }, { "the first one fails", 5, 1, 1000, 1, SENSOR_FAILS }, { "a process dies", 9, 1, 1000, 4, MAKER_DIES }, { "the last one fails", 7, 0, 1000, 7, MAKER_DIES },
		{ "24 megapixels", 6, 0, .ring = 2 }, { "24 megapixels, for longer", 20, 0, .ring = 1 }, { "6 megapixels", 30, 1, .ring = 2 }, { "single photos", 4, 0, .slow = 1500, .ring = 2 }, { "less noise and a style", 8, 0, .grain = 3, .bend = 1, .style = 1, .ring = 1 },
		{ "every third photo HDR", 9, 0, .grain = 1, .hdr = 3, .ring = 1 }, { "only HDR", 5, 1, .hdr = 1, .ring = 1 }, { "the sensor fails", 9, 1, 0, 4, SENSOR_FAILS, .ring = 1 }, { "a process dies", 9, 1, 0, 4, MAKER_DIES, .ring = 2 },
	};
	char folder[] = "build/queue_test.XXXXXX";	/* of its own: two tests at once took each other's photos */
	int fd = mkdtemp(folder) && !chdir(folder) ? open(MEM, O_RDWR | O_CREAT, 0600) : -1;

	setvbuf(stdout, 0, _IOLBF, 0);
	if (fd < 0 || ftruncate(fd, 0) || ftruncate(fd, 0xc0000000))
		return 1;
	close(fd);
	raw_place = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	test_medium(HEIGHT, MEDIUM_HEIGHT);
	test_medium(LINES_16_9, MEDIUM_16_9);
	for (unsigned int i = 0; i < sizeof(runs) / sizeof(*runs); i++)
		if (!only || runs[i].ring)
			test(runs[i]);
	unlink(MEM);
	unlink(MEMINFO);
	for (unsigned int i = 0; i < LIVE_PHOTOS; i++) {
		char name[16];

		snprintf(name, sizeof(name), "photo%u", i);
		unlink(name);
	}
	unlink("new");
	if (chdir("../..") || rmdir(folder))
		printf("the folder %s stays\n", folder);
	printf("%s\n", bad ? "BAD" : "all good");
	return !!bad;
}
