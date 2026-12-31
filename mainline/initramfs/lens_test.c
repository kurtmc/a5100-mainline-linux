/*
 * Tests lens.h on a PC with the pretend lens of lens_sim.h, in a loop like the one of serve.c. gcc -O2 -Wall -o build/lens_test mainline/initramfs/lens_test.c
 * lens_test [SLEEP]: the loop sleeps at most SLEEP us, 1000 if not given. The options of the pretend lens are in lens_sim.h. LEAVES=MS: the loop is away for that long once, as for a photo.
 */
#include "lens_sim.h"
#include "lens.h"

static struct lens l;
static unsigned int nap = 1000, worst, steps;

static void run(unsigned int ms)
{
	for (unsigned int until = now + ms * 10000; (int)(until - now) > 0;) {
		unsigned int before = accesses, rest, sync_at = syncs ? sim_sync / 5 : 0;

		lens_step(&l, sync_at);
		steps++;
		worst = accesses - before > worst ? accesses - before : worst;
		rest = lens_free(&l, sync_at);
		sim_time((rest < nap ? rest : nap) * 10 + 10);
	}
}

static int bad;
#define CHECK(ok, ...) do { if (!(ok)) { bad++; printf("WRONG: " __VA_ARGS__); } } while (0)

int main(int argc, char **argv)
{
	if (argc > 1)
		nap = atoi(argv[1]);
	now = 100000;
	port[0x30 / 4] = 0x201; port[0x24 / 4] = 2; port[0x2c / 4] = 0x70;	/* as Sony's program leaves it: the receiver waits for the next message */
	if (getenv("AWAKE")) { lens = RUNS; lens_fast = lens_line = 1; }
	if (getenv("STUCK")) { lens = STUCK; lens_fast = lens_line = 1; }
	sim_sync = now; syncs = 1;
	lens_begin(&l);
	for (int i = 0; i < 400 && l.state != LENS_RUNS && l.state != LENS_GONE && l.state != LENS_NONE; i++)
		run(100);
	if (getenv("NOLENS") || getenv("DEAF") || getenv("FAULT") || getenv("NOCUT")) {
		CHECK(l.state == (getenv("NOLENS") ? LENS_NONE : LENS_GONE), "state %d\n", l.state);
		CHECK(!(pins_out[3] & 5 << 24) && !(pins_out[5] & 16), "the motor still has power\n");
		CHECK(supply == 1, "the supply stays off\n");
		printf("%s: no lens to work with, %u starts\n", bad ? "BAD" : "good", l.tries);
		return !!bad;
	}
	CHECK(l.state == LENS_RUNS, "no start: state %d, question %u, try %u\n", l.state, l.turn, l.tries);
	unsigned int start = now / 10000;
	CHECK((int)sim_cuts == (getenv("STUCK") || getenv("SLOW")) + !!getenv("TWICE") && (int)l.faults == !!getenv("STUCK"), "%u cuts of the supply, %u faults\n", sim_cuts, l.faults);
	CHECK(!getenv("STUCK") || (l.fault[0] == 0xff && l.fault[2] == 2 && l.fault[6] == 0x3f), "the report is %02x .. %02x\n", l.fault[0], l.fault[6]);
	run(300);
	CHECK(l.id == LENS_KIT && lens_name(&l), "lens %x\n", l.id);
	CHECK(l.widest == 0x13bd && l.narrowest == 0x1900 && l.focal == 165 && l.focal_marked == 160, "%x to %x, %u and %u mm\n", l.widest, l.narrowest, l.focal, l.focal_marked);
	CHECK(l.focus == 0x4042 && l.focus_far == SIM_FAR && l.focus_near == SIM_NEAR, "focus %x, %x to %x\n", l.focus, l.focus_far, l.focus_near);
	lens_aperture(&l, 6 * 384);	/* f/8 */
	run(1500);
	CHECK(l.aperture == 0x1600 && lens_stops(l.aperture) == 6 * 384, "aperture %x\n", l.aperture);
	lens_aperture(&l, 0);
	run(500);
	CHECK(l.aperture == 0x13c5 && l.wanted == 0x13bd, "aperture %x after opening\n", l.aperture);
	lens_aperture(&l, 20 * 384);
	run(100);
	CHECK(l.wanted == 0x1900, "the lens would close to %x\n", l.wanted);
	CHECK(lens_focus_to(&l, 0), "no focus\n");
	run(500);
	CHECK(l.focus == SIM_FAR && l.focus_flags & 0x10, "focus %x at the far end\n", l.focus);
	lens_focus_by(&l, 100); run(200);
	CHECK(l.focus == SIM_FAR + 100, "focus %x\n", l.focus);
	lens_focus_by(&l, -40); run(200);
	CHECK(l.focus == SIM_FAR + 60, "focus %x\n", l.focus);
	lens_focus_to(&l, 0x7fff); run(100); lens_focus_stop(&l); run(200);
	CHECK(l.focus > SIM_FAR + 60 && l.focus < SIM_NEAR && sim_focus == sim_target, "focus %x, no stop\n", l.focus);
	run(300);
	lens_aperture(&l, 0);
	lens_zoom(&l, 1); run(1000);
	CHECK(l.focal > 260 && l.focal < 320 && sim_zoom == 700, "%u after a second of slow zoom\n", l.focal);
	lens_zoom(&l, 0); run(200);
	unsigned int rests = l.focal, stops = sim_zoom_stops;
	run(500);
	CHECK(l.focal == rests && stops == 1 && sim_zoom_stops == 1, "zoom %u then %u, %u stops\n", rests, l.focal, sim_zoom_stops);
	lens_zoom(&l, 2); run(1500);
	CHECK(l.focal == 485 && l.widest == 0x13bd + 344 && l.wanted == l.widest, "long end: %u, f %x, asked %x\n", l.focal, l.widest, l.wanted);
	unsigned int orders = sim_zooms;
	run(500); lens_zoom(&l, 0); run(200);
	CHECK(sim_zooms == orders && sim_zoom_stops == 1, "%u orders at the end, %u stops\n", sim_zooms - orders, sim_zoom_stops);
	lens_zoom(&l, -2); lens_focus_by(&l, 5); run(1600);
	CHECK(l.focal == 165 && l.widest == 0x13bd && l.wanted == 0x13bd, "short end: %u, f %x\n", l.focal, l.widest);
	lens_zoom(&l, 0);
	run(6000);	/* the numbers begin again after ef */
	if (getenv("LEAVES")) {
		sim_away = 1;
		sim_time(atoi(getenv("LEAVES")) * 10000);
		run(1);
		sim_away = 0;
		run(8000);
		CHECK(sim_starts == (atoi(getenv("LEAVES")) > 1000 ? 2 : 1), "%u starts after a pause\n", sim_starts);
		CHECK(sim_cuts == (atoi(getenv("LEAVES")) > 1000), "%u cuts after a pause\n", sim_cuts);
	}
	syncs = 0; run(700); sim_sync = now; syncs = 1; run(1000);	/* live view rests */
	CHECK(l.state == LENS_RUNS, "state %d at the end\n", l.state);
	CHECK(getenv("LEAVES") || sim_starts == 1, "%u starts\n", sim_starts);
	if (!getenv("NOISE"))
		CHECK(l.bad <= (getenv("LEAVES") ? 2 : 0) && (getenv("LEAVES") || sim_03 + 6 > l.pictures), "%u damaged, %u of %u answered\n", l.bad, sim_03, l.pictures);
	else
		CHECK(l.bad > 3, "no damage seen\n");
	if (!getenv("LEAVES")) {	/* the program ends and begins again: with the lens asleep nobody cuts its supply */
		unsigned int cuts = sim_cuts, left = 0;

		if (getenv("TIRED"))	/* it reports a fault to everything, only a cut would help. That is for the next start */
			lens = STUCK;
		syncs = 0; run(300);
		for (int i = 0; i < 4000 && !(left = lens_leaves(&l)); i++) {
			lens_step(&l, 0);
			sim_time(10010);
		}
		CHECK(left == (getenv("TIRED") ? 2 : 1), "the lens says %u at the end\n", left);
		CHECK(sim_cuts == cuts, "%u cuts at the end\n", sim_cuts - cuts);
		CHECK(getenv("TIRED") || lens == OFF, "the lens is not asleep: %d\n", lens);
		sim_time(5000000);
		lens_begin(&l);
		sim_sync = now; syncs = 1; run(8000);
		CHECK(l.state == LENS_RUNS && sim_cuts == cuts + (getenv("TIRED") || getenv("SLOW")), "the next start: state %d, %u cuts\n", l.state, sim_cuts - cuts);
	}
	printf("%s: ready after %u ms, try %u; %u pictures, %u and %u answers, %u damaged, %u without; %u steps, the longest has %u accesses\n", bad ? "BAD" : "good", start, l.tries, l.pictures, sim_03, sim_04, l.bad, l.lost, steps, worst);
	return !!bad;
}
