/* view SECONDS [SHUTTER GAIN]: live view on the camera's screen (liveview.h) with automatic exposure and white balance, or with these values in the sensor's registers, in hex. */
#include "liveview.h"

int main(int argc, char **argv)
{
	unsigned int seconds = argc > 1 ? strtoul(argv[1], 0, 10) : 0, begin;
	static struct live l;

	if (!seconds || seconds > 600)
		return 2;
	live_prepare(1);
	l.automatic = argc < 4;
	live_begin(&l);
	if (!l.automatic) {
		l.c.shutter = strtoul(argv[2], 0, 16);
		l.c.gain = strtoul(argv[3], 0, 16);
		l.c.light = 1;
	}
	begin = now_us();
	while ((now_us() - begin) / 1000 < seconds * 1000)
		live_step(&l);
	live_stop(&l);
	printf("%u seconds: %u pictures taken, %u corrected, %u screen frames, busy %u, late %u, jammed %u, light %u us at gain %u/256, white balance %u %u, not measured %u\n", seconds, l.taken, l.corrected, l.frames, l.busy + l.c.busy, l.c.late, l.c.jammed, l.meter.sensor.time, l.meter.sensor.gain, l.meter.white.red, l.meter.white.blue, l.meter.failed);
	return l.taken && l.corrected ? 0 : 3;
}
