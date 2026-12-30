/* Tests what live view says about a scene (mainline/initramfs/scene.h) with drawn pictures. In the project's folder: gcc -O2 -Wall -Wno-unused -o build/scene_test tools/scene_test.c && build/scene_test */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../mainline/initramfs/scene.h"

static struct scene s;
static int bad;
#define CHECK(ok, ...) do { if (!(ok)) { bad++; printf("BAD: " __VA_ARGS__); } } while (0)

/* A room with things in it: around "level", with noise. shift: the camera or the picture has moved, in points. person: a dark figure 14 points wide, 0 for none. window: what is not in the middle gets this bright. */
static void look(int light, int level, double shift, int person, int window, int noise)
{
	for (int y = 0; y < WEIGHT_H; y++) {
		unsigned char line[WEIGHT_W];

		for (int x = 0; x < WEIGHT_W; x++) {
			int inside = x >= 25 && x < 55 && y >= 10, v = level + 30 * sin((x + shift) / 4.0) * cos(y / 5.0);

			if (window && !inside)
				v = window;
			if (person && x >= person && x < person + 14 && y > 8)
				v = level / 3;
			v += rand() % (2 * noise + 1) - noise;
			line[x] = v < 0 ? 0 : v > 255 ? 255 : v;
		}
		scene_line(&s, y, line);
	}
	scene_done(&s, light);
}

int main(void)
{
	for (int level = 20; level < 220; level += 20) {
		look(1, level, 0, 0, 0, 12);
		for (int i = 0; i < 100; i++) {
			look(1, level, 0, 0, 0, 12);
			CHECK(!s.moving, "nothing moves, but %u thousandths at level %d\n", s.moving, level);
			CHECK(s.backlit < 3, "no light from behind, but %d at level %d\n", s.backlit, level);
		}
		look(1, level, .2, 0, 0, 12);
		CHECK(s.moving < 20, "a hand that shakes a little: %u at level %d\n", s.moving, level);
	}
	look(1, 120, 0, 0, 0, 5);
	for (int x = 1; x < 60; x += 8) {
		look(1, 120, 0, x, 0, 5);
		CHECK(s.moving >= 80 && s.moving < 400, "a person walks by: %u at %d\n", s.moving, x);
	}
	look(1, 120, 0, 0, 0, 5);
	look(1, 120, 8, 0, 0, 5);
	CHECK(s.moving > 300, "the camera turns: %u\n", s.moving);
	look(1, 120, 8, 0, 0, 5);
	look(2, 130, 8, 0, 0, 5);
	CHECK(!s.moving, "another exposure is no movement: %u\n", s.moving);
	look(2, 160, 8, 0, 0, 5);
	CHECK(!s.moving, "a lamp that flickers is no movement: %u\n", s.moving);
	look(3, 60, 0, 0, 200, 5);
	CHECK(s.backlit >= 9 && s.backlit <= 11, "light from behind, 3.5 stops: %d thirds\n", s.backlit);	/* 2 * log2(200 / 60) stops */
	look(3, 180, 0, 0, 200, 5);
	CHECK(s.backlit < 3, "a bright subject before a bright wall: %d\n", s.backlit);
	look(3, 30, 0, 0, 90, 5);
	CHECK(!s.backlit, "a dark picture has no light from behind: %d\n", s.backlit);
	look(3, 220, 0, 0, 60, 5);
	CHECK(!s.backlit, "a bright subject before a dark wall: %d\n", s.backlit);
	printf("%s\n", bad ? "BAD" : "all good");
	return !!bad;
}
