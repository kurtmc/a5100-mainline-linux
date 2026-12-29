/* SPDX-License-Identifier: MIT */
/*
 * The other half of tools/fake_gpu.c: does the jobs with the chip as a program (mainline/mesa/chip) in the memory of an emulated machine:
 * fake_gpu_host FILE START REGISTERS. FILE is the machine's memory (QEMU's memory-backend-file with share=on), START its address. Prints what
 * the chip has to say, and every 5 seconds with work how much there was.
 * A list that begins with the word 'HANG' never ends.
 */
#include "../mainline/mesa/chip/chip.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static uint8_t *memory;
static uint32_t start, size;

static void *place(void *data, uint32_t at, uint32_t n) { return at >= start && at - start <= size && n <= size - (at - start) ? memory + (at - start) : NULL; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

int main(int argc, char **argv)
{
	struct stat s;
	int f = argc == 4 ? open(argv[1], O_RDWR) : -1;
	struct chip *chip = chip_new(place, NULL);
	double busy = 0, since = now();
	unsigned jobs[4] = { 0 }, wrong = 0;

	if (f < 0 || fstat(f, &s)) return perror("fake_gpu_host FILE START REGISTERS"), 2;
	size = s.st_size; start = strtoul(argv[2], 0, 0);
	memory = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
	if (memory == MAP_FAILED) return perror("mmap"), 2;
	volatile uint32_t *r = place(NULL, strtoul(argv[3], 0, 0), 0x6000);
	if (!r) return fprintf(stderr, "the registers are not in this memory\n"), 2;
	setvbuf(stdout, NULL, _IOLBF, 0);
#define R(x) r[(x) / 4]
	for (;; usleep(30)) {
		uint32_t job = R(0x5000);
		if (now() - since > 5) {
			if (jobs[1] + jobs[2] + jobs[3]) printf("%u fills, %u copies, %u draws in %.0f ms of %.0f, %u with errors\n", jobs[1], jobs[2], jobs[3], busy * 1000, (now() - since) * 1000, wrong);
			jobs[1] = jobs[2] = jobs[3] = wrong = 0; busy = 0; since = now();
		}
		if (job < 1 || job > 3) continue;
		__sync_synchronize();
		double t = now(); int bad = 0; uint32_t *first;
		if (job == 1) { if (R(0x1c) >> 24) bad = chip_fill(chip, R(0x10) << 3, R(0x14) << 3, R(0x18), R(0x1c)); }
		if (job == 2) bad = chip_copy(chip, R(0xc00) << 2, R(0xc04) << 2, R(0xc08), R(0xc0c), R(0xc10), R(0xc20), R(0xc24), R(0xc28));
		if (job == 3) {
			first = place(NULL, R(0x1804), 4);
			if (first && *first == 0x474e4148) { puts("the chip hangs"); R(0x5000) = 9; continue; }
			bad = chip_draw(chip, R(0x1804), R(0x1800));
		}
		wrong += bad != 0; jobs[job]++; busy += now() - t;
		__sync_synchronize();
		R(0x5000) = 0;
	}
}
