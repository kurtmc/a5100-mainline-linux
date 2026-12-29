// SPDX-License-Identifier: GPL-2.0
/*
 * Compare /dev/pictures (through the processor's cache) with /dev/mem (without): cached. Run it, take a photo, run it again: the first run leaves pieces of the old photo in the cache, and the second has to see the new one.
 * "before" counts the words that differ as long as nobody told the driver about the new picture, "after" has to be 0.
 */
#include "divide.h"

#define PICTURE	0xa9800000u
#define SIZE	48000000u
#define WORDS	(SIZE / 4)

static unsigned int us(void)
{
	long long t[2];

	syscall(__NR_clock_gettime64, 1, t);
	return (unsigned int)t[0] * 1000000u + divide((unsigned int)t[1], 1000);
}

static unsigned int different(const volatile unsigned int *a, const volatile unsigned int *b)
{
	unsigned int n = 0;

	for (unsigned int i = 0; i < WORDS; i++)
		n += a[i] != b[i];
	return n;
}

static unsigned int read_all(const volatile unsigned int *p)
{
	unsigned int t = us(), sum = 0;

	for (unsigned int i = 0; i < WORDS; i += 8)
		sum += p[i] + p[i + 1] + p[i + 2] + p[i + 3] + p[i + 4] + p[i + 5] + p[i + 6] + p[i + 7];
	t = us() - t;
	printf("%u ms, sum %08x\n", divide(t, 1000), sum);
	return sum;
}

int main(void)
{
	unsigned int range[2] = { PICTURE, SIZE }, room = (SIZE + 4095) & ~4095u, before, after, t;
	int mem = open("/dev/mem", O_RDONLY | O_SYNC), pictures = open("/dev/pictures", O_RDONLY);
	const volatile unsigned int *plain, *cached;

	if (mem < 0 || pictures < 0)
		return printf("cannot open %s\n", mem < 0 ? "/dev/mem" : "/dev/pictures"), 1;
	plain = mmap(0, room, PROT_READ, MAP_SHARED, mem, PICTURE);
	cached = mmap(0, room, PROT_READ, MAP_SHARED, pictures, PICTURE);
	if (plain == MAP_FAILED || cached == MAP_FAILED)
		return printf("no memory\n"), 1;
	printf("writing refused: %s\n", mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, pictures, PICTURE) == MAP_FAILED ? "yes" : "NO");
	printf("other memory refused: %s\n", mmap(0, 4096, PROT_READ, MAP_SHARED, pictures, 0x80008000) == MAP_FAILED ? "yes" : "NO");
	before = different(cached, plain);
	t = us();
	if (ioctl(pictures, 0x40085051, range))
		return printf("the driver refused\n"), 1;
	t = us() - t;
	after = different(cached, plain);
	printf("differences: before %u, after %u, the call took %u us\nplain  ", before, after, t);
	read_all(plain);
	printf("cached ");
	read_all(cached);
	printf("%s\n", after ? "BAD" : "GOOD");
	return !!after;
}
