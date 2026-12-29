// SPDX-License-Identifier: GPL-2.0
/*
 * Runs jobs for the graphics chip that were made on the laptop, and gives the memory back: gpurun IN OUT. tools/gpu.py writes IN and reads OUT.
 *
 * Without arguments it says where a memory of 8 MB starts. IN is struct head, then the relocations, the jobs, the parts wanted back and the first bytes of the memory. All addresses in it count from the start of that memory. A relocation names a word: the real start is added, then it is shifted right.
 */
#include "divide.h"
#include "../drivers/sugilite/sugilite_drm.h"
#include <linux/sync_file.h>

struct head { unsigned int magic, room, moves, jobs, parts, bytes, start; };	/* start: where the memory has to be, or 0 */
struct move { unsigned int at, shift; };
struct job { unsigned int moved; struct drm_sugilite_submit submit; };	/* moved: a bit for each word of the union that is an address */
struct part { unsigned int from, size; };
struct result { int status; unsigned int us; };

static unsigned int us(void)
{
	long long t[2];

	syscall(__NR_clock_gettime64, 1, t);
	return (unsigned int)t[0] * 1000000u + divide((unsigned int)t[1], 1000);
}

static void fail(const char *what) { printf("gpurun: %s, error %d\n", what, errno); exit(1); }

static void get(int fd, void *to, unsigned int size)
{
	for (int n; size; to = (char *)to + n, size -= n)
		if ((n = read(fd, to, size)) <= 0) fail("the file is too short");
}

static void put(int fd, const void *from, unsigned int size)
{
	for (int n; size; from = (const char *)from + n, size -= n)
		if ((n = write(fd, from, size)) <= 0) fail("cannot write");
}

int main(int argc, char **argv)
{
	static struct move moves[4096];
	static struct job jobs[64];
	static struct part parts[64];
	static struct result results[64];
	static char copy[65536];
	struct head h;
	struct drm_sugilite_gem_new memory = { 0 };
	volatile unsigned int *at;
	int in, out, gpu, failed = 0;

	if ((gpu = open("/dev/dri/renderD128", O_RDWR)) < 0) fail("cannot open the graphics chip");
	if (argc != 3) {
		memory.size = 8u << 20;
		if (ioctl(gpu, DRM_IOCTL_SUGILITE_GEM_NEW, &memory)) fail("no memory");
		printf("%08x\n", memory.address);
		return 0;
	}
	if ((in = open(argv[1], O_RDONLY)) < 0) fail("cannot open the jobs");
	get(in, &h, sizeof(h));
	if (h.magic != 0x4e555247 || h.moves > 4096 || h.jobs > 64 || h.parts > 64 || h.bytes > h.room || h.room > 32u << 20) fail("not a file of jobs");
	get(in, moves, h.moves * sizeof(*moves)); get(in, jobs, h.jobs * sizeof(*jobs)); get(in, parts, h.parts * sizeof(*parts));
	memory.size = h.room;
	if (ioctl(gpu, DRM_IOCTL_SUGILITE_GEM_NEW, &memory)) fail("no memory");
	if (h.start && h.start != memory.address) fail("the memory is in another place");
	at = mmap(NULL, h.room, PROT_READ | PROT_WRITE, MAP_SHARED, gpu, memory.offset);
	if (at == MAP_FAILED) fail("cannot map the memory");
	get(in, (void *)at, h.bytes);
	for (unsigned int i = 0; i < h.moves; i++) {
		if (moves[i].at & 3 || moves[i].at >= h.room || moves[i].shift > 31) fail("a relocation is outside");
		at[moves[i].at / 4] = (at[moves[i].at / 4] + memory.address) >> moves[i].shift;
	}
	for (unsigned int i = 0; i < h.jobs; i++) {
		struct sync_file_info info = { .num_fences = 0 };
		struct pollfd p = { .events = POLLIN };
		unsigned int *words = (unsigned int *)&jobs[i].submit.fill, t;

		results[i].status = -1000;	/* not started */
		if (failed) continue;
		for (int k = 0; k < 8; k++)
			if (jobs[i].moved >> k & 1) words[k] += memory.address;
		jobs[i].submit.flags = SUGILITE_FENCE_OUT;
		t = us();
		if (ioctl(gpu, DRM_IOCTL_SUGILITE_SUBMIT, &jobs[i].submit)) {
			results[i].status = -errno; failed = 1; continue;
		}
		p.fd = jobs[i].submit.fence_fd;
		if (poll(&p, 1, 5000) != 1 || ioctl(p.fd, SYNC_IOC_FILE_INFO, &info)) info.status = -1001;
		results[i].us = us() - t; results[i].status = info.status; failed = info.status != 1;
		close(p.fd);
	}
	if ((out = open(argv[2], O_WRONLY | O_CREAT | O_TRUNC, 0600)) < 0) fail("cannot create the result");
	put(out, &memory.address, 4);
	put(out, results, h.jobs * sizeof(*results));
	for (unsigned int i = 0; i < h.parts; i++) {
		if (parts[i].from > h.room || parts[i].size > h.room - parts[i].from) fail("a part is outside");
		for (unsigned int k = 0; k < parts[i].size; k += sizeof(copy)) {
			unsigned int n = parts[i].size - k < sizeof(copy) ? parts[i].size - k : sizeof(copy);

			memcpy(copy, (const char *)at + parts[i].from + k, n);
			put(out, copy, n);
		}
	}
	close(out);
	return failed;
}
