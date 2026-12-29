// SPDX-License-Identifier: GPL-2.0
/*
 * Replays jobs of the graphics chip that were recorded on the laptop (mainline/mesa/shim): gpureplay IN OUT. tools/gpu/replay.py makes IN and reads OUT.
 *
 * Without arguments it says where the memory starts. IN: magic, start and size of the memory, then records of three words: 1, place, size and
 * data: the processor writes. 2, kind, size and the words of the job. 3, place, size: this part goes to OUT. 4: the memory is cleared.
 * OUT gets the status and the time of each job in microseconds, and the parts, in order.
 */
#include "divide.h"
#include "../drivers/sugilite/sugilite_drm.h"
#include <linux/sync_file.h>

enum { ROOM = 24 << 20, BUFFER = 1 << 20 };
static unsigned char in_buffer[BUFFER];
static unsigned int have, used;
static int in, out, gpu;

static unsigned int us(void)
{
	long long t[2];

	syscall(__NR_clock_gettime64, 1, t);
	return (unsigned int)t[0] * 1000000u + divide((unsigned int)t[1], 1000);
}

static void fail(const char *what) { printf("gpureplay: %s, error %d\n", what, errno); exit(1); }

/* 0 at the end of the file */
static int get(void *to, unsigned int size)
{
	unsigned char *p = to;

	while (size) {
		if (used == have) {
			int n = read(in, in_buffer, BUFFER);
			if (n <= 0) return 0;
			have = n; used = 0;
		}
		unsigned int n = have - used < size ? have - used : size;
		memcpy(p, in_buffer + used, n);
		p += n; used += n; size -= n;
	}
	return 1;
}

static void put(const void *from, unsigned int size)
{
	for (int n; size; from = (const char *)from + n, size -= n)
		if ((n = write(out, from, size)) <= 0) fail("cannot write");
}

int main(int argc, char **argv)
{
	struct drm_sugilite_gem_new memory = { .size = ROOM };
	unsigned int head[3], failed = 0;
	unsigned char *at;

	if ((gpu = open("/dev/dri/renderD128", O_RDWR)) < 0) fail("cannot open the graphics chip");
	if (ioctl(gpu, DRM_IOCTL_SUGILITE_GEM_NEW, &memory)) fail("no memory");
	if (argc != 3) {
		printf("%08x\n", memory.address);
		return 0;
	}
	if ((in = open(argv[1], O_RDONLY)) < 0) fail("cannot open the jobs");
	if ((out = open(argv[2], O_WRONLY | O_CREAT | O_TRUNC, 0600)) < 0) fail("cannot write");
	if (!get(head, 12) || head[0] != 0x59504552 || head[2] > ROOM) fail("not a recording");
	if (head[1] != memory.address) fail("the memory is in another place");
	at = mmap(NULL, ROOM, PROT_READ | PROT_WRITE, MAP_SHARED, gpu, memory.offset);
	if (at == MAP_FAILED) fail("cannot map the memory");
	while (get(head, 12)) {
		if (head[0] == 1) {
			if (head[1] >= ROOM || head[2] > ROOM - head[1] || !get(at + head[1], head[2])) fail("a write is outside");
		} else if (head[0] == 2) {
			struct drm_sugilite_submit job = { .kind = head[1], .flags = SUGILITE_FENCE_OUT };
			struct sync_file_info info = { .num_fences = 0 };
			struct pollfd p = { .events = POLLIN };
			unsigned int t, result[2] = { -1000, 0 };

			if (head[2] != sizeof(job.copy) || !get(&job.copy, head[2])) fail("a job is cut off");
			if (failed < 5) {	/* a chip that hangs five times is not asked again */
				t = us();
				if (ioctl(gpu, DRM_IOCTL_SUGILITE_SUBMIT, &job)) result[0] = -errno;
				else {
					p.fd = job.fence_fd;
					if (poll(&p, 1, 5000) == 1 && !ioctl(p.fd, SYNC_IOC_FILE_INFO, &info)) result[0] = info.status;
					close(p.fd);
				}
				result[1] = us() - t;
				failed += result[0] != 1;
			}
			put(result, 8);
		} else if (head[0] == 3) {
			if (head[1] >= ROOM || head[2] > ROOM - head[1]) fail("a part is outside");
			put(at + head[1], head[2]);
		} else if (head[0] == 4) {
			memset(at, 0, ROOM);
		} else fail("unknown record");
	}
	return 0;
}
