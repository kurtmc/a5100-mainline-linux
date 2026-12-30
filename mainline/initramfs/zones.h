#pragma once
/*
 * "Multi", the metering that Sony calls pattern metering: how bright a picture is for the photographer, and not on average. The picture is divided into 16x9 zones.
 * What the photographer means is where the focus is, or in the middle. The other zones have less to say, and the less the more they differ from that: a sky, a window behind somebody, the dark around a stage.
 * A dark middle can be somebody before a bright sky or a black cat on a grey floor, and a bright one somebody on a stage or a white plate on a table. The light around it decides: if it is as bright as daylight, or as dark as the night, it is
 * taken for the first.
 * Sony's software hardly follows any of this in a room: 46 pictures of its live view, most with something dark in the middle and a white table in front, fit best to an eighth of the way from the average to what the zones say
 * (zones_test.c with these pictures as arguments). So it is an eighth here, too. Out in the sun and at night, where nothing was recorded, it is more, but never more than a stop.
 * Everything is in stops (light.h), and nothing here has a threshold: a little change of the picture is a little change of the result, so the exposure does not swing. An even picture gives the same as its average.
 * The includer has decide.h. tools/zones_test.c tries it with scenes.
 */
enum { ZONE = 5, ZONES_W = WEIGHT_W / ZONE, ZONES_H = WEIGHT_H / ZONE, ZONES = ZONES_W * ZONES_H };	/* a zone has 5x5 of the points where the brightness is measured */
#define ZONE_BRIGHT	(5 * STOP / 2)	/* a zone that is so much brighter or darker than the subject counts least, and more does not matter */
#define ZONE_DARK	(7 * STOP / 2)
#define DAYLIGHT	(10 * STOP)	/* what is lit by lamps needs more light than this: 1/1000 s at f/1 and ISO 100. From two stops less on it is certainly daylight */
#define NIGHT		(13 * STOP)	/* what needs more than this is in the dark, certainly from two stops more on */
#define ZONES_ROOM	32		/* how much the zones count, of 256 */
#define ZONES_SURE	192		/* the same where it is certain what the dark or the bright middle is */

struct zones {
	unsigned char place[ZONES];	/* how much a zone belongs to the subject, 0 to 16 */
	unsigned int sum[ZONES_W];	/* of the squares of the brightness, for the row that is read now */
	short is[ZONES];		/* how much brighter than BRIGHTNESS, in stops */
};

static void zones_place(struct zones *z, const struct live_wish *w)
{
	int chosen = w->focus_size && w->focus != FOCUS_BY_HAND, cx = (chosen ? w->focus_x : 500) * ZONES_W * 2 / 1000, cy = (chosen ? w->focus_y : 500) * ZONES_H * 2 / 1000;	/* in halves of a zone */
	unsigned int radius = chosen ? 50 + w->focus_size / 2 : 220, fall = divide(15625 << 12, radius * radius);	/* thousandths of the picture. 16 for each zone further away, in these units */

	for (int y = 0; y < ZONES_H; y++)
		for (int x = 0; x < ZONES_W; x++) {
			int dx = 2 * x + 1 - cx, dy = 2 * y + 1 - cy, place = 16 - (int)((dx * dx + dy * dy) * fall >> 12);

			z->place[y * ZONES_W + x] = place < 0 ? 0 : place;
		}
}

/* All lines of a row are read. In a step of its own, so that nothing has to wait long: 16 zones take about 7 us. */
static void zones_row(struct zones *z, int row)
{
	for (int x = 0; x < ZONES_W; x++) {
		z->is[row * ZONES_W + x] = brighter_than_wanted(z->sum[x] * 1311 >> 15);	/* a 25th */
		z->sum[x] = 0;
	}
}

/* How much brighter than BRIGHTNESS the picture is, in stops. all: the same for its average. light: what it got (time + gain - aperture). */
static int zones_brighter(struct zones *z, int all, int light)
{
	int subject = 0, around = 0, sum = 0, places = 0, weights = 0, sure;

	for (int i = 0; i < ZONES; i++) {
		int is = up_to(z->is[i] - all, -4 * STOP, 4 * STOP);	/* black has no end */

		z->is[i] = is;
		subject += is * z->place[i];
		places += z->place[i];
		around += is;
	}
	subject = ratio(subject, places);
	around = ratio(around, ZONES);
	light -= all + around;	/* what is around needs this */
	sure = up_to(around > subject ? DAYLIGHT - light : light - NIGHT, 0, 2 * STOP);
	subject -= up_to(around - subject, -2 * STOP, 2 * STOP) * sure / (4 * STOP);
	for (int i = 0; i < ZONES; i++) {
		int more = up_to(z->is[i] - subject, -ZONE_DARK, ZONE_BRIGHT), weight;

		weight = 280 - (more > 0 ? more * 4 / 15 : -more * 4 / 21);	/* 256 less at both ends */
		weight *= z->place[i] + 2;
		sum += (more * weight) >> 6;
		weights += weight;
	}
	return all + up_to((subject + ratio(sum, weights >> 6)) * (ZONES_ROOM + sure * (ZONES_SURE - ZONES_ROOM) / (2 * STOP)) / 256, -STOP, STOP);
}

/* How far the exposure goes at once if it is so far off: a small way in halves, because a hand always shakes a little and moves edges from one zone to another. */
static int zones_calm(int off)
{
	return off - up_to(off / 2, -STOP / 4, STOP / 4);
}
