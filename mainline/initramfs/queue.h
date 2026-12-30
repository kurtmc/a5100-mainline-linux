#pragma once
/*
 * Photos between the sensor and their files. A file takes longer than a photo (0.9 s with 6 megapixels, 2 to 3 s with 24, against 0.5 s), so several can wait here. serve.c uses it, tools/queue_test.c tests it on a PC.
 *
 * The hardware puts every picture in the same place, in memory that Linux does not use. When the next photo wants to go there, the processes that make the last one's file copy the lines that they still need
 * and go on with the copy. As long as nobody wants the place they read the picture where it is, so a single photo costs no copy.
 * A copy has up to 51 MB, for every size of the file, because it is the picture as the hardware made it. If the memory is short, the next photo waits until the file before it is finished. So a full queue makes the camera slower, and no photo is lost.
 * The files are made one after the other, in the order of the photos, because each needs all the cores it can get.
 */
#include "../android/camera/shared.h"

#define QUEUE_PARTS	4		/* processes that make a file together (picture_jpeg) */
#define QUEUE_COPY	(PICTURE_SIZE / 1024 / 16 * 17)	/* KB. The parts overlap a little */
#define QUEUE_SPARE	(160 << 10)	/* KB that have to stay for Android after a copy. With less it throws programs out of its memory and reads them from the card again */

enum { QUEUE_ROW = WIDTH / 2, QUEUE_PAGES = 128 };	/* words in a line. So many lines are whole pages of memory */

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
	unsigned int asked;			/* when somebody looked for the memory for a copy */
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

/* The next photo is taken. process: makes its file and ends with 0 if all is well. 0 or less if there is nothing to make a file of. */
static void queue_add(struct queue *q, int process)
{
	q->process[++q->taken % LIVE_PHOTOS] = process > 0 ? process : 0;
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
		syscall(__NR_futex, &s->photo_done, 1 /* FUTEX_WAKE */, 100);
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
	p->leave = memory_left() > QUEUE_COPY + QUEUE_SPARE;
	return 0;
}

/* One of the processes that make a file, for the lines FROM to TO of it. It gets them eight at a time. */
struct part {
	volatile struct place *place;		/* 0: nobody else wants the picture's memory */
	int number;				/* which of them */
	void (*read)(unsigned int *to, const volatile unsigned int *picture, unsigned int line, unsigned int lines);
	const volatile unsigned int *picture;	/* the photo's first line, also if only a copy of later ones is there */
	unsigned int lines, high;		/* of the picture and of the file */
	unsigned int from, to;
	unsigned int *band;			/* room for eight lines */
	char *copy;
	int since;				/* the copy's first line that is still there */
	int stays;				/* there was no memory */
};

/* The lines of the picture from which the file's lines from "line" on are made. finish.h looks at two more on each side, and medium.h reads 14 for eight. */
static void part_reach(const struct part *p, unsigned int line, int *from, int *to)
{
	*from = divide(line * p->lines, p->high) - 3;
	*to = divide(p->to * p->lines, p->high) + 6;
	*from = *from < 0 ? 0 : *from;
	*to = *to > (int)p->lines ? (int)p->lines : *to;
	unbend_reach(from, to, p->lines);
}

/* The photographer waits for this. So it copies the picture as it is, and all work on it comes later. */
static void part_leave(struct part *p, unsigned int line)
{
	int from, to;

	part_reach(p, line, &from, &to);
	p->copy = mmap(0, (to - from) * QUEUE_ROW * 4, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	p->stays = p->copy == MAP_FAILED;
	if (p->stays) {
		p->copy = 0;
		return;
	}
	copy_lines((unsigned int *)p->copy, p->picture + from * QUEUE_ROW, (to - from) * QUEUE_ROW * 4);
	p->picture = (unsigned int *)p->copy - from * QUEUE_ROW;
	p->since = from;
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
	int from, to;

	if (p->place && p->place->leave && !p->copy && !p->stays)
		part_leave(p, line);
	if (p->copy) {	/* what was read is not needed any more */
		part_reach(p, line, &from, &to);
		for (; from - p->since >= QUEUE_PAGES; p->since += QUEUE_PAGES, p->copy += QUEUE_PAGES * QUEUE_ROW * 4)
			syscall(__NR_madvise, p->copy, QUEUE_PAGES * QUEUE_ROW * 4, MADV_DONTNEED);
	}
	p->read(p->band, p->picture, line, p->lines);
	return p->band;
}

static void part_end(struct part *p)
{
	if (!p->place)
		return;
	__sync_synchronize();
	p->place->left[p->number] = 1;
}
