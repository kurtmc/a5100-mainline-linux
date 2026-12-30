/*
 * Tests mainline/initramfs/faces.h and people.h with drawn faces on a PC. gcc -O2 -Wall -Wno-unused-function -o build/faces_test tools/faces_test.c && build/faces_test [PICTURE.uyvy]
 * With a file of 640x360 points, U Y V Y, it only says which faces are in there.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>
#define LENS_SIMULATE
static unsigned int now_us(void) { return 0; }
static unsigned int ticks(void) { return 0; }
static unsigned int rd(unsigned int a) { return 0; }
static void wr(unsigned int a, unsigned int v) { }
static unsigned int port_rd(unsigned int r) { return 0; }
static void port_wr(unsigned int r, unsigned int v) { }
static void use_cores(unsigned long mask) { }
#include "../mainline/initramfs/glass.h"
#include "../mainline/initramfs/people.h"
#include "../mainline/android/camera/drawn_face.h"

static struct face_finder finder;
static unsigned char picture[640 * 360 * 2];
static int wrong;
#define CHECK(ok, ...) do { if (!(ok)) { printf("line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); wrong++; } } while (0)

static unsigned int find(struct live_face *to)
{
	faces_read(&finder, (const unsigned int *)picture);
	return faces_find(&finder, to);
}

/* Something that is no face: 0 a wall, 1 noise, 2 a chequered table, 3 books, 4 a grid of lamps */
static void scene(int kind)
{
	for (int y = 0; y < 360; y++)
		for (int x = 0; x < 640; x++) {
			int v = kind == 0 ? 120 : kind == 1 ? 90 + rand() % 60 : kind == 2 ? (x / 30 + y / 30) % 2 ? 190 : 60 : kind == 3 ? 60 + (x / 23 * 7919 % 13) * 12 : (x % 40 - 20) * (x % 40 - 20) + (y % 40 - 20) * (y % 40 - 20) < 90 ? 230 : 80;

			picture[(y * 640 + x) * 2 + 1] = v;
			picture[(y * 640 + x) * 2] = 128;
		}
}

static void faces(void)
{
	struct live_face f[LIVE_FACES];
	unsigned int n, found = 0, runs = 0, most = 0;

	for (int kind = 0; kind < 5; kind++) {
		scene(kind);
		n = find(f);
		CHECK(!n, "%u faces in scene %d", n, kind);
		printf("scene %d: %u windows, %u looks\n", kind, finder.windows, finder.looks);
		most = finder.looks > most ? finder.looks : most;
	}
	CHECK(most < 400000, "%u looks take too long", most);
	for (int half = 28; half < 120; half += half / 6)
		for (int x = half * 5 / 4; x < 640 - half * 5 / 4; x += 61)
			for (int y = half * 3 / 2; y < 360 - half * 3 / 2; y += 47, runs++) {
				int good;

				scene(runs % 2);
				face_draw(picture, x, y, half);
				n = find(f);
				good = n && abs((int)f[0].x * 640 / 1000 - x) < half / 2 && abs((int)f[0].y * 360 / 1000 - y) < half / 2 && f[0].size * 640 / 1000 > half && f[0].size * 640 / 1000 < half * 3;
				found += good && n == 1;
				if (!good || n != 1)
					printf("  half %d at %d %d: %u found, %u %u size %u\n", half, x, y, n, f[0].x * 640 / 1000, f[0].y * 360 / 1000, f[0].size * 640 / 1000);
			}
	printf("%u of %u drawn faces found\n", found, runs);
	CHECK(found * 100 >= runs * 95, "too few");
	scene(0);
	face_draw(picture, 150, 150, 40);
	face_draw(picture, 450, 200, 70);
	n = find(f);
	CHECK(n == 2 && f[0].size > f[1].size && f[0].x > 600 && f[1].x < 300, "two: %u, sizes %u %u", n, f[0].size, f[1].size);
}

/* scene(0) with a face, or without one if half is 0, and with noise that is another one every time. The answer of faces_same() */
static int still(int x, int half, int noise)
{
	scene(0);
	if (half)
		face_draw(picture, x, 180, half);
	for (int i = 1; noise && i < (int)sizeof(picture); i += 2)
		picture[i] += rand() % (2 * noise + 1) - noise;
	faces_read(&finder, (const unsigned int *)picture);
	return faces_same(&finder);
}

static void stands_still(void)
{
	finder.again = 0;
	for (int i = 0; i < 3 * FACES_AGAIN; i++)
		CHECK(still(300, 60, 12) == !!(i % FACES_AGAIN), "look %d at the same picture", i);
	for (int half = 28; half < 120; half += 20) {	/* the smallest face that is found has 28 */
		finder.again = 0;
		still(300, half, 12);
		CHECK(!still(300 + half / 4, half, 12), "a face of %d has moved", half);
		CHECK(still(300 + half / 4, half, 12), "a face of %d stands still", half);
		CHECK(!still(0, 0, 12), "a face of %d has gone", half);
		CHECK(!still(500, half, 12), "a face of %d has come", half);
	}
}

static void people(void)
{
	volatile struct live_state s = { 0 };
	struct live_wish w = { .faces = 1 };
	struct live_face a = { 300, 400, 90 }, b = { 700, 500, 120 }, both[2] = { b, a }, turned[2] = { { 305, 405, 95 }, { 700, 500, 90 } };
	static struct zones z;
	unsigned int missed = 0;

	people_seen(&s, &w, &a, 1, &missed);
	CHECK(s.faces == 1 && s.face_main == 1 && s.face[0].x == 300, "the only one");
	people_seen(&s, &w, both, 2, &missed);
	CHECK(s.faces == 2 && s.face_main == 2, "a larger one comes: %u", s.face_main);	/* it stays with the first one */
	people_seen(&s, &w, turned, 2, &missed);
	CHECK(s.face_main == 1, "they change places in the list: %u", s.face_main);
	for (int i = 0; i < 3; i++)
		people_seen(&s, &w, 0, 0, &missed);
	CHECK(s.face_main == 1 && s.faces == 2, "gone for a moment: %u", s.face_main);
	people_seen(&s, &w, 0, 0, &missed);
	CHECK(!s.face_main && !s.faces, "gone: %u", s.face_main);
	w.focus_x = 167; w.focus_y = 500; w.focus_size = w.focus_high = 333;
	people_seen(&s, &w, both, 2, &missed);
	CHECK(s.face_main == 2, "only one of them is in the zone: %u", s.face_main);
	people_seen(&s, &w, &b, 1, &missed);
	for (int i = 0; i < 4; i++)
		people_seen(&s, &w, &b, 1, &missed);
	CHECK(!s.face_main && s.faces == 1, "none in the zone: %u of %u", s.face_main, s.faces);
	people_forget(&s);
	CHECK(!s.faces, "switched off");
	w.focus_size = w.metering = 0;
	/* The metering of all of the picture: the zones around the face are what counts, and without a face the middle */
	people_meter(&z, w, &s);
	CHECK(z.place[4 * ZONES_W + 7] > 12 && z.place[4 * ZONES_W + 8] > 12 && !z.place[1 * ZONES_W + 14], "without a face the middle counts");
	for (int size = 60; size < 700; size += 90) {
		s.face_main = 2;
		*(struct live_face *)&s.face[1] = (struct live_face){ 906, 167, size };	/* the middle of the zone 14, 1 */
		people_meter(&z, w, &s);
		for (int i = 0; i < ZONES; i++)
			CHECK(z.place[i] <= z.place[1 * ZONES_W + 14], "a face of %d: zone %d counts more", size, i);
		CHECK(z.place[1 * ZONES_W + 14] > 12 && !z.place[7 * ZONES_W + 1] && (size > 400 || !z.place[4 * ZONES_W + 7]), "a face of %d: %u", size, z.place[1 * ZONES_W + 14]);
	}
}

int main(int n, char **a)
{
	faces_prepare(&finder);
	if (n > 1) {
		struct live_face f[LIVE_FACES];
		int fd = open(a[1], O_RDONLY);

		if (fd < 0 || read(fd, picture, sizeof(picture)) != sizeof(picture))
			return 2;
		for (int i = 0, all = find(f); i < all; i++)
			printf("%u %u, size %u\n", f[i].x, f[i].y, f[i].size);
		return 0;
	}
	faces();
	stands_still();
	people();
	printf("%s\n", wrong ? "BAD" : "ALL GOOD");
	return !!wrong;
}
