/*
 * Works the lens for a while, next to live view, and prints what it says. For tests: serve.c does it for Android.
 *
 * lens supply [off]        whether the lens has power, asked and answered for a second. off: for 300 ms in between it has none
 * lens SECONDS [STEP ..]   STEP: wait:MS | f:HUNDREDTHS (aperture) | to:POSITION | by:STEPS[,SPEED] (focus) | stop. The steps begin when the lens runs.
 */
#include "registers.h"
static unsigned int ticks(void) { return rd(0xf3c300e0); }	/* as in picture.h */
#include "../android/camera/decide.h"

/* The questions and answers, and the first messages with every picture */
static unsigned int log_from;
static void log_bytes(const char *who, const unsigned char *bytes, unsigned int size)
{
	static unsigned int pictures;

	if (((*who == 'c' && who[8] == '1') || (*who == 'l' && *bytes == 1)) && pictures++ > 12)
		return;
	printf("%u ms: %s:", (now_us() - log_from) / 1000, who);
	for (unsigned int i = 0; i < size; i++)
		printf(" %02x", bytes[i]);
	printf("\n");
}
#define LENS_LOG log_bytes

static unsigned short rd16(unsigned int a) { return *(volatile unsigned short *)((volatile char *)at(a & ~3u) + (a & 2)); }
static void wr16(unsigned int a, unsigned short v) { *(volatile unsigned short *)((volatile char *)at(a & ~3u) + (a & 2)) = v; }
static void front_wait(unsigned int us)
{
	unsigned int from = now_us();

	while (now_us() - from <= us)
		;
}
#include "front.h"

/* Asks the power controller every 20 ms. Only for a kernel without its driver. */
static int supply(int on)
{
	static unsigned int last, count;
	static struct front_state s = { .lens = -1 };

	if (count++ && now_us() - last < 20000)
		return s.lens;
	last = now_us();
	if (front_cycle(&s, on, FLASH_REST) == -1)
		s.lens = -1;
	return count < 3 ? -1 : s.lens;	/* the first answers are old */
}
#define LENS_SUPPLY(on) supply(on)
#include "lens.h"

#define SYNC_AT 0xf3c30038	/* ticks() at the sensor's last sync, picture.h */

int main(int argc, char **argv)
{
	static const char *const names[] = { "none", "sleep", "sleeps", "parked", "rest", "knock", "line", "knocked", "ask", "faster", "faster end", "power", "runs", "gone", "cut", "back" };
	unsigned int begin = now_us(), seconds = argc > 1 ? strtoul(argv[1], 0, 10) : 0, next = begin, longest = 0, moved = 0, wires, seen = 99, changes = 0;
	int step = 2, state = -1, priority = 10;
	static struct lens l, last;

	if (argc > 1 && !strcmp(argv[1], "supply")) {
		int seen = -2, cut = argc > 2 && !strcmp(argv[2], "off");

		for (unsigned int us; (us = now_us() - begin) < 1000000; usleep(20000)) {
			int is = supply(!(cut && us > 200000 && us < 500000));

			if (is != seen)
				printf("%u ms: supply %d, 2.10 %d, 0.5 %d\n", us / 1000, is, pin_get(WIRE_IN), pin_get(LENS_TALKS));
			seen = is;
		}
		return 0;
	}
	if (!seconds || seconds > 600)
		return 2;
	syscall(__NR_sched_setscheduler, 0, 1, &priority);
	log_from = begin;
	lens_begin(&l);
	while (now_us() - begin < seconds * 1000000) {
		unsigned int from = now_us(), sync_at = rd(SYNC_AT), age = (ticks() - sync_at) / 2;

		lens_step(&l, age < 200000 ? sync_at | 1 : 0);
		wires = pin_get(LENS_IS_THERE) << 4 | pin_get(LENS_TALKS) << 3 | pin_get(WIRE_IN) << 2;
		if (l.state != LENS_RUNS && wires != seen && changes++ < 60)
			printf("%u ms: attached %d, 0.5 %d, 2.10 %d\n", (from - begin) / 1000, !(wires >> 4), wires >> 3 & 1, wires >> 2 & 1);
		seen = wires;
		if (now_us() - from > longest)
			longest = now_us() - from;
		from = now_us() - begin;
		if (l.state != state) {
			printf("%u ms: %s", from / 1000, names[l.state]);
			if (l.state == LENS_ASK || l.state == LENS_RUNS)
				printf(", try %u, asked %02x", l.tries, l.asked);
			printf("\n");
			if (l.state == LENS_RUNS) {
				printf("id %04x type %u, aperture %04x to %04x, able", l.id, l.type, l.widest, l.narrowest);
				for (int i = 0; i < 33; i++)
					printf(" %02x", l.able[i]);
				printf("\n");
				next = now_us() + 300000;
			}
			state = l.state;
		}
		if (l.pictures != last.pictures && (l.aperture != last.aperture || l.focus != last.focus || l.focus_flags != last.focus_flags || l.focal != last.focal || l.distance != last.distance || l.focus_near != last.focus_near) && moved++ < 400) {
			printf("%u ms: f/%u/100 (%04x), focus %d in %d to %d, flags %02x, distance %04x, %u of %u mm/10, sharp from %u\n", from / 1000, aperture_name(lens_stops(l.aperture)), l.aperture, l.focus, l.focus_far, l.focus_near, l.focus_flags, l.distance, l.focal, l.focal_marked, l.pictures);
			last = l;
		}
		if (l.state == LENS_NONE || l.state == LENS_GONE)
			break;
		if (l.state == LENS_RUNS && step < argc && (int)(now_us() - next) >= 0) {
			char *s = argv[step++], *v = strchr(s, ':'), *more = v ? strchr(v, ',') : 0;
			int n = v ? atoi(v + 1) : 0, good = 1;

			next = now_us() + 40000;
			if (!strncmp(s, "wait", 4))
				next = now_us() + n * 1000;
			else if (*s == 'f')
				lens_aperture(&l, aperture_stops(n));
			else if (!strncmp(s, "to", 2))
				good = lens_focus_to(&l, n);
			else if (!strncmp(s, "by", 2))
				good = lens_drive(&l, n, more ? strtoul(more + 1, 0, 0) : 0, 4);
			else if (!strcmp(s, "stop"))
				good = lens_focus_stop(&l);
			printf("%u ms: %s%s\n", from / 1000, s, good ? "" : " is not possible");
		}
		if (lens_free(&l, sync_at) > 11000)	/* a short sleep takes 10 ms in a kernel without fine timers */
			usleep(500);
	}
	printf("%s after %u ms: %u pictures, %u sent, %u bad, %u lost, %u tries, longest step %u us\n", names[l.state], (now_us() - begin) / 1000, l.pictures, l.sent, l.bad, l.lost, l.tries, longest);
	return l.state != LENS_RUNS;
}
