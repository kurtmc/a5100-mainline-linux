// SPDX-License-Identifier: GPL-2.0
/*
 * One half of the SUGILITE chip for its driver in an emulated machine, where the registers are plain memory: fake_gpu REGISTERS DISTRIBUTOR INTERRUPT.
 * It sees that a job was started, passes it on to tools/fake_gpu_host.c outside, which works in the memory of the machine, and raises the interrupt.
 */
#include <sched.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

#define MARK 0x5eee0000	/* bit 0 is not set: this is no start */

static int mem;
static volatile uint32_t *map(uint32_t at, uint32_t size)
{
	void *p = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, mem, at);

	if (p == MAP_FAILED) { perror("mmap"); exit(1); }
	return p;
}

int main(int argc, char **argv)
{
	static const struct { uint32_t start, busy, bit; } part[] = { { 0x1c, 0x1c, 26 }, { 0xc18, 0xc18, 30 }, { 0x1800, 0x1000, 31 } };
	uint32_t irq = strtoul(argv[3], 0, 0), value;
	volatile uint32_t *reg, *gic;

	mem = open("/dev/mem", O_RDWR | O_SYNC);
	reg = map(strtoul(argv[1], 0, 0), 0x6000); gic = map(strtoul(argv[2], 0, 0), 0x1000);
	reg[0x5000 / 4] = 0;
	puts("fake chip ready"); fflush(stdout);
	if (sched_setscheduler(0, SCHED_FIFO, &(struct sched_param){ .sched_priority = 98 }))	/* a chip needs no processor, so busy programs must not slow it down */
		perror("priority");
	for (;; usleep(100))
		for (int i = 0; i < 3; i++) {
			value = reg[part[i].start / 4];
			if (i < 2 ? !(value & 1) : !value) continue;
			__sync_synchronize();
			reg[0x5000 / 4] = i + 1;	/* the other half sets it to 0, or to 9 if the chip hangs */
			while (reg[0x5000 / 4] == (uint32_t)i + 1) usleep(50);
			if (i == 2) { reg[0x1800 / 4] = 0; if (reg[0x5000 / 4] == 9) continue; }
			/* The driver writes 0 there when it has seen it, and perhaps the next start right after. Neither is this mark. */
			reg[part[i].busy / 4] = MARK;
			__sync_synchronize();
			reg[0x34 / 4] = 1u << part[i].bit;
			__sync_synchronize();
			gic[0x200 / 4 + irq / 32] = 1u << irq % 32;
			while (reg[part[i].busy / 4] == MARK) ;
			reg[0x34 / 4] = 0;
		}
}
