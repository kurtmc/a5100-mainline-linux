#pragma once
/*
 * What live view says about the scene, for the mode Auto of the camera app: how much of the picture moves, and whether the light comes from behind.
 * It takes the points that are read for the brightness anyway, 80x45 of them, and sees them as 16x9 cells of 5x5 points. tools/scene_test.c tests it.
 */
#include "../android/camera/decide.h"

enum { CELLS_W = WEIGHT_W / 5, CELLS_H = WEIGHT_H / 5, CELLS = CELLS_W * CELLS_H, CELL_POINTS = 25 };
#define CELL_CHANGE	10	/* a cell whose brightness (0 to 255) changes by more than this moves. Noise changes it by 1 or 2 */
#define BEHIND_BRIGHT	120	/* the least brightness around the middle that can be a light from behind */

struct scene {
	unsigned short cell[CELLS], before[CELLS];
	int light;		/* the exposure of the picture in "before", 0 if there is none */
	unsigned int moving;	/* thousandths of the picture that changed since the last measurement */
	int backlit;		/* the middle is so many thirds of a stop darker than what is around it */
};

/* One line of points: their brightness */
static void scene_line(struct scene *s, unsigned int line, const unsigned char *bright)
{
	unsigned short *cell = s->cell + line / 5 * CELLS_W;

	if (!line)
		memset(s->cell, 0, sizeof(s->cell));
	for (int i = 0; i < CELLS_W; i++, bright += 5)
		cell[i] += bright[0] + bright[1] + bright[2] + bright[3] + bright[4];
}

/* All lines are there. light: the exposure of this picture. One with another exposure looks different everywhere, so only equal ones are compared. */
static void scene_done(struct scene *s, int light)
{
	unsigned int in = 0, out = 0, inside = 0, lighter = 0, darker = 0;

	for (int i = 0; i < CELLS; i++) {
		int x = i % CELLS_W, y = i / CELLS_W, middle = x >= 5 && x < 11 && y >= 2;	/* the subject, down to the lower edge */

		in += middle ? s->cell[i] : 0;
		out += middle ? 0 : s->cell[i];
		inside += middle;
		lighter += s->cell[i] > s->before[i] + CELL_CHANGE * CELL_POINTS;
		darker += s->cell[i] + CELL_CHANGE * CELL_POINTS < s->before[i];
	}
	/* The values of a picture are about the square root of the light, so the light differs by twice as many stops. */
	s->backlit = out > BEHIND_BRIGHT * CELL_POINTS * (CELLS - inside) && in * (CELLS - inside) < out * inside ? thirds(2 * (stops(out * inside) - stops(in * (CELLS - inside) + 1))) : 0;
	if (light == s->light)	/* what makes nearly everything lighter, or darker, is a lamp */
		s->moving = lighter > CELLS * 3 / 4 || darker > CELLS * 3 / 4 ? 0 : (lighter + darker) * 1000 / CELLS;
	s->light = light;
	memcpy(s->before, s->cell, sizeof(s->before));
}
