// SPDX-License-Identifier: GPL-2.0
/*
 * Plays the SUGILITE chip for its driver in an emulated machine, where the registers are plain memory: fake_gpu REGISTERS DISTRIBUTOR INTERRUPT. It fills and copies as mainline/initramfs/gputest.c expects, so it tests the driver and that program, not what the real chip does.
 * A list for the 3D part does nothing. One that begins with the word 'HANG' never ends.
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static int mem;
static volatile uint32_t *reg, *gic;
#define R(x) reg[(x) / 4]

static void *map(uint32_t at, uint32_t size)
{
	uint32_t page = at & ~4095u;
	uint8_t *p = mmap(0, size + at - page, PROT_READ | PROT_WRITE, MAP_SHARED, mem, page);

	if (p == MAP_FAILED) { perror("mmap"); exit(1); }
	return p + at - page;
}
static void unmap(void *p, uint32_t size) { uintptr_t a = (uintptr_t)p & ~4095ul; munmap((void *)a, size + (uintptr_t)p - a); }

static void fill(void)
{
	uint32_t start = R(0x10) << 3, end = R(0x14) << 3, value = R(0x18), control = R(0x1c), size = (control >> 8 & 3) + 2, mask = control >> 24;
	uint8_t *p;

	if (!mask)
		return;
	p = map(start, end - start);
	for (uint32_t i = 0; i < end - start; i++)
		if (size == 3 || size == 2 || mask >> (i & 3) & 1)
			p[i] = value >> 8 * (i % size);
	unmap(p, end - start);
}

static uint32_t z(uint32_t x, uint32_t y, uint32_t w)
{
	uint32_t n = (y / 8 * (w / 8) + x / 8) * 64;

	for (int b = 0; b < 3; b++)
		n += (x >> b & 1) << 2 * b | (y >> b & 1) << (2 * b + 1);
	return n;
}

static void copy(void)
{
	uint32_t from = R(0xc00) << 2, to = R(0xc04) << 2, config = R(0xc10), w = R(0xc08) & 0xffff, h = R(0xc08) >> 16, wide = R(0xc0c) & 0xffff, high = R(0xc0c) >> 16;
	uint32_t in, out, format = config >> 12 & 7;
	uint8_t *a, *b;

	if (config & 8) {
		uint32_t length = R(0xc20), gap = (R(0xc24) >> 16) * 16, piece = (R(0xc24) & 0xffff) * 16;

		in = gap ? length / piece * (piece + gap) : length;
		a = map(from, in); b = map(to, length);
		for (uint32_t i = 0; i < length; i++)
			b[i] = a[gap ? i + i / piece * gap : i];
		unmap(a, in); unmap(b, length);
		return;
	}
	in = wide * high * 4; out = w * h * 4;
	a = map(from, in); b = map(to, out);
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++) {
			uint32_t up = config & 1 ? h - 1 - y : y, p;

			if (config & 2) {
				((uint32_t *)b)[z(x, y, w)] = ((uint32_t *)a)[up * wide + x];
				continue;
			}
			p = ((uint32_t *)a)[z(x, up, wide)];
			if (format == 2)
				((uint16_t *)b)[y * w + x] = (p & 0xf8) << 8 | (p >> 5 & 0x7e0) | (p >> 19 & 0x1f);
			else if (format == 4)
				((uint16_t *)b)[y * w + x] = (p & 0xf0) << 8 | (p >> 4 & 0xf00) | (p >> 16 & 0xf0) | p >> 28;
			else
				((uint32_t *)b)[y * w + x] = p;
		}
	unmap(a, in); unmap(b, out);
}

int main(int argc, char **argv)
{
	uint32_t irq = strtoul(argv[3], 0, 0), jobs = 0, value;

	setbuf(stdout, NULL);
	mem = open("/dev/mem", O_RDWR | O_SYNC);
	reg = map(strtoul(argv[1], 0, 0), 0x4000); gic = map(strtoul(argv[2], 0, 0), 0x1000);
	puts("fake chip ready");
	for (;;) {
		static const struct { uint32_t start, bit; } part[] = { { 0x1c, 26 }, { 0xc18, 30 }, { 0x1800, 31 } };

		for (int i = 0; i < 3; i++) {
			value = R(part[i].start);
			if (i < 2 ? !(value & 1) : !value)
				continue;
			if (i == 0) fill();
			if (i == 1) copy();
			if (i == 2) {
				uint32_t *list = map(R(0x1804), 4), first = *list;

				unmap(list, 4);
				R(0x1800) = 0;
				if (first == 0x474e4148) { puts("fake chip hangs"); continue; }
				R(0x1000) = 1;
			}
			R(0x34) = 1u << part[i].bit;
			gic[0x200 / 4 + irq / 32] = 1u << irq % 32;
			while (R(i == 2 ? 0x1000 : part[i].start)) ;	/* until the driver has seen it */
			R(0x34) = 0;
			jobs++;
		}
	}
}
