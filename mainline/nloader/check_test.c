/* Runs check.h against the pretend front end on a PC and prints what it recorded, in the format that tools/live_check.py reads. */
#include "../initramfs/frames_sim.h"
static void pet(void) { }
#define rd(a) ((a) == 0xf3c300e0 ? now_us() * 2 : rd(a))
#include "check.h"
int main(void)
{
	static struct check_log log;

	check_sony(&log);
	check_stopped(&log);
	fwrite(&log, sizeof(log), 1, stdout);
	return 0;
}
