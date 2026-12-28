/* Runs check.h against the pretend camera on a PC and prints what it recorded, in the format that tools/live_check.py reads. Stops at an access to a block that the module does not map.
 * check_test [US]: Sony's software goes on for US after the check chose the moment to stop it, to try every moment. */
#include "../initramfs/frames_sim.h"
#include "blocks.h"
static const unsigned int mapped[][2] = { BLOCK_LIST };
static unsigned int in_block(unsigned int a) { for (unsigned int i = 0; i < sizeof(mapped) / 8; i++) if (a - mapped[i][0] < mapped[i][1]) return a; fprintf(stderr, "BAD: %08x is not mapped\n", a); exit(9); }
static void pet(void) { }
static unsigned int freeze(void) { sony_runs = 0; return 3; }
static void thaw(void) { sony_runs = 1; }
#define rd(a) rd(in_block(a))
#define wr(a, v) wr(in_block(a), v)
#include "check.h"
int main(int argc, char **argv)
{
	static struct check_log log;

	sony_runs = 1;
	*reg(0xfc080108) = 8;
	int good = check_sony(&log);
	for (unsigned int end = t + (argc > 1 ? atoi(argv[1]) : 0); t < end; )
		now_us();
	sony_runs = 0;
	check_stopped(&log, good);
	fwrite(&log, sizeof(log), 1, stdout);
	return 0;
}
