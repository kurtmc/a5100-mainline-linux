/*
 * view SECONDS: live view under mainline. Takes 25 pictures a second (picture.h), lets the raw engine correct each one (correct.h) and shows it on the camera's screen.
 *
 * The screen has two layers. The lower one, reader 0xf3441200, takes corrected pictures and scales them, as Sony's software set it up. The upper one has Linux's text, so it is made transparent.
 * A reader works through one picture and stops, so it is started again for every frame of the screen.
 */
#include "registers.h"
#include "correct.h"
#include "picture.h"

#define READER		0xf3441200
#define READER_ON	3
#define FRAMES		0xf3402098	/* counts the frames of the screen, 50 a second */
#define TEXT_LAYER	0xf3441320	/* the address of its picture, 640x480 with 16 bits a pixel */
#define TEXT_SIZE	(640 * 480 * 2)
#define RAW_ADDRESS	0xf38812a0	/* where the writer puts the raw picture, from the start of the RAM */

static const struct buffer { unsigned int raw, list, fixed; } buffers[2] = { { RAW_A, LIST_B, FIXED_A }, { RAW_B, LIST_A, FIXED_B } };

static void clear_text(void)
{
	unsigned int addr = rd(TEXT_LAYER);
	volatile unsigned int *p;

	if (addr < 0x90000000 || addr >= 0x9c000000 || addr & 4095)
		stop("text layer at", addr, 0);
	p = mmap(0, TEXT_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, open(MEM, O_RDWR | O_SYNC, 0), addr);
	if (p == MAP_FAILED)
		stop("cannot map", addr, TEXT_SIZE);
	for (unsigned int i = 0; i < TEXT_SIZE / 4; i++)
		p[i] = 0;
}

int main(int argc, char **argv)
{
	const struct buffer *now = 0;	/* the picture that is being corrected */
	unsigned int seconds = argc > 1 ? strtoul(argv[1], 0, 10) : 0, begin, shown = 0, frame, taken = 0, corrected = 0, frames = 0, busy = 0;
	struct cycle c;

	if (!seconds || seconds > 600)
		return 2;
	if (rd(READER) & 1 || rd(READER + 0x24) != 1024 || rd(READER + 0x28) != LINE - 1024 || rd(READER + 0x2c) != 683)
		stop("the screen's camera layer is not set up", rd(READER), rd(READER + 0x2c));
	if (!bank_ready(0) || !bank_ready(1))
		stop("Sony's copy commands are not in memory", 0, 0);
	for (int i = 0; i < 2; i++)
		correct_prepare(buffers[i].list, buffers[i].raw, buffers[i].fixed);
	clear_text();
	phase_detect = rd(0x90f08000) == 0x4b434843 && rd(0x90f08020);	/* struct check_log in nloader/check.h: what the loader saw under Sony's software */
	cycle_begin(&c);
	frame = rd(FRAMES);
	begin = now_us();
	while ((now_us() - begin) / 1000 < seconds * 1000 || !cycle_rests(&c)) {
		unsigned int done;

		front_end_event();
		cycle_step(&c, 1);
		done = unit_interrupts(&c);
		if (done >> WRITER_DONE & 1) {
			unsigned int raw = rd(RAW_ADDRESS) + 0x80000000;

			taken++;
			busy += !!now;
			for (int i = 0; i < 2 && !now; i++)
				if (buffers[i].raw == raw) {
					now = &buffers[i];
					correct_start(now->list);
				}
		}
		if (now && correct_done()) {
			shown = now->fixed;
			now = 0;
			corrected++;
		}
		if (rd(FRAMES) != frame) {
			frame = rd(FRAMES);
			if (shown) {
				wr(READER + 0x20, shown);
				wr(READER, READER_ON);
				frames++;
			}
		}
		if ((now_us() - begin) / 1000 > seconds * 1000 + 100)
			break;
	}
	cycle_end(&c);
	printf("%u seconds: %u pictures taken, %u corrected, %u screen frames, busy %u, late %u, jammed %u\n", seconds, taken, corrected, frames, busy + c.busy, c.late, c.jammed);
	return taken && corrected ? 0 : 3;
}
