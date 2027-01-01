#pragma once
/*
 * Photos faster than their files, without a copy. Each photo that waits for its file has a raw picture (12 MB) of its own, and there are two places for developed ones (48 MB each): one for the file that is made now, and one for
 * the newest photo or for the next file. So the sensor never waits for a file until LIVE_PHOTOS of them are on their way, and the processors copy nothing. serve.c uses this with "ring=1", tools/queue_test.c tests it on a PC.
 *
 * A development takes the hardware 0.2 s and the processors nothing. So each photo is developed at once, as always, if there is a place. That is for Auto Review, and for its file if no older one waits. When the next photo wants that place, it
 * gets it: the raw picture is still there, and when it is the turn of its file it is developed again, in the middle of live view (develop_between in photo.h). The same happens ahead of time when no photo was taken for a while.
 *
 * Who may write where: spot_free() for the developed ones. A raw picture stays until its file is finished, and there is one place for each photo that can be on its way.
 * The places: Sony's software put the second of two photos 0xc00000 behind the first one, and six of these end where its own Linux began. Only the first two were recorded. The second developed one of Sony lies in what is Linux's memory now, so
 * ours is in the 64 MB behind the raw ones, which nobody uses under mainline.
 */
#include "queue.h"

enum { RAW_NEXT = 0xc00000, SPOTS = 2, AHEAD_AFTER = 700000 /* us without a photo */ };
static const unsigned int spot_at[SPOTS] = { PICTURE, 0x9c000000u };

struct ring {
	struct spot { unsigned int photo; int ready; } spot[SPOTS];	/* whose picture is or gets there. 0: nobody's. ready: it is there */
	struct { struct white white; int bends; volatile int *done; } raw[LIVE_PHOTOS];	/* what the development of a photo needs. done: its process waits for the first one */
	unsigned int since;	/* now_us() of the last photo */
};

static unsigned int ring_raw(unsigned int photo) { return RAW_AT + photo % LIVE_PHOTOS * RAW_NEXT; }

/* The place that has or gets the picture of this photo, or -1 */
static int ring_has(const struct ring *r, unsigned int photo)
{
	for (int i = 0; i < SPOTS; i++)
		if (r->spot[i].photo == photo)
			return i;
	return -1;
}

/* Whether another picture may be written there. Never the one whose file is made now or comes next, and never one that somebody looks at. */
static int spot_free(const struct queue *q, const struct ring *r, int i)
{
	unsigned int photo = r->spot[i].photo;

	if (!photo || (int)(q->done - photo) >= 0)
		return 1;
	return (int)(q->taken - photo) >= 0 && photo != q->done + 1 && r->spot[i].ready && !q->place[photo % LIVE_PHOTOS].looks;
}

/* A place for this photo's picture, or -1: its own, if it has one (the parts of an HDR photo), else an empty one, else one whose photo can be developed again. */
static int ring_place(const struct queue *q, const struct ring *r, unsigned int photo)
{
	int found = ring_has(r, photo);

	for (int i = 0; i < SPOTS && found < 0; i++)
		if (spot_free(q, r, i) && (int)(q->done - r->spot[i].photo) >= 0)
			found = i;
	for (int i = 0; i < SPOTS && found < 0; i++)
		if (spot_free(q, r, i))
			found = i;
	return found;
}

/* Whether the file of this photo can be made one day, and nobody has its picture */
static int ring_lacks(const struct queue *q, const struct ring *r, unsigned int photo)
{
	return (int)(q->taken - photo) >= 0 && q->process[photo % LIVE_PHOTOS] && ring_has(r, photo) < 0;
}

static void ring_set(const struct ring *r, struct development *d, unsigned int photo, int i)
{
	*d = (struct development){ .photo = photo, .raw = ring_raw(photo), .picture = spot_at[i], .white = r->raw[photo % LIVE_PHOTOS].white, .bends = r->raw[photo % LIVE_PHOTOS].bends, .done = r->raw[photo % LIVE_PHOTOS].done };
}

/* This development begins. */
static void ring_begins(struct ring *r, const struct development *d)
{
	r->raw[d->photo % LIVE_PHOTOS].done = 0;
	for (int i = 0; i < SPOTS; i++)
		if (spot_at[i] == d->picture)
			r->spot[i] = (struct spot){ d->photo, 0 };
}

/* A photo was just taken, d has what its development needs. Changes d to what is developed now: this photo, or one whose file waits for nothing else, or nothing. must: only this one (HDR, the flash). */
static void ring_choose(struct queue *q, struct ring *r, struct development *d, int must)
{
	unsigned int next = q->done + 1;
	int i;

	r->raw[d->photo % LIVE_PHOTOS].white = d->white;
	r->raw[d->photo % LIVE_PHOTOS].bends = d->bends;
	r->raw[d->photo % LIVE_PHOTOS].done = d->done;
	r->since = now_us();
	if (!must && ring_lacks(q, r, next) && (i = ring_place(q, r, next)) >= 0) {
		ring_set(r, d, next, i);
	} else {
		i = ring_place(q, r, d->photo);
		d->picture = i < 0 ? 0 : spot_at[i];
	}
	if (d->picture)
		ring_begins(r, d);
}

/* No photo can be taken before a file is finished. Then the next file's picture is developed at once, and its making follows the one before without a gap. */
static int ring_full(const struct queue *q) { return q->taken - q->done >= LIVE_PHOTOS; }

/* Whether a photo should be developed in the middle of live view, and which. ring_begins() has to follow when that begins. */
static int ring_later(const struct queue *q, const struct ring *r, struct development *d)
{
	unsigned int next = q->done + 1;
	int i;

	if (!ring_lacks(q, r, next) && ((now_us() - r->since < AHEAD_AFTER && !ring_full(q)) || !ring_lacks(q, r, ++next)))
		return 0;
	i = ring_place(q, r, next);
	if (i >= 0)
		ring_set(r, d, next, i);
	return i >= 0;
}

/* Places for a photo that is none: serve.c goes to photo mode and back when live view hangs. Returns 0 if there are none now. */
static int ring_spare(const struct queue *q, struct ring *r, unsigned int *raw, unsigned int *picture)
{
	int i = ring_place(q, r, 0);

	if (i < 0 || ring_full(q))
		return 0;
	r->spot[i].photo = 0;
	*raw = ring_raw(q->taken + 1);
	*picture = spot_at[i];
	return 1;
}

/* A development is over. */
static void ring_over(struct queue *q, struct ring *r, const struct development *d, int failed)
{
	int i = d->photo ? ring_has(r, d->photo) : -1;

	if (i < 0)
		return;
	r->spot[i] = (struct spot){ failed ? 0 : d->photo, !failed };
	if (!failed || d->done)		/* its process hears it */
		return;
	q->place[d->photo % LIVE_PHOTOS].at = 0;
	__sync_synchronize();
	q->place[d->photo % LIVE_PHOTOS].turn = 1;
	wake(&q->place[d->photo % LIVE_PHOTOS].turn);
}

/* Call it after queue_step(): the next file is made as soon as its picture is there. */
static void ring_step(struct queue *q, struct ring *r)
{
	unsigned int next = q->done + 1;
	volatile struct place *p = &q->place[next % LIVE_PHOTOS];
	int i = ring_has(r, next);

	if (q->done == q->taken || !q->process[next % LIVE_PHOTOS] || p->turn || i < 0 || !r->spot[i].ready)
		return;
	p->at = spot_at[i];
	__sync_synchronize();
	p->turn = 1;
	wake(&p->turn);
}

/* For the process of a photo, after its first look at the picture: waits until its file is the next one. Returns where the picture is then, or 0 if it was lost. */
static unsigned int ring_wait(volatile struct place *p)
{
	__sync_synchronize();
	p->looks = 0;
	while (!p->turn)
		sleep_while(&p->turn, 0);
	__sync_synchronize();
	return p->at;
}
