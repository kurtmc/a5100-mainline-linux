/* Compares mainline/initramfs/light.h with exact maths, and checks what the automatic exposure must never do: change what the photographer set, leave the limits, or miss the light although there is room. gcc -O2 -o light_test light_test.c -lm */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../mainline/initramfs/light.h"
#include "../mainline/initramfs/white.h"
#include "../mainline/android/camera/decide.h"

static int bad;
#define CHECK(ok, ...) do { if (!(ok) && bad++ < 20) printf(__VA_ARGS__); } while (0)

/* From the wish to what the sensor and the developed picture get, up to ISO 25600 */
static void sensitivity(void)
{
	static const int isos[] = { 100, 125, 160, 200, 250, 320, 400, 500, 640, 800, 1000, 1250, 1600, 2000, 2500, 3200, 4000, 5000, 6400, 8000, 10000, 12800, 16000, 20000, 25600, 51200 };
	static struct live_shared camera = { .widest = 350, .narrowest = 2200, .time_least = 250, .time_most = 30000000 };
	int off;

	for (unsigned int i = 0; i < sizeof(isos) / sizeof(isos[0]); i++) {
		struct live_wish w = { .iso = isos[i], .time_us = 10000, .aperture = 350 };
		int asked = isos[i] > 25600 ? 25600 : isos[i], beyond, sensor, need = 20 * STOP;
		struct exposure e = decide(&w, need, &camera, &off);
		double got;

		beyond = gain_beyond(e.gain);
		sensor = amount(e.gain - beyond + 8 * STOP);
		got = sensor / 256. * exp2(beyond / (double)STOP) * 100;
		CHECK(sensor >= 256 && sensor <= 4096 && SENSOR_GAIN(sensor) <= 3840, "ISO %d: gain %d for the sensor\n", asked, sensor);
		CHECK(asked > 1600 ? beyond > 0 : !beyond, "ISO %d: %d steps for the picture\n", asked, beyond);
		CHECK(fabs(got / asked - 1) < .015 && abs((int)ISO(e.gain) - asked) <= asked / 60 + 5, "ISO %d became %f and is called %d\n", asked, got, ISO(e.gain));
		CHECK(off == light_of(e) - need, "ISO %d: %d off\n", asked, off);
	}
	for (int need = 0; need < 34 * STOP; need += 7) {
		struct live_wish w = { 0 };
		struct exposure e = decide(&w, need, &camera, &off);

		CHECK(e.gain <= stops(AUTO_ISO) - stops(100), "the camera chose ISO %d by itself\n", ISO(e.gain));
		CHECK(e.time <= stops(20000) || e.gain == stops(AUTO_ISO) - stops(100), "%d us although there is more gain than ISO %d\n", amount(e.time), ISO(e.gain));
	}
	for (int k = 0; k < 200000; k++) {	/* ISO Auto minimum and maximum, and the time that a hand can hold */
		struct live_wish w = { .iso_least = isos[rand() % 26], .iso_most = isos[rand() % 26], .time_us = rand() & 1 ? 0 : 4000 };
		int most = w.iso_most > w.iso_least ? w.iso_most : w.iso_least, need = rand() % (34 * STOP), slow;
		struct exposure e;

		camera.state.focal = 160 + rand() % 2000;
		slow = 1000000 * 10. / 1.5 / camera.state.focal;
		slow = slow > 20000 ? 20000 : slow;
		e = decide(&w, need, &camera, &off);
		most = most > 25600 ? 25600 : most;
		CHECK(e.gain >= stops(w.iso_least > 25600 ? 25600 : w.iso_least) - stops(100) - 1 && e.gain <= stops(most) - stops(100) + 1, "ISO %d, not %d to %d\n", ISO(e.gain), w.iso_least, w.iso_most);
		CHECK(w.time_us || (int)amount(e.time) <= slow + slow / 60 || e.gain >= stops(most) - stops(100) - 1, "%d us at %d/10 mm, although ISO %d is below %d\n", amount(e.time), camera.state.focal, ISO(e.gain), most);
	}
}

int main(void)
{
	const struct limits l = { stops(250), stops(20000), stops(500000), 4 * STOP, 2 * stops(350) - 2 * stops(100), 2 * stops(2200) - 2 * stops(100) }, fixed = { stops(13760), stops(20000), stops(500000), 4 * STOP, 1536, 1536 };
	double worst = 0, back = 0;

	for (double x = 1; x < 4e9; x *= 1.0007) {
		unsigned int n = x;
		double e = fabs(stops(n) - STOP * log2(n)), b = fabs(log2((double)amount(stops(n)) / n));

		worst = e > worst ? e : worst;
		if (n > 300 && n < 2e9)
			back = b > back ? b : back;
	}
	CHECK(worst < 1.6, "stops is off by %f steps\n", worst);
	CHECK(back < 0.006, "amount(stops) is off by %f stops\n", back);
	for (int k = 0; k < 400000; k++) {
		const struct limits *m = k & 1 ? &l : &fixed;
		struct exposure set = { rand() & 1 ? FREE : rand() % (25 * STOP), rand() & 1 ? FREE : rand() % (8 * STOP), rand() & 1 ? FREE : rand() % (9 * STOP) }, e;
		int need = rand() % (30 * STOP) - 8 * STOP, left;

		e = expose(need, set, m);
		left = need - light_of(e);
		CHECK((set.time == FREE || e.time == set.time) && (set.gain == FREE || e.gain == set.gain) && (set.aperture == FREE || e.aperture == set.aperture), "a set value changed\n");
		CHECK(set.time != FREE || (e.time >= m->time_least && e.time <= m->time_most), "time %d\n", e.time);
		CHECK(set.gain != FREE || (e.gain >= 0 && e.gain <= m->gain_most), "gain %d\n", e.gain);
		CHECK(set.aperture != FREE || (e.aperture >= m->wide && e.aperture <= m->narrow), "aperture %d\n", e.aperture);
		if (left > 0)
			CHECK((set.time != FREE || e.time == m->time_most) && (set.gain != FREE || e.gain == m->gain_most) && (set.aperture != FREE || e.aperture == m->wide), "too dark by %d with room: need %d, %d %d %d\n", left, need, e.time, e.gain, e.aperture);
		if (left < 0)
			CHECK((set.time != FREE || e.time == m->time_least) && (set.gain != FREE || !e.gain) && (set.aperture != FREE || e.aperture == m->narrow), "too bright by %d with room: need %d, %d %d %d\n", -left, need, e.time, e.gain, e.aperture);
	}
	for (int s = 5 * STOP; s < 19 * STOP; s++) {
		struct light a = live_split(s);
		double got = STOP * log2(a.time * (a.gain / 256.0));

		CHECK(a.time >= LIVE_LEAST && a.time <= LIVE_MOST + 40 && a.gain >= 256 && a.gain <= 4096, "live view: %u us, gain %u\n", a.time, a.gain);
		CHECK(s < 4 * STOP || s > 18 * STOP || fabs(got - s) < 12, "live view: %f instead of %d\n", got, s);
	}
	sensitivity();
	for (int v = 1, last = -1 << 20; v < 256; v++) {
		int now = brighter_than_wanted(v * v);

		CHECK(now >= last, "the curve falls at %d\n", v);
		last = now;
	}
	CHECK(abs(brighter_than_wanted(140 * 140)) < 3 && abs(brighter_than_wanted(99 * 99) + STOP) < 6 && abs(brighter_than_wanted(25 * 25) + 4.4 * STOP) < STOP / 3, "the curve's middle\n");
	/* The limits of the scene modes: kept, except for what the photographer set, and as near to the right light as they allow. In the dark the gain is used up before the time gets longer than time_first. */
	for (int k = 0; k < 200000; k++) {
		static const unsigned int isos[] = { 0, 50, 100, 200, 400, 1600, 6400 };
		struct live_shared s = { .widest = 350, .narrowest = 2200, .time_least = 250, .time_most = 30000000 };
		struct live_wish w = { .time_first = rand() % 3 ? rand() % 60000 : 0, .time_most = rand() % 3 ? rand() % 4000000 : 0, .iso_most = isos[rand() % 7], .time_us = rand() % 4 ? 0 : 1000, .iso = rand() % 4 ? 0 : 800 };
		int need = rand() % (24 * STOP), off, most = stops(w.time_most ? w.time_most > 250 ? w.time_most : 250 : 500000), gain = !w.iso_most ? 5 * STOP : w.iso_most > 100 ? stops(w.iso_most) - stops(100) : 0;
		struct exposure e = decide(&w, need, &s, &off);

		CHECK(w.time_us ? e.time == stops(1000) : e.time >= stops(250) && e.time <= most, "scene: %u us, limit %u\n", amount(e.time), w.time_most);
		CHECK(w.iso ? e.gain == stops(800) - stops(100) : e.gain >= 0 && e.gain <= gain, "scene: ISO %u, limit %u\n", ISO(e.gain), w.iso_most);
		CHECK(off >= 0 || ((w.time_us || e.time == most) && (w.iso || e.gain == gain)), "scene: too dark by %d with room\n", -off);
		CHECK(w.time_us || w.iso || !w.time_first || e.time <= stops(w.time_first) || e.time <= stops(250) || e.gain == gain, "scene: %u us at ISO %u, although %u us come first\n", amount(e.time), ISO(e.gain), w.time_first);
	}
	/* Warmer and back is where it was, and the white of a lamp of 4000 K with 20 mired more is that of one with 4348 K. */
	for (int k = 3000; k < 8000; k += 50)
		for (int mired = -20; mired <= 20; mired += 10) {
			struct white a = white_kelvin(k), b = white_warmer(a, mired), c = white_warmer(b, -mired), want = white_kelvin(1000000 / (1000000 / k - mired));

			CHECK(abs((int)(b.red - want.red)) < 6 && abs((int)(b.blue - want.blue)) < 6, "%d K and %d mired: %u %u, not %u %u\n", k, mired, b.red, b.blue, want.red, want.blue);
			CHECK(abs((int)(a.red - c.red)) < 6 && abs((int)(a.blue - c.blue)) < 6, "%d K and %d mired and back: %u %u, not %u %u\n", k, mired, c.red, c.blue, a.red, a.blue);
			CHECK(!mired || (mired > 0) == (b.red > a.red), "warmer is not warmer\n");
		}
	printf("%s: stops within %.2f of %d steps a stop, back within %.4f stops, %d errors\n", bad ? "BAD" : "good", worst, STOP, back, bad);
	return !!bad;
}
