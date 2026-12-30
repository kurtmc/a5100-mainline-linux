/* What the two ways to put the windows together have in common: the processor (screen.c) and the graphics chip (compose.c) */
#pragma once
#include <stdint.h>
#include <android/log.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <hardware/gralloc.h>
#include <hardware/hwcomposer2.h>
#include "picture_memory.h"

#define SAY(...) __android_log_print(ANDROID_LOG_INFO, "a5100-screen", __VA_ARGS__)
#define LAYERS 64
#define RECTS 16

struct rect { int x1, y1, x2, y2; };
struct region { int n; struct rect r[RECTS]; };

struct layer {
	int used, z, asked, type, blend, transform;	/* asked: how SurfaceFlinger wants it drawn. type: how it is drawn */
	float alpha;
	uint32_t color;				/* like a pixel, multiplied by its opacity */
	int dataspace;				/* what the numbers of a video mean */
	struct rect frame;			/* on the screen */
	hwc_frect_t crop;			/* in the buffer */
	const struct buffer *buffer;
	struct region visible, damage;		/* on the screen; in the buffer */
	int damaged;				/* the whole buffer */
	int fresh;				/* the graphics chip may have written it since the processor read it */
	int fence;				/* the picture is complete when this is, or -1 */
};

static inline int least(int a, int b) { return a < b ? a : b; }
static inline int most(int a, int b) { return a > b ? a : b; }
static inline struct rect both(struct rect a, struct rect b) { return (struct rect){ most(a.x1, b.x1), most(a.y1, b.y1), least(a.x2, b.x2), least(a.y2, b.y2) }; }
static inline struct rect around(struct rect a, struct rect b) { return (struct rect){ least(a.x1, b.x1), least(a.y1, b.y1), most(a.x2, b.x2), most(a.y2, b.y2) }; }
static inline int empty(struct rect a) { return a.x1 >= a.x2 || a.y1 >= a.y2; }
static inline int usable(const struct buffer *b) { return b && b->magic == PICTURE_MAGIC && b->at; }

/* Rectangles that meet become one, and all of them when there is no more room. */
static inline void add(struct region *d, struct rect a)
{
	if (empty(a))
		return;
	for (int i = 0; i < d->n; i++)
		if (!empty(both(d->r[i], a)) || d->n == RECTS) {
			a = around(a, d->r[i]);
			d->r[i] = d->r[--d->n];
			i = -1;
		}
	d->r[d->n++] = a;
}

/* compose.c. width and height are Android's. 0 if the chip draws from now on. */
int compose_open(int card, uint32_t crtc, uint32_t connector, const struct drm_mode_modeinfo *mode, int width, int height);
int compose_can(const struct layer *l);
/* Draws the dirty part and shows it. target: the picture with the layers that SurfaceFlinger has drawn itself, and its fence. The fences are used up. */
int compose(struct layer **order, int count, const struct buffer *target, int *target_fence, const struct region *dirty);
int compose_done(void);	/* a new file that says when the chip has read the pictures of the time before, or -1 */
const uint16_t *compose_pixels(void);	/* for a display driver that cannot show the chip's memory: what was drawn last */
