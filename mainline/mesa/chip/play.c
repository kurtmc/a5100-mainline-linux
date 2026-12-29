/* SPDX-License-Identifier: MIT */
/* Runs a recording from tools/gpu/trace.sh on the chip as a program: play FILE FOLDER. For each mark it writes the colour buffer, line by line, to FOLDER/NUMBER. */
#include "chip.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *room; static uint32_t base, size;
static void *place(void *data, uint32_t at, uint32_t n) { return at >= base && at - base <= size && n <= size - (at - base) ? room + (at - base) : NULL; }

int main(int argc, char **argv)
{
	FILE *f = argc == 3 ? fopen(argv[1], "rb") : NULL; uint32_t head[5], colour = 0, wh = 0, wait[64][14], kind[64]; int marks = 0, bad = 0, waiting = 0; uint8_t *last; struct chip *c = chip_new(place, NULL); const char *b = getenv("CHIP");
	if (!f) return fprintf(stderr, "play FILE FOLDER\n"), 2;
	base = b ? strtoul(b, NULL, 0) : 0x60000000; size = 32 << 20; room = calloc(1, size); last = calloc(1, size);
	while (fread(head, 4, 5, f) == 5) {
		uint8_t *body = malloc(head[4] + 1); 
		if (fread(body, 1, head[4], f) != head[4]) return fprintf(stderr, "the file is cut off\n"), 2;
		if (head[1] == 2 || head[1] == 3) { if (waiting == 64) return fprintf(stderr, "too many copies\n"), 2; memcpy(wait[waiting], body, 14 * 4 < head[4] ? 14 * 4 : head[4]); kind[waiting++] = head[1]; }
		else if (head[1] == 1) {	/* a draw, with all memory as the library left it. What it changed since the last time is taken, the rest may be from the chip. Copies come first. */
			if (head[4] > size) return fprintf(stderr, "too much memory\n"), 2;
			for (uint32_t i = 0; i < head[4]; i++) if (body[i] != last[i]) room[i] = last[i] = body[i];
			for (int i = 0; i < waiting; i++) { uint32_t *q = wait[i]; bad += kind[i] == 2 ? chip_copy(c, q[0], q[1], q[7] << 16 | q[6], q[9] << 16 | q[8], q[5], 0, 0, 0) : chip_fill(c, q[0], q[1], q[2], q[3]); }
			waiting = 0;
			for (uint32_t i = 0; i + 1 < head[3] * 2; i += 2) {	/* where this one draws */
				const uint32_t *l = (void *)(room + head[2] - base + 4 * i);
				if (l[0] >> 16 == 0x112) colour = (l[1] << 4) - base;
				if (l[0] >> 16 == 0x113) wh = l[1];
			}
			bad += chip_draw(c, head[2], head[3]);
		}
		else if (head[1] == 100) {
			char name[4096]; FILE *o; int width = wh & 0xffff, height = wh >> 16;
			snprintf(name, sizeof name, "%s/%d", argv[2], marks++); o = fopen(name, "wb"); if (!o) return perror(name), 2;
			fprintf(o, "%s\n%d %d\n", body, width, height);
			for (int y = 0; y < height; y++) for (int x = 0; x < width; x++) { int z = 0; for (int k = 0; k < 3; k++) z |= (x >> k & 1) << 2 * k | (y >> k & 1) << (2 * k + 1); fwrite(room + colour + 4 * ((y / 8 * (width / 8) + x / 8) * 64 + z), 4, 1, o); }
			fclose(o);
		}
		free(body);
	}
	printf("%d marks, %d errors\n", marks, bad);
	return bad != 0;
}
