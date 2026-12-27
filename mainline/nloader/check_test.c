/* Runs check.h against the pretend camera on a PC and prints what it recorded, in the format that tools/live_check.py reads. Stops at an access to a block that the module does not map. */
#include "../initramfs/frames_sim.h"
#include "blocks.h"
static const unsigned int mapped[][2] = { BLOCK_LIST };
static unsigned int in_block(unsigned int a) { for (unsigned int i = 0; i < sizeof(mapped) / 8; i++) if (a - mapped[i][0] < mapped[i][1]) return a; fprintf(stderr, "BAD: %08x is not mapped\n", a); exit(9); }
static void pet(void) { }
#define rd(a) rd(in_block(a))
#define wr(a, v) wr(in_block(a), v)
#include "check.h"
int main(void)
{
	static struct check_log log;

	check_sony(&log);
	check_stopped(&log);
	fwrite(&log, sizeof(log), 1, stdout);
	return 0;
}
