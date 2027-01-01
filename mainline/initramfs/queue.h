#pragma once
/*
 * Photos between the sensor and their files. A file takes longer than a photo (0.9 s with 6 megapixels, 2 to 3 s with 24, against 0.5 s), so several can wait here. serve.c uses it, tools/queue_test.c tests it on a PC.
 *
 * A file is made in pieces of PIECE lines. Each process takes the next piece as soon as it has finished one, so all cores have work until the end, however busy each of them is with something else.
 * The hardware puts every picture in the same place, in memory that Linux does not use. When the next photo wants to go there, the processes that make the last one's file copy the lines that they still need
 * and go on with the copy. As long as nobody wants the place they read the picture where it is, so a single photo costs no copy.
 * A copy has up to 48 MB, for every size of the file, because it is the picture as the hardware made it. If the memory is short, the next photo waits until the file before it is finished. So a full queue makes the camera slower, and no photo is lost.
 * The raw picture has a place of its own, so the sensor takes the next photo while they still copy the last one (queue_ready).
 * The files are made one after the other, in the order of the photos, because each needs all the cores it can get.
 */
#include "../android/camera/shared.h"
#include "wait.h"

#define MAKERS		4		/* processes that make a file together (picture_file in still.h) */
#define QUEUE_PARTS	(MAKERS + 1)	/* those, and the one that has started them: it makes the small picture */
#define QUEUE_COPY	(PICTURE_SIZE / 1024)	/* KB */
#define QUEUE_SPARE	(160 << 10)	/* KB that have to stay for Android after a copy. With less it throws programs out of its memory and reads them from the card again */

enum { PIECE = 128, PIECES = (HEIGHT + PIECE - 1) / PIECE, PIECE_ROOM = 2 << 20 };	/* so many lines are whole pages of memory */
enum { QUEUE_ROW = WIDTH / 2 };	/* words in a line */

/* What they and the main process tell each other about one photo */
struct place {
	volatile int turn;			/* all older files are finished: go on */
	volatile int leave;			/* the next photo wants the place */
	volatile int left[QUEUE_PARTS];		/* 1: does not read there any more */
	volatile int last;			/* they do nothing but the file any more, and that comes last of all */
	volatile int looks;			/* ring.h: its process has not yet looked at the picture, or does */
	volatile unsigned int at;		/* ring.h, with "turn": where the picture is */
};

/* What the processes that make a file tell each other. "Lines" here are those of the hardware's picture, blocks have PIECE of them */
struct making {
	volatile int next;			/* the first piece that nobody has begun */
	volatile int at[MAKERS];		/* the piece that each of them makes */
	volatile unsigned int size[PIECES];	/* of a finished piece. PIECE_ROOM and more: it has no room */
	volatile int fresh[PIECES];		/* of each block of the picture's memory: 0: the caches can have something older, 1: somebody does something about it, 2: they have not */
	volatile int since;			/* the copy begins with this line, + 1. 0: there is none */
	volatile int begun, copied;		/* blocks of it */
	volatile int freed;			/* blocks of it that nobody needs any more */
};

/* The main process' side */
struct queue {
	volatile struct place *place;		/* [LIVE_PHOTOS], shared with all processes */
	unsigned int taken, done;		/* the last photo that came in, and the last one that is finished */
	int process[LIVE_PHOTOS];		/* who makes the file. 0: the photo did not work */
	unsigned int asked;			/* when somebody looked for the memory for a copy */
	unsigned int poor, least;		/* since when the next photo waits because there is too little, or 0, and the least that there was, in KB */
	int nice[LIVE_PHOTOS];			/* what queue_nice() has set */
	int ring;				/* ring.h says whose turn it is */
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
	p->turn = !q->ring && q->done == q->taken;
	p->looks = q->ring;
	return p;
}

/* The next photo waits for memory no longer. This line tells such a wait from one for a copy that is being made. */
static void queue_rich(struct queue *q)
{
	if (q->poor)
		printf("memory: photo %u had to wait %u ms for it, %u MB were left, and a copy needs %u\n", q->taken + 1, (now_us() - q->poor) / 1000, q->least >> 10, (QUEUE_COPY + QUEUE_SPARE) >> 10);
	q->poor = 0;
}

/* The next photo is taken. process: makes its file and ends with 0 if all is well. 0 or less if there is nothing to make a file of. */
static void queue_add(struct queue *q, int process)
{
	queue_rich(q);
	q->process[++q->taken % LIVE_PHOTOS] = process > 0 ? process : 0;
	q->nice[q->taken % LIVE_PHOTOS] = 0;
	q->asked = 0;
}

#if !PRETEND
/* For a file's process and all that it has started: they are a group (taking_begin in serve.c) */
static void queue_nice(int process, int nice) { syscall(__NR_setpriority, 1 /* PRIO_PGRP */, process, nice); }
#endif

/*
 * What the photographer waits for goes before the files: the button, the focus, the light, live view, and the apps that show all of it. Most of a file is made in the time that these leave.
 * But the more files wait the more they get, or the queue would be full at last and there would be no next photo. And while they make room for a photo that is taken now, live view waits for them.
 */
static void queue_order(struct queue *q)
{
	static const signed char nice[LIVE_PHOTOS + 1] = { 10, 10, 10, 5, 0, -5, -5 };	/* with so many photos on their way */

	for (unsigned int n = q->done + 1; n - 1 != q->taken; n++) {
		unsigned int at = n % LIVE_PHOTOS, waiting = q->taken - q->done;
		volatile struct place *p = &q->place[at];
		int to = nice[waiting > LIVE_PHOTOS ? LIVE_PHOTOS : waiting];

		if (!q->process[at] || !p->last)
			continue;
		for (int i = 0; p->leave && i < QUEUE_PARTS; i++)
			if (!p->left[i])
				to = -5;
		if (to != q->nice[at])
			queue_nice(q->process[at], q->nice[at] = to);
	}
}

/* A file's process calls this before the work that can wait. What comes before it does not hold back: the picture for Auto Review, and the raw picture that the next photo would write over */
static void queue_last(volatile struct place *p)
{
	__sync_synchronize();
	p->last = 1;
}

/* Tells Android about photos that are finished. Never waits. */
static void queue_step(struct queue *q, volatile struct live_shared *s)
{
	while (q->done != q->taken) {
		unsigned int number = q->done + 1, at = number % LIVE_PHOTOS;
		int status = 1;

		if (q->process[at] && !waitpid(q->process[at], &status, WNOHANG))
			break;
		if (status)
			s->photo_error[at] = number;
		__sync_synchronize();
		s->photo_done = q->done = number;
		wake(&s->photo_done);
		if (!q->ring)
			q->place[(number + 1) % LIVE_PHOTOS].turn = 1;
	}
	queue_order(q);
}

/* Whether the next photo may go over the last one's place. If not, this asks for it. Never waits. */
static int queue_free(struct queue *q)
{
	unsigned int at = q->taken % LIVE_PHOTOS, now = now_us() | 1, left;
	volatile struct place *p = &q->place[at];

	if (q->done == q->taken || !q->process[at]) {
		queue_rich(q);
		return 1;
	}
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
	left = memory_left();
	p->leave = left > QUEUE_COPY + QUEUE_SPARE;
	if (p->leave) {
		queue_rich(q);
	} else {
		q->least = q->poor && q->least < left ? q->least : left;
		q->poor = q->poor ? q->poor : now;
	}
	queue_order(q);
	return 0;
}

/*
 * Whether the sensor may take the next photo. Its developed picture needs the place only 0.1 s later (photo_take), and whoever reads there leaves it in that time. So this asks them, and does not wait for them.
 * If there is no memory for a copy nobody leaves, and then it waits here until the file is finished: live view goes on meanwhile.
 * raw: the last photo's file needs the raw picture, too. The sensor writes over that one at once.
 */
static int queue_ready(struct queue *q, int raw)
{
	return queue_free(q) || (!raw && q->place[q->taken % LIVE_PHOTOS].leave);
}

/* One of the processes that make a file */
struct part {
	volatile struct place *place;		/* 0: nobody else wants the picture's memory */
	volatile struct making *making;
	int number;				/* which of them */
	void (*read)(unsigned int *to, const volatile unsigned int *picture, unsigned int line, unsigned int lines);
	const volatile unsigned int *picture;	/* the photo's first line */
	unsigned int *copy;			/* room for the hardware's whole picture. It takes memory only where something is written. 0: there is none */
	unsigned int lines, high;		/* of the picture and of the file */
	unsigned int pieces, each;		/* of the file, and how many of its lines a piece has */
	unsigned int more;			/* lines on both sides of a piece that it needs, too */
	unsigned int from, to;			/* the piece, with those */
	unsigned int *band;			/* room for eight lines */
	int styled;				/* part_styled() in still.h is in the middle of a piece */
};

/* The hardware has written a picture without the caches' knowledge. This has to come before the first look at these of its lines. Whoever needs a block first does it. */
static void part_fresh(volatile struct making *m, int from, int to)
{
	for (int i = from / PIECE; i * PIECE < to; i++) {
		if (m->fresh[i] == 2)
			continue;
		if (!__sync_bool_compare_and_swap(&m->fresh[i], 0, 1))
			for (unsigned int begin = now_us(); m->fresh[i] != 2 && now_us() - begin < 100000;)	/* it takes 4 ms. Twice does no harm */
				usleep(300);
		if (m->fresh[i] == 2)
			continue;
		picture_fresh(picture_at + i * PIECE * QUEUE_ROW * 4, (i < PIECES - 1 ? PIECE : HEIGHT - i * PIECE) * QUEUE_ROW * 4);
		__sync_synchronize();
		m->fresh[i] = 2;
	}
	__sync_synchronize();
}

/* The lines from which the file's lines "line" to before "end" are made. finish.h looks at two more on each side, and medium.h reads 14 for eight. */
static void part_reach(const struct part *p, unsigned int line, unsigned int end, int *from, int *to)
{
	const int above = (HEIGHT - p->lines) / 2;

	*from = divide(line * p->lines, p->high) - 3;
	*to = divide(end * p->lines, p->high) + 6;
	*from = *from < 0 ? 0 : *from;
	*to = *to > (int)p->lines ? (int)p->lines : *to;
	unbend_reach(from, to, p->lines);
	*from += above;
	*to += above;
}

static void part_copy(struct part *p, int from, int to)
{
	const int above = (HEIGHT - p->lines) / 2;

	if (from >= to)
		return;
	part_fresh(p->making, from, to);
	copy_lines(p->copy + from * QUEUE_ROW, p->picture + (from - above) * QUEUE_ROW, (to - from) * QUEUE_ROW * 4);
}

/* The photographer waits for this. So it copies the picture as it is, and all work on it comes later. line: the first one that is still to do of the piece, p->to: it is finished.
 * The rest of its own piece each process copies itself. What nobody has begun they copy together. */
static void part_leave(struct part *p, unsigned int line)
{
	volatile struct making *m = p->making;
	unsigned int next = m->next * p->each;
	int since, end, from, to;

	part_reach(p, next > p->high ? p->high : next > p->more ? next - p->more : 0, p->high, &since, &end);
	if (next >= p->high)
		since = HEIGHT;	/* all are begun */
	__sync_bool_compare_and_swap(&m->since, 0, since + 1);
	since = m->since - 1;
	if (line < p->to) {
		part_reach(p, line, p->to, &from, &to);
		part_copy(p, from, to < since ? to : since);
	}
	for (int i; since + (i = __sync_fetch_and_add(&m->begun, 1)) * PIECE < end; __sync_fetch_and_add(&m->copied, 1))
		part_copy(p, since + i * PIECE, since + (i + 1) * PIECE < end ? since + (i + 1) * PIECE : end);
	__sync_synchronize();
	p->place->left[p->number] = 1;
	for (; since + m->copied * PIECE < end; usleep(500)) ;
	__sync_synchronize();
	p->picture = p->copy + (HEIGHT - p->lines) / 2 * QUEUE_ROW;
}

static int part_leaves(const struct part *p) { return p->place && p->place->leave && p->copy && !p->place->left[p->number]; }

/* Waits for the older files */
static void part_begin(struct part *p)
{
	while (p->place && !p->place->turn) {
		if (part_leaves(p))
			part_leave(p, p->to);
		usleep(p->place->left[p->number] ? 10000 : 4000);
	}
}

/* The next piece of the file for this process. Returns its number, or -1 if there is none. */
static int part_next(struct part *p)
{
	volatile struct making *m = p->making;
	const int n = __sync_fetch_and_add(&m->next, 1);
	int least = n, from, to;

	m->at[p->number] = n;
	if (n >= (int)p->pieces)
		return -1;
	p->from = n * p->each - (n ? p->more : 0);
	p->to = (n + 1) * p->each + p->more < p->high ? (n + 1) * p->each + p->more : p->high;
	p->styled = 0;
	if (p->place && p->place->left[p->number]) {	/* give back what was read of the copy */
		for (int i = 0; i < MAKERS; i++)
			least = m->at[i] < least ? m->at[i] : least;
		part_reach(p, least ? least * p->each - p->more : 0, p->high, &from, &to);
		for (int i = m->freed; i < from / PIECE; i = m->freed)
			if (__sync_bool_compare_and_swap(&m->freed, i, i + 1))
				syscall(__NR_madvise, p->copy + i * PIECE * QUEUE_ROW, PIECE * QUEUE_ROW * 4, MADV_REMOVE);
	}
	return n;
}

static const unsigned int *part_lines(struct part *p, unsigned int line)
{
	int from, to;

	if (part_leaves(p))
		part_leave(p, line);
	if (!p->place || !p->place->left[p->number]) {
		part_reach(p, line, line + 8, &from, &to);
		part_fresh(p->making, from, to);
	}
	p->read(p->band, p->picture, line, p->lines);
	return p->band;
}

/* It does not read there any more. */
static void part_end(volatile struct place *place, int number)
{
	if (!place)
		return;
	__sync_synchronize();
	place->left[number] = 1;
}
