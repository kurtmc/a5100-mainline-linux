/*
 * Finds out which half of "start the lens again" stops the whole camera. Each step is on the serial line before it is done, so the last line tells it. Nothing is new here: the same calls as in lens_again() and lens_step().
 *
 * lens_try port N    N times: open the port, say good night, wait MS, take the port's clock away. The supply stays
 * lens_try cut N     N times: the port is parked all the time, the supply goes off and on again
 * lens_try both N    N times: open, good night, wait, park and right after it the supply
 * lens_try alone N   N times: the power controller gets its message 50 times, the supply stays
 */
#include "registers.h"
static unsigned int ticks(void) { return rd(0xf3c300e0); }	/* as in picture.h */
#include "../android/camera/decide.h"
#include <fcntl.h>
#define SUPPLY "/sys/bus/platform/devices/f2405600.front/lens_supply"

static int supply(int on)
{
	static int said = -1;
	char text[8] = { 0 };
	int fd = open(SUPPLY, O_RDWR), n;

	if (fd < 0)
		return -1;
	if (on != said && write(fd, on ? "1" : "0", 1) == 1)
		said = on;
	lseek(fd, 0, SEEK_SET);
	n = read(fd, text, 7);
	close(fd);
	return n > 0 ? atoi(text) : -1;
}
#define LENS_SUPPLY(on) supply(on)
#include "lens.h"

static unsigned int round_, slow = 6000;

/* The line goes out over USB before the step begins */
static void step(const char *what)
{
	printf("%u %s\n", round_, what);
	fflush(stdout);
	usleep(slow);
}

static int until(int on)
{
	unsigned int from = now_us();

	while (supply(on) != on)
		if (now_us() - from > 1000000)
			return -1;
		else
			usleep(1000);
	return (now_us() - from) / 1000;
}

static void talk(struct lens *l, unsigned int ms)
{
	static const unsigned char rest[17] = { 0x0a };

	step("open");
	lens_open(l, 1);
	lens_send(l, 2, 0, rest, 17);
	while (l->sending && lens_sends(l))
		usleep(100);
	usleep(ms * 1000);
}

static void quiet(void)
{
	lens_motor(0);
	pin_set(PIN_7_11, 1);
	lens_park();
	pin_set(WIRE_OUT, 0);
}

static void cut(void)
{
	char text[60];
	int off, on;

	usleep(30000);
	step("supply off");
	off = until(0);
	usleep(20000);
	step("supply on");
	on = until(1);
	snprintf(text, sizeof(text), "it was off after %d ms, on after %d ms", off, on);
	step(text);
	usleep(200000);
}

int main(int argc, char **argv)
{
	unsigned int n = argc > 2 ? strtoul(argv[2], 0, 10) : 0, ms = argc > 3 ? strtoul(argv[3], 0, 10) : 100;
	static struct lens l;

	if (!n)
		return 1;
	lens_begin(&l);
	for (round_ = 1; round_ <= n; round_++) {
		if (argv[1][0] == 'p' || argv[1][0] == 'b') {
			talk(&l, ms);
			step("park");
			quiet();
			step("parked");
		} else if (argv[1][0] == 'c' && round_ == 1) {
			quiet();
		}
		if (argv[1][0] == 'c' || argv[1][0] == 'b')
			cut();
		if (argv[1][0] == 'a') {
			step("messages");
			for (int i = 0; i < 50; i++) {
				supply(1);
				usleep(1000);
			}
		}
	}
	printf("done %s %u\n", argv[1], n);
	return 0;
}
