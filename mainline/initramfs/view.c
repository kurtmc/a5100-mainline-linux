/* view SECONDS: live view on the camera's screen (liveview.h). */
#include "liveview.h"

int main(int argc, char **argv)
{
	unsigned int seconds = argc > 1 ? strtoul(argv[1], 0, 10) : 0, begin;
	static struct live l;

	if (!seconds || seconds > 600)
		return 2;
	live_prepare();
	cycle_begin(&l.c);
	l.frame = rd(FRAMES);
	begin = now_us();
	while ((now_us() - begin) / 1000 < seconds * 1000)
		live_step(&l);
	live_stop(&l);
	printf("%u seconds: %u pictures taken, %u corrected, %u screen frames, busy %u, late %u, jammed %u\n", seconds, l.taken, l.corrected, l.frames, l.busy + l.c.busy, l.c.late, l.c.jammed);
	return l.taken && l.corrected ? 0 : 3;
}
