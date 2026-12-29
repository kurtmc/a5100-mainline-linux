/*
 * Tests look_closer() in mainline/initramfs/convert.h on a PC. gcc -O2 -Wall -Wno-unused -o build/closer_test tools/closer_test.c && build/closer_test
 * All of the picture has to give the numbers that Sony's software wrote. A part has to be as large as asked for, inside of the picture, and around the place if there is room.
 */
#include <stdio.h>
#include <stdlib.h>
#include "../mainline/initramfs/divide.h"
static unsigned int written[0x40];
static unsigned int rd(unsigned int a) { return 0; }
static void wr(unsigned int a, unsigned int v) { if (a >> 8 == 0xf30b20) written[(a & 255) / 4] = v; }
#include "../mainline/initramfs/correct.h"
#include "../mainline/initramfs/convert.h"

int main(void)
{
	static const unsigned int regs[6] = { 0x0c, 0x10, 0x18, 0x1c, 0x20, 0x24 };
	static const double size[2] = { 1024, 684 }, to[2] = { 640, 360 };
	unsigned int sony[0x40], bad = 0, tried = 0;

	convert_start(0x8ee9c000, 1, 0);
	for (int i = 0; i < 0x40; i++) sony[i] = written[i];
	convert_look = look_closer(1, 500, 500);
	convert_start(0x8ee9c000, 1, 0);
	for (int i = 0; i < 0x40; i++)
		if (written[i] != sony[i])
			bad++, printf("all of the picture: %02x is %x, Sony wrote %x\n", i * 4, written[i], sony[i]);
	for (unsigned int by = 2; by <= 8; by++)
		for (unsigned int x = 0; x <= 1000; x += 50)
			for (unsigned int y = 0; y <= 1000; y += 50, tried++) {
				convert_look = look_closer(by, x, y);
				convert_start(0x8ee9c000, 1, 0);
				for (int i = 0; i < 2; i++) {
					double step = written[regs[2 + i] / 4] / 4096., first = written[regs[4 + i] / 4] / 4096., last = first + (to[i] - 1) * step, middle = (first + last + 1) / 2;
					double want = (i ? y : x) / 1000. * size[i], half = size[i] / by / 2, smooth = (written[regs[i] / 4] & 0xffff) / 256.;

					want = want < half ? half : want > size[i] - half ? size[i] - half : want;
					if (step * to[i] * by / size[i] < 0.995 || step * to[i] * by / size[i] > 1.001 || first < 0 || last > size[i] - 1 + 0.01 || middle < want - 1.6 || middle > want + 1.6 || smooth > 1 || (step > 1 && (smooth * step < .98 || smooth * step > 1.01)))
						bad++, printf("%u times at %u %u, direction %d: step %.4f, from %.2f to %.2f, middle %.2f, wanted %.2f, smooth %.3f\n", by, x, y, i, step, first, last, middle, want, smooth);
				}
			}
	convert_start(0x8ee9c000, 1, 0);
	for (int i = 0; i < 0x40; i++)
		bad += written[i] != sony[i];	/* the next picture is whole again */
	printf("%u parts tried, %u bad\n", tried, bad);
	return !!bad;
}
