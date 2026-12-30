#pragma once
/*
 * Photos between the sensor and their files. A file takes longer than a photo (0.9 s with 6 megapixels, 2 to 3 s with 24, against 0.5 s), so several can wait here. serve.c uses it, tools/queue_test.c tests it on a PC.
 *
 * The hardware puts every picture in the same place, in memory that Linux does not use. When the next photo wants to go there, the processes that make the last one's file copy the lines that they still need
 * and go on with the copy. As long as nobody wants the place they read the picture where it is, so a single photo costs no copy.
 * A copy has up to 48 MB, or 12 MB for a photo with half of the width and height. If the memory is short, the next photo waits until the file before it is finished. So a full queue makes the camera slower, and no photo is lost.
 * The files are made one after the other, in the order of the photos, because each needs all the cores it can get.
 */
#include "../android/camera/shared.h"

#define QUEUE_PARTS	4		/* processes that make a file together (picture_jpeg) */
#define QUEUE_SPARE	(160 << 10)	/* KB that have to stay for Android after a copy. With less it throws programs out of its memory and reads them from the card again */

/* What they and the main process tell each other about one photo */
struct place {
	volatile int turn;			/* all older files are finished: go on */
	volatile int leave;			/* the next photo wants the place */
	volatile int left[QUEUE_PARTS];		/* 1: does not read there any more */
};

/* The main process' side */
struct queue {
	volatile struct place *place;		/* [LIVE_PHOTOS], shared with all processes */
	unsigned int taken, done;		/* the last photo that came in, and the last one that is finished */
	int process[LIVE_PHOTOS];		/* who makes the file. 0: the photo did not work */
	unsigned int size, asked;		/* KB that a copy of the last photo needs, and when somebody looked for so much memory */
};

static const char *queue_memory = "/proc/meminfo";

/* KB that programs can get without pushing others out. 0 if that is not known. */
static unsigned int memory_left(void)
{
	char text[256] = { 0 }, *p;
	int fd = open(queue_memory, O_RDONLY);

	if (fd < 0)
		return 0;
	if (read(fd, text, sizeof(text) - 1) < 0)
		text[0] = 0;
	close(fd);
	p = strstr(text, "MemAvailable:");
	return p ? strtoul(p + 13, 0, 10) : 0;
}

static void queue_begin(struct queue *q)
{
	q->place = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
}

/* Call this before the process of the next photo starts. It returns what that one gets as its place. */
static volatile struct place *queue_next(struct queue *q)
{
	volatile struct place *p = &q->place[(q->taken + 1) % LIVE_PHOTOS];

	memset((void *)p, 0, sizeof(*p));
	p->turn = q->done == q->taken;
	return p;
}

/* The next photo is taken. process: makes its file and ends with 0 if all is well. 0 or less if there is nothing to make a file of. size: KB of a copy. */
static void queue_add(struct queue *q, int process, unsigned int size)
{
	q->process[++q->taken % LIVE_PHOTOS] = process > 0 ? process : 0;
	q->size = size;
	q->asked = 0;
}

/* Tells Android about photos that are finished. Never waits. */
static void queue_step(struct queue *q, volatile struct live_shared *s)
{
	while (q->done != q->taken) {
		unsigned int number = q->done + 1, at = number % LIVE_PHOTOS;
		int status = 1;

		if (q->process[at] && !waitpid(q->process[at], &status, WNOHANG))
			return;
		if (status)
			s->photo_error[at] = number;
		__sync_synchronize();
		s->photo_done = q->done = number;
		q->place[(number + 1) % LIVE_PHOTOS].turn = 1;
	}
}

/* Whether the next photo may go over the last one's place. If not, this asks for it. Never waits. */
static int queue_free(struct queue *q)
{
	unsigned int at = q->taken % LIVE_PHOTOS, now = now_us() | 1;
	volatile struct place *p = &q->place[at];

	if (q->done == q->taken || !q->process[at])
		return 1;
	if (p->leave) {
		for (int i = 0; i < QUEUE_PARTS; i++)
			if (!p->left[i])
				return 0;
		__sync_synchronize();
		return 1;
	}
	if (q->asked && now - q->asked < 100000)	/* the answer takes the kernel a while */
		return 0;
	q->asked = now;
	p->leave = memory_left() > q->size + QUEUE_SPARE;
	return 0;
}

/* One of the processes that make a file, for the lines FROM to TO of it. It gets them eight at a time. */
struct part {
	volatile struct place *place;		/* 0: nobody else wants the picture's memory */
	int number;				/* which of them */
	void (*read)(unsigned int *to, const volatile unsigned int *picture, unsigned int line, unsigned int lines);
	const volatile unsigned int *picture;
	unsigned int lines;			/* of the picture */
	unsigned int from, to, bytes;		/* bytes: of eight lines */
	unsigned int *band;			/* room for them */
	unsigned char *copy;			/* what was left when it had to go, from the line "since" on */
	unsigned int since;
	int stays;				/* there was no memory */
};

static void part_leave(struct part *p, unsigned int line)
{
	unsigned int size = ((p->to - line + 7) >> 3) * p->bytes;

	p->copy = size ? mmap(0, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) : 0;
	p->stays = !size || p->copy == MAP_FAILED;
	if (p->stays) {
		p->copy = 0;
		return;
	}
	p->since = line;
	for (unsigned int i = 0; i < size; i += p->bytes, line += 8)
		p->read((unsigned int *)(p->copy + i), p->picture, line, p->lines);
	__sync_synchronize();
	p->place->left[p->number] = 1;
}

/* Waits for the older files */
static void part_begin(struct part *p)
{
	while (p->place && !p->place->turn) {
		if (p->place->leave && !p->copy && !p->stays)
			part_leave(p, p->from);
		usleep(p->copy ? 10000 : 4000);
	}
}

static const unsigned int *part_lines(struct part *p, unsigned int line)
{
	unsigned int at;

	if (p->place && p->place->leave && !p->copy && !p->stays)
		part_leave(p, line);
	if (!p->copy) {
		p->read(p->band, p->picture, line, p->lines);
		return p->band;
	}
	at = ((line - p->since) >> 3) * p->bytes;
	if (at >> 12)	/* what was read is not needed any more */
		syscall(__NR_madvise, p->copy, at & ~4095u, MADV_DONTNEED);
	return (const unsigned int *)(p->copy + at);
}

static void part_end(struct part *p)
{
	if (!p->place)
		return;
	__sync_synchronize();
	p->place->left[p->number] = 1;
}
