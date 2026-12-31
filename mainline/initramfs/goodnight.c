/*
 * Puts the lens to sleep on Sony's system, right before livejump.sh starts mainline: goodnight
 *
 * Sony's live view talks with the lens 50 times a second. When that ends without a word the lens reports a fault to everything, and only a cut of its supply helps. Such a cut stops the whole camera about one time in five
 * (docs/hardware.md, Lens). So say good night while it still listens: first stop everybody else, then the same words as at each start (lens.h). Afterwards a start finds it asleep and cuts nothing.
 * The others stay stopped, mainline takes over next. If the lens does not want to sleep nothing is lost, the start cuts its supply as before.
 */
#include <signal.h>
#include "registers.h"
static unsigned int ticks(void) { return rd(0xf3c300e0); }	/* as in picture.h */
#include "../android/camera/decide.h"
#define LENS_SUPPLY(on) (-1)	/* never from here */
#include "lens.h"

int main(void)
{
	static struct lens l;
	unsigned int from;
	int left;

	kill(-1, SIGSTOP);	/* all but this one and init */
	usleep(3000);		/* a message that is on its way ends */
	from = now_us();
	lens_clock = 1;		/* Sony's program had the port open, so what is still under way can be ended in the right order */
	lens_begin(&l);
	l.leaves = 1;
	while (!(left = lens_leaves(&l)) && now_us() - from < 5000000) {
		lens_step(&l, 0);
		usleep(200);
	}
	printf("good night: %s after %u ms, state %d\n", left == 1 ? "the lens sleeps" : left == 3 ? "no lens" : "it does not want to", (now_us() - from) / 1000, l.state);
	kill(getppid(), SIGCONT);
	return left != 1;
}
