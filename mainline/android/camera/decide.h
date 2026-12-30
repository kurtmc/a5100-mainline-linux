#pragma once
/* What the camera does about the photographer's wishes. Shared by the camera program (initramfs/serve.c) and by the one that stands in for it in the emulator (stand_in.c). */
#include "../../initramfs/light.h"
#include "../../initramfs/white.h"
#include "shared.h"

#define ISO(gain)	((divide(amount((gain) + 8 * STOP) * 25, 64) + 5) / 10 * 10)

#define AUTO_ISO	3200	/* the camera chooses up to this one by itself */

/* Copies the wishes if they are complete. Returns whether they have changed. */
static int wishes_read(volatile struct live_shared *s, struct live_wish *to, unsigned int *seen)
{
	unsigned int number = s->wishes;

	if (number == *seen || number & 1)
		return 0;
	__sync_synchronize();
	for (unsigned int i = 0; i < sizeof(*to) / 4; i++)
		((unsigned int *)to)[i] = ((const volatile unsigned int *)&s->wish)[i];
	__sync_synchronize();
	if (s->wishes != number)
		return 0;
	*seen = number;
	return 1;
}

/* 100 times the f-numbers, as photographers write them, a third of a stop apart */
static const unsigned short apertures[] = { 100, 110, 120, 140, 160, 180, 200, 220, 250, 280, 320, 350, 400, 450, 500, 560, 630, 710, 800, 900, 1000, 1100, 1300, 1400, 1600, 1800, 2000, 2200, 2500, 2900, 3200 };

/* The nearest of them, in stops, and the other way round. What a lens really has differs a little: f/3.5 is 3.64 on the 16-50 mm. */
static int aperture_stops(unsigned int hundredths)
{
	unsigned int i = 0;

	while (i + 1 < sizeof(apertures) / sizeof(*apertures) && hundredths > (unsigned int)(apertures[i] + apertures[i + 1]) / 2)
		i++;
	return i * THIRD;
}
static unsigned int aperture_name(int a)
{
	unsigned int i = a <= 0 ? 0 : (a + THIRD / 2) / THIRD;

	return apertures[i < sizeof(apertures) / sizeof(*apertures) ? i : sizeof(apertures) / sizeof(*apertures) - 1];
}

/* The slowest time that the camera chooses while there is more gain: 1/50 s, or with a long lens 1 s / its focal length on 35 mm film, as photographers do it by hand */
static int time_steady(unsigned int focal)
{
	int hand = stops(10000000 * 2 / 3) - stops(focal + !focal);

	return hand < stops(2 * STEADY) ? hand : stops(2 * STEADY);
}

static struct limits limits_of(const volatile struct live_shared *s)
{
	return (struct limits){ stops(s->time_least), time_steady(s->state.focal), stops(500000), stops(AUTO_ISO) - stops(100), aperture_stops(s->widest), aperture_stops(s->narrowest) };
}

/* What a scene mode wants instead of the camera's own limits. What the photographer set by hand is not touched. */
static void limits_wished(struct limits *l, const struct live_wish *w, int time_most)
{
	if (w->time_most)
		l->time_most = stops(w->time_most) < time_most ? stops(w->time_most) : time_most;
	if (l->time_most < l->time_least)
		l->time_most = l->time_least;
	if (w->time_first)
		l->time_steady = stops(w->time_first);
	l->time_steady = l->time_steady < l->time_least ? l->time_least : l->time_steady > l->time_most ? l->time_most : l->time_steady;
}

/* The exposure of a photo, if BRIGHTNESS needs this much light. *off: how much brighter than that it will be. */
static struct exposure decide(const struct live_wish *w, int need, const volatile struct live_shared *s, int *off)
{
	struct limits l = limits_of(s);
	struct exposure set = { w->time_us ? stops(w->time_us) : FREE, w->iso ? stops(w->iso) - stops(100) : FREE, w->aperture ? aperture_stops(w->aperture) : FREE }, e;

	if (w->iso_most)
		l.gain_most = stops(w->iso_most) - stops(100);
	if (w->iso_least)
		l.gain_least = stops(w->iso_least) - stops(100);
	l.gain_least = l.gain_least < 0 ? 0 : l.gain_least > GAIN_MOST ? GAIN_MOST : l.gain_least;
	l.gain_most = l.gain_most < l.gain_least ? l.gain_least : l.gain_most > GAIN_MOST ? GAIN_MOST : l.gain_most;
	if (set.time != FREE)
		set.time = set.time < l.time_least ? l.time_least : set.time > stops(s->time_most) ? stops(s->time_most) : set.time;
	if (set.gain != FREE)
		set.gain = set.gain < 0 ? 0 : set.gain > GAIN_MOST ? GAIN_MOST : set.gain;
	if (l.wide == l.narrow || set.aperture < l.wide)
		set.aperture = set.aperture == FREE && l.wide != l.narrow ? FREE : l.wide;
	if (set.aperture > l.narrow)
		set.aperture = l.narrow;
	limits_wished(&l, w, stops(s->time_most));
	e = expose(need + w->brighter * THIRD, set, &l);
	*off = light_of(e) - need;
	return e;
}

/* The gains for live view and for a photo. automatic: what the camera found */
static struct white white_wished(const struct live_wish *w, struct white automatic)
{
	struct white is = w->white_red ? white_limit((struct white){ w->white_red, w->white_blue }) : w->kelvin ? white_kelvin(w->kelvin) : automatic;

	return white_tuned(is, w->white_amber, w->white_green);
}

static int thirds(int s) { return s < 0 ? -((-s + THIRD / 2) / THIRD) : (s + THIRD / 2) / THIRD; }

/* Weights for the 80x45 points where live view's brightness is measured. */
enum { WEIGHT_W = 80, WEIGHT_H = 45 };
static void weights_make(unsigned char *weight, const struct live_wish *w)
{
	int cx = w->metering == METER_SPOT ? w->spot_x * WEIGHT_W / 1000 : WEIGHT_W / 2, cy = w->metering == METER_SPOT ? w->spot_y * WEIGHT_H / 1000 : WEIGHT_H / 2;

	for (int y = 0; y < WEIGHT_H; y++)
		for (int x = 0; x < WEIGHT_W; x++) {
			int dx = (x - cx) * 16, dy = (y - cy) * 16, d = dx * dx + dy * dy;	/* live view is 1280 across and 720 down */

			weight[y * WEIGHT_W + x] = w->metering == METER_SPOT ? d <= 45 * 45 : w->metering == METER_CENTRE ? d < 150 * 150 ? 8 : d < 240 * 240 ? 3 : 1 : 1;
		}
}
