/*
 * Puts the lens to sleep on Sony's system, right before livejump.sh starts mainline: goodnight
 *
 * Sony's live view talks with the lens 50 times a second. When that ends without a word the lens reports a fault to everything, and only a cut of its supply helps. Such a cut stops the whole camera about one time in five
 * (docs/hardware.md, Lens). So say good night while it still listens: first stop everybody else, then the same words as at each start (lens.h). Afterwards a start finds it asleep and cuts nothing.
 * NOT FOR USE: at its first try on the camera (31 Dec 2026) everything stood still, and only the switch helped. See docs/hardware.md. It stays here for its -DLOOK part and for whoever finds out why.
 * With -DLOOK it leaves the lens alone and only tells whether Sony's kernel would still touch the port.
 * The others stay stopped, mainline takes over next. If the lens does not want to sleep nothing is lost, the start cuts its supply as before.
 */
#include <signal.h>
#include "registers.h"
static unsigned int ticks(void) { return rd(0xf3c300e0); }	/* as in picture.h */
#include "../android/camera/decide.h"
#define LENS_SUPPLY(on) (-1)	/* never from here */
#include "lens.h"

/* How often each interrupt came that Sony's camera program serves itself: its lines in /proc/interrupts are called liro. Three of them read the lens's port and its DMA (126, 151, 174) */
static void counts(unsigned int *n)
{
	static char text[32768];
	int f = open("/proc/interrupts", O_RDONLY, 0), size = 0, got;

	while (f >= 0 && (got = read(f, text + size, sizeof(text) - 1 - size)) > 0)
		size += got;
	close(f);
	text[size] = 0;
	for (char *line = text, *end; (end = strchr(line, '\n')); line = end + 1) {
		char *at;
		unsigned int irq = strtoul(line, &at, 10);

		*end = 0;
		if (irq >= 256 || *at != ':' || !strstr(at, "liro"))
			continue;
		n[irq] = 0;
		for (int cpu = 0; cpu < 4; cpu++)
			n[irq] += strtoul(at + 1, &at, 10);
	}
}

/*
 * Sony's kernel calls these three by itself, also while their program is stopped (docs/hardware.md: 24,370 writes of the program in a recording came while a processor was idle). They would reach for the port after its clock is
 * gone, and that stops the whole camera. So they are switched off at the interrupt controller, a part of ARM's; mainline does that for all of them a moment later. Returns how many are still on.
 */
static const unsigned int lens_irqs[] = { 126, 151, 174 };
#define GIC		0xf8001000u
#define GIC_ON(n)	(GIC + 0x100 + (n) / 32 * 4)
#define GIC_OFF(n)	(GIC + 0x180 + (n) / 32 * 4)
static int lens_irqs_off(void)
{
	int on = 0;

	for (int i = 0; i < 3; i++)
		wr(GIC_OFF(lens_irqs[i]), 1u << lens_irqs[i] % 32);
	for (int i = 0; i < 3; i++)
		on += rd(GIC_ON(lens_irqs[i])) >> lens_irqs[i] % 32 & 1;
	return on;
}

/* For whoever comes after the change to mainline, which loses this system's files: a line of text in memory that nobody else uses */
static void tell(const char *text)
{
	unsigned int word;

	printf("%s", text);
	fflush(stdout);
	for (unsigned int i = 0; i < 0x400; i += 4) {
		word = 0;
		memcpy(&word, text, strnlen(text, 4));
		wr(LENS_MEMORY + 0x800 + i, word);
		if (strnlen(text, 4) < 4)
			return;
		text += 4;
	}
}

int main(void)
{
	static struct lens l;
	static unsigned int before[256], after[256];
	static char text[1024];
	unsigned int from, went = 0;
	int left, size, on;

	kill(-1, SIGSTOP);	/* all but this one and init */
	usleep(20000);		/* a message that is on its way ends */
	on = lens_irqs_off();
	usleep(5000);		/* one that another processor was just doing */
	counts(before);
	usleep(60000);
	counts(after);
	size = snprintf(text, sizeof(text), "good night: %d of the lens's interrupts are on. In 60 ms the camera program's interrupts came", on);
	for (int i = 0; i < 3; i++)
		went += after[lens_irqs[i]] - before[lens_irqs[i]];
	for (int i = 0; i < 256; i++)
		if (after[i] != before[i] && size < 900) {
			size += snprintf(text + size, sizeof(text) - size, " %d:%u", i, after[i] - before[i]);
		}
	size += snprintf(text + size, sizeof(text) - size, "\n");
#ifndef LOOK
	if (!on && !went) {
		from = now_us();
		lens_begin(&l);
		lens_clock = 1;		/* Sony's program had the port open, so what is still under way can be ended in the right order */
		l.leaves = 1;
		while (!(left = lens_leaves(&l)) && now_us() - from < 5000000) {
			lens_step(&l, 0);
			usleep(200);
		}
		snprintf(text + size, sizeof(text) - size, "good night: %s after %u ms, state %d\n", left == 1 ? "the lens sleeps" : left == 3 ? "no lens" : "it does not want to", (now_us() - from) / 1000, l.state);
	}
#endif
	tell(text);
	kill(getppid(), SIGCONT);
	return 0;
}
