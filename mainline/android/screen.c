/*
 * Android's display module (HWC2) that works with the processor alone. SurfaceFlinger, Android's compositor, hands over every window with its place, and this file puts them together in the buffer
 * of the kernel's display driver. Only what changed is drawn, and only windows that are see-through are blended. SurfaceFlinger still draws what is hard: scaled and turned windows and round
 * corners. Everything between the lowest and the highest window of that kind must then come from SurfaceFlinger, too ("client"), in one more picture, the client target.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <android/log.h>
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <hardware/gralloc.h>
#include <hardware/hwcomposer2.h>
#include "picture_memory.h"

#define SAY(...) __android_log_print(ANDROID_LOG_INFO, "a5100-screen", __VA_ARGS__)
#define PERIOD (1000000000 / 30)	/* ns between two pictures that Android draws */
#define LAYERS 64
#define RECTS 16
#define WIDEST 1920

struct rect { int x1, y1, x2, y2; };
struct region { int n; struct rect r[RECTS]; };

struct layer {
	int used, z, asked, type, blend, transform;	/* asked: how SurfaceFlinger wants it drawn. type: how it is drawn */
	float alpha;
	uint32_t color;				/* like a pixel, multiplied by its opacity */
	struct rect frame;			/* on the screen */
	hwc_frect_t crop;			/* in the buffer */
	const struct buffer *buffer;
	struct region visible, damage;		/* on the screen; in the buffer */
	int damaged;				/* the whole buffer */
	int fresh;				/* the graphics chip may have written it since the processor read it */
};

static struct {
	hwc2_device_t device;	/* first */
	pthread_mutex_t lock;
	int card, swap;			/* swap: the driver wants blue first, Android draws red first */
	uint32_t picture, stride;	/* stride in pixels */
	int width, height;
	uint32_t *at;
	struct layer layers[LAYERS], *order[LAYERS];
	int count, all, off;		/* all: draw the whole screen */
	const struct buffer *target;
	int target_fresh;
	struct region dirty;
	HWC2_PFN_VSYNC vsync;
	hwc2_callback_data_t vsync_data;
	int vsync_on;
	pthread_cond_t vsync_wake;
	unsigned int pictures, with_client, pixels;
	uint64_t ns, work_ns;	/* in present(): all, most of which is waiting for the screen, and only the processor's time */
	int64_t since;
} s = { .lock = PTHREAD_MUTEX_INITIALIZER, .vsync_wake = PTHREAD_COND_INITIALIZER };

static void unlock(pthread_mutex_t **m) { pthread_mutex_unlock(*m); }
#define LOCKED pthread_mutex_t *held __attribute__((cleanup(unlock), unused)) = (pthread_mutex_lock(&s.lock), &s.lock)

static int least(int a, int b) { return a < b ? a : b; }
static int most(int a, int b) { return a > b ? a : b; }
static struct rect both(struct rect a, struct rect b) { return (struct rect){ most(a.x1, b.x1), most(a.y1, b.y1), least(a.x2, b.x2), least(a.y2, b.y2) }; }
static struct rect around(struct rect a, struct rect b) { return (struct rect){ least(a.x1, b.x1), least(a.y1, b.y1), most(a.x2, b.x2), most(a.y2, b.y2) }; }
static int empty(struct rect a) { return a.x1 >= a.x2 || a.y1 >= a.y2; }

/* A region with room for few rectangles becomes the rectangle around all of them. */
static struct region region_of(hwc_region_t from)
{
	struct region r = { 0 };

	for (size_t i = 0; i < from.numRects; i++) {
		struct rect a = { from.rects[i].left, from.rects[i].top, from.rects[i].right, from.rects[i].bottom };

		if (empty(a)) continue;
		if (r.n < RECTS) { r.r[r.n++] = a; continue; }
		for (int k = 1; k < r.n; k++) r.r[0] = around(r.r[0], r.r[k]);
		r.r[0] = around(r.r[0], a);
		r.n = 1;
	}
	return r;
}

/* Something on the screen has to be drawn again. Rectangles that meet become one. */
static void add_dirty(struct rect a)
{
	struct region *d = &s.dirty;

	a = both(a, (struct rect){ 0, 0, s.width, s.height });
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

/* Drawing. A pixel has its opacity in the upper 8 bits, and its colours are already multiplied by that. */

static uint32_t swapped(uint32_t p) { return (p & 0xff00ff00) | (p >> 16 & 0xff) | (p & 0xff) << 16; }

static uint32_t faded(uint32_t p, uint32_t by)	/* by: 0 to 256 */
{
	return ((p & 0xff00ff) * by >> 8 & 0xff00ff) | ((p >> 8 & 0xff00ff) * by & 0xff00ff00);
}

static void blend(uint32_t *to, const uint32_t *from, int n)
{
	for (; n > 0; n--, to++) {
		uint32_t p = *from++, a = p >> 24;

		if (a == 255) *to = p;
		else if (p) *to = p + faded(*to, 256 - a - (a >> 7));
	}
}

static void blend_faded(uint32_t *to, const uint32_t *from, int n, uint32_t by)
{
	for (; n > 0; n--, to++) {
		uint32_t p = faded(*from++, by), a = p >> 24;

		if (p) *to = p + faded(*to, 256 - a - (a >> 7));
	}
}

static void fill(uint32_t *to, uint32_t p, int n)
{
	uint32_t a = p >> 24;

	if (a == 255)
		for (; n > 0; n--) *to++ = p;
	else if (p)
		for (a = 256 - a - (a >> 7); n > 0; n--, to++) *to = p + faded(*to, a);
}

static const uint32_t *line_of(const struct buffer *b, int x, int y) { return (const uint32_t *)(uintptr_t)b->at + y * b->stride + x; }
static int usable(const struct buffer *b) { return b && b->magic == PICTURE_MAGIC && b->at; }

static void draw(struct rect d)
{
	uint32_t line[WIDEST];

	for (int y = d.y1; y < d.y2; y++) {
		uint32_t *to = s.at + y * s.stride;
		int client = 0;

		memset(line + d.x1, 0, (d.x2 - d.x1) * 4);
		for (int i = 0; i < s.count; i++) {
			const struct layer *l = s.order[i];

			if (l->type == HWC2_COMPOSITION_CLIENT) {
				if (!client++ && usable(s.target))
					blend(line + d.x1, line_of(s.target, d.x1, y), d.x2 - d.x1);
				continue;
			}
			for (int k = 0; k < l->visible.n; k++) {
				const struct rect *v = &l->visible.r[k];
				int x1 = most(most(d.x1, v->x1), l->frame.x1), n = least(least(d.x2, v->x2), l->frame.x2) - x1;
				const uint32_t *from;

				if (y < most(v->y1, l->frame.y1) || y >= least(v->y2, l->frame.y2) || n <= 0)
					continue;
				if (l->type == HWC2_COMPOSITION_SOLID_COLOR) {
					fill(line + x1, l->color, n);
					continue;
				}
				from = line_of(l->buffer, x1 - l->frame.x1 + (int)l->crop.left, y - l->frame.y1 + (int)l->crop.top);
				if (l->blend == HWC2_BLEND_MODE_NONE)
					memcpy(line + x1, from, n * 4);
				else if (l->alpha >= 1)
					blend(line + x1, from, n);
				else
					blend_faded(line + x1, from, n, l->alpha * 256);
			}
		}
		if (s.swap)
			for (int x = d.x1; x < d.x2; x++) to[x] = swapped(line[x]);
		else
			memcpy(to + d.x1, line + d.x1, (d.x2 - d.x1) * 4);
	}
	s.pixels += (d.x2 - d.x1) * (d.y2 - d.y1);
}

static int64_t clock_ns(clockid_t which)
{
	struct timespec t;

	clock_gettime(which, &t);
	return t.tv_sec * 1000000000ll + t.tv_nsec;
}

static int64_t now(void) { return clock_ns(CLOCK_MONOTONIC); }

static void log_numbers(void);

static void show(void)
{
	struct drm_clip_rect clips[RECTS];
	struct drm_mode_fb_dirty_cmd dirty = { .fb_id = s.picture, .num_clips = s.dirty.n, .clips_ptr = (uintptr_t)clips };

	for (int i = 0; i < s.count && s.dirty.n; i++) {
		struct layer *l = s.order[i];
		int client = l->type == HWC2_COMPOSITION_CLIENT, *fresh = client ? &s.target_fresh : &l->fresh;
		const struct buffer *b = client ? s.target : l->buffer;

		if (l->type == HWC2_COMPOSITION_SOLID_COLOR || !*fresh || !usable(b)) continue;
		picture_sync(b, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
		*fresh = 0;
	}
	for (int i = 0; i < s.dirty.n; i++) {
		struct rect r = s.dirty.r[i];

		draw(r);
		clips[i] = (struct drm_clip_rect){ r.x1, r.y1, r.x2, r.y2 };
	}
	if (dirty.num_clips && ioctl(s.card, DRM_IOCTL_MODE_DIRTYFB, &dirty))
		SAY("the display driver refuses: %s", strerror(errno));
	s.dirty.n = 0;
}

/* What SurfaceFlinger calls. A change of anything but a picture's contents draws the whole screen again. */

typedef hwc2_device_t dev;
typedef hwc2_display_t display;
typedef hwc2_layer_t handle;

static struct layer *layer_of(handle h) { return h && h <= LAYERS && s.layers[h - 1].used ? &s.layers[h - 1] : NULL; }

#define SETTER(name, ...) static int32_t name(dev *device, display which, handle h, __VA_ARGS__)
#define LAYER LOCKED; struct layer *l = layer_of(h); if (!l) return HWC2_ERROR_BAD_LAYER
#define CHANGE(field, value) do { __typeof__(l->field) new = value; if (memcmp(&l->field, &new, sizeof(new))) { l->field = new; s.all = 1; } } while (0)

static void take(int fence)	/* a program's picture is complete when this is */
{
	if (fence < 0)
		return;
	poll(&(struct pollfd){ .fd = fence, .events = POLLIN }, 1, 1000);
	close(fence);
}

SETTER(layer_buffer, buffer_handle_t buffer, int32_t fence)
{
	take(fence);
	LAYER;
	l->buffer = (const struct buffer *)buffer;
	l->fresh = 1;
	return 0;
}
SETTER(layer_damage, hwc_region_t damage) { LAYER; l->damaged = !damage.numRects; l->damage = region_of(damage); return 0; }
SETTER(layer_blend, int32_t mode) { LAYER; CHANGE(blend, mode); return 0; }
SETTER(layer_color, hwc_color_t c) { LAYER; CHANGE(color, faded(c.r | c.g << 8 | c.b << 16, c.a + (c.a >> 7)) | (uint32_t)c.a << 24); return 0; }
SETTER(layer_type, int32_t type) { LAYER; l->asked = type; return 0; }	/* validate looks whether this changes anything */
SETTER(layer_dataspace, int32_t dataspace) { return 0; }
SETTER(layer_frame, hwc_rect_t f) { LAYER; CHANGE(frame, ((struct rect){ f.left, f.top, f.right, f.bottom })); return 0; }
SETTER(layer_alpha, float alpha) { LAYER; CHANGE(alpha, alpha); return 0; }
SETTER(layer_crop, hwc_frect_t crop) { LAYER; CHANGE(crop, crop); return 0; }
SETTER(layer_transform, int32_t transform) { LAYER; CHANGE(transform, transform); return 0; }
SETTER(layer_visible, hwc_region_t visible) { LAYER; CHANGE(visible, region_of(visible)); return 0; }
SETTER(layer_z, uint32_t z) { LAYER; CHANGE(z, (int)z); return 0; }
SETTER(cursor, int32_t x, int32_t y) { return HWC2_ERROR_BAD_LAYER; }

static int32_t create_layer(dev *device, display which, handle *out)
{
	LOCKED;
	for (int i = 0; i < LAYERS; i++)
		if (!s.layers[i].used) {
			s.layers[i] = (struct layer){ .used = 1, .alpha = 1, .asked = HWC2_COMPOSITION_CLIENT, .blend = HWC2_BLEND_MODE_NONE, .damaged = 1 };
			s.all = 1;
			*out = i + 1;
			return 0;
		}
	return HWC2_ERROR_NO_RESOURCES;
}

static int32_t destroy_layer(dev *device, display which, handle h)
{
	LAYER;
	l->used = 0;
	s.count = 0;	/* the order is made again before anything is drawn */
	s.all = 1;
	return 0;
}

static int whole(float f) { return f == (int)f; }

static int easy(const struct layer *l)
{
	if (l->asked == HWC2_COMPOSITION_SOLID_COLOR)
		return 1;
	return (l->asked == HWC2_COMPOSITION_DEVICE || l->asked == HWC2_COMPOSITION_CURSOR) && usable(l->buffer) && !l->transform &&
		(l->blend == HWC2_BLEND_MODE_PREMULTIPLIED || (l->blend == HWC2_BLEND_MODE_NONE && l->alpha >= 1)) &&
		(l->buffer->format == HAL_PIXEL_FORMAT_RGBA_8888 || l->buffer->format == HAL_PIXEL_FORMAT_RGBX_8888 || l->buffer->format == HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED) &&
		whole(l->crop.left) && whole(l->crop.top) && l->crop.left >= 0 && l->crop.top >= 0 && l->crop.right <= l->buffer->width && l->crop.bottom <= l->buffer->height &&
		l->crop.right - l->crop.left == l->frame.x2 - l->frame.x1 && l->crop.bottom - l->crop.top == l->frame.y2 - l->frame.y1;
}

static int32_t validate(dev *device, display which, uint32_t *types, uint32_t *requests)
{
	int low = LAYERS, high = -1;
	LOCKED;

	s.count = 0;
	for (int i = 0; i < LAYERS; i++) {
		struct layer *l = &s.layers[i];
		int k = s.count;

		if (!l->used) continue;
		for (; k > 0 && s.order[k - 1]->z > l->z; k--) s.order[k] = s.order[k - 1];
		s.order[k] = l;
		s.count++;
	}
	for (int i = 0; i < s.count; i++)
		if (!easy(s.order[i])) { low = least(low, i); high = i; }
	*types = *requests = 0;
	for (int i = 0; i < s.count; i++) {
		struct layer *l = s.order[i];
		int type = i >= low && i <= high ? HWC2_COMPOSITION_CLIENT : l->asked == HWC2_COMPOSITION_SOLID_COLOR ? HWC2_COMPOSITION_SOLID_COLOR : HWC2_COMPOSITION_DEVICE;

		if (type != l->type) { l->type = type; s.all = 1; }
		*types += type != l->asked;
	}
	return *types ? HWC2_ERROR_HAS_CHANGES : 0;
}

static int32_t changed_types(dev *device, display which, uint32_t *n, handle *layers, int32_t *types)
{
	uint32_t k = 0;
	LOCKED;

	for (int i = 0; i < s.count; i++) {
		if (s.order[i]->type == s.order[i]->asked) continue;
		if (layers && k < *n) { layers[k] = s.order[i] - s.layers + 1; types[k] = s.order[i]->type; }
		k++;
	}
	*n = k;
	return 0;
}

static int32_t accept_changes(dev *device, display which)
{
	LOCKED;
	for (int i = 0; i < s.count; i++) s.order[i]->asked = s.order[i]->type;
	return 0;
}

static int32_t client_target(dev *device, display which, buffer_handle_t target, int32_t fence, int32_t dataspace, hwc_region_t damage)
{
	take(fence);
	LOCKED;
	s.target = (const struct buffer *)target;
	s.target_fresh = 1;
	return 0;
}

static int32_t present(dev *device, display which, int32_t *fence)
{
	int64_t begin = now(), work = clock_ns(CLOCK_THREAD_CPUTIME_ID);
	int client = 0;
	LOCKED;

	*fence = -1;
	if (s.off)
		return 0;
	for (int i = 0; i < s.count; i++) {
		const struct layer *l = s.order[i];

		client |= l->type == HWC2_COMPOSITION_CLIENT;
		if (l->type == HWC2_COMPOSITION_DEVICE && !usable(l->buffer))
			return HWC2_ERROR_NOT_VALIDATED;
		if (s.all || l->type == HWC2_COMPOSITION_SOLID_COLOR)
			continue;
		if (l->damaged || l->transform || l->crop.right - l->crop.left != l->frame.x2 - l->frame.x1 || l->crop.bottom - l->crop.top != l->frame.y2 - l->frame.y1) {
			if (l->damaged || l->damage.n) add_dirty(l->frame);
			continue;
		}
		for (int k = 0; k < l->damage.n; k++) {
			struct rect r = l->damage.r[k];
			int x = l->frame.x1 - (int)l->crop.left, y = l->frame.y1 - (int)l->crop.top;

			add_dirty(both((struct rect){ r.x1 + x, r.y1 + y, r.x2 + x, r.y2 + y }, l->frame));
		}
	}
	if (s.all)
		add_dirty((struct rect){ 0, 0, s.width, s.height });
	s.all = 0;
	s.pictures++;
	s.with_client += client;
	show();
	s.ns += now() - begin;
	s.work_ns += clock_ns(CLOCK_THREAD_CPUTIME_ID) - work;
	if (s.pictures == 500)
		log_numbers();
	return 0;
}

static int32_t release_fences(dev *device, display which, uint32_t *n, handle *layers, int32_t *fences) { *n = 0; return 0; }
static int32_t requests(dev *device, display which, int32_t *display_requests, uint32_t *n, handle *layers, int32_t *layer_requests) { *display_requests = 0; *n = 0; return 0; }

static void *vsync_thread(void *unused)
{
	int64_t next = now();

	for (;;) {
		struct timespec t;
		HWC2_PFN_VSYNC call;

		pthread_mutex_lock(&s.lock);
		while (!s.vsync_on || !s.vsync) pthread_cond_wait(&s.vsync_wake, &s.lock);
		call = s.vsync;
		pthread_mutex_unlock(&s.lock);
		next += PERIOD * most(1, (now() - next + PERIOD - 1) / PERIOD);
		t = (struct timespec){ next / 1000000000, next % 1000000000 };
		clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL);
		call(s.vsync_data, 1, next);
	}
	return NULL;
}

static int32_t set_vsync(dev *device, display which, int32_t on)
{
	LOCKED;
	s.vsync_on = on == HWC2_VSYNC_ENABLE;
	pthread_cond_signal(&s.vsync_wake);
	return 0;
}

static int32_t callback(dev *device, int32_t what, hwc2_callback_data_t data, hwc2_function_pointer_t call)
{
	if (what == HWC2_CALLBACK_VSYNC) {
		LOCKED;
		s.vsync = (HWC2_PFN_VSYNC)call;
		s.vsync_data = data;
		pthread_cond_signal(&s.vsync_wake);
	} else if (what == HWC2_CALLBACK_HOTPLUG && call) {
		((HWC2_PFN_HOTPLUG)call)(data, 1, HWC2_CONNECTION_CONNECTED);
	}
	return 0;
}

static int32_t set_power(dev *device, display which, int32_t mode)
{
	LOCKED;
	s.off = mode == HWC2_POWER_MODE_OFF;
	s.all = 1;
	if (s.off) {
		s.count = 0;	/* black */
		add_dirty((struct rect){ 0, 0, s.width, s.height });
		show();
	}
	return 0;
}

static int32_t attribute(dev *device, display which, hwc2_config_t config, int32_t what, int32_t *out)
{
	switch (what) {
	case HWC2_ATTRIBUTE_WIDTH: *out = s.width; break;
	case HWC2_ATTRIBUTE_HEIGHT: *out = s.height; break;
	case HWC2_ATTRIBUTE_VSYNC_PERIOD: *out = PERIOD; break;
	case HWC2_ATTRIBUTE_DPI_X: case HWC2_ATTRIBUTE_DPI_Y: *out = 160000; break;
	default: *out = -1; return HWC2_ERROR_UNSUPPORTED;
	}
	return 0;
}

/* Every list with one element works the same way: without room for it only the number comes back. */
static int32_t configs(dev *device, display which, uint32_t *n, hwc2_config_t *out) { if (out) *out = 0; *n = 1; return 0; }
static int32_t color_modes(dev *device, display which, uint32_t *n, int32_t *out) { if (out) *out = 0; *n = 1; return 0; }
static int32_t name(dev *device, display which, uint32_t *n, char *out) { if (out) memcpy(out, "a5100", 5); *n = 5; return 0; }
static int32_t active_config(dev *device, display which, hwc2_config_t *out) { *out = 0; return 0; }
static int32_t set_config(dev *device, display which, hwc2_config_t config) { return config ? HWC2_ERROR_BAD_CONFIG : 0; }
static int32_t set_color_mode(dev *device, display which, int32_t mode) { return mode ? HWC2_ERROR_UNSUPPORTED : 0; }
static int32_t set_color_transform(dev *device, display which, const float *matrix, int32_t hint) { return 0; }
static int32_t type(dev *device, display which, int32_t *out) { *out = HWC2_DISPLAY_TYPE_PHYSICAL; return 0; }
static int32_t doze(dev *device, display which, int32_t *out) { *out = 0; return 0; }
static int32_t hdr(dev *device, display which, uint32_t *n, int32_t *types, float *a, float *b, float *c) { *n = 0; return 0; }
static int32_t target_support(dev *device, display which, uint32_t w, uint32_t h, int32_t format, int32_t dataspace) { return format == HAL_PIXEL_FORMAT_RGBA_8888 ? 0 : HWC2_ERROR_UNSUPPORTED; }
static uint32_t no_virtual(dev *device) { return 0; }
static int32_t create_virtual(dev *device, uint32_t w, uint32_t h, int32_t *format, display *out) { return HWC2_ERROR_NO_RESOURCES; }
static int32_t destroy_virtual(dev *device, display which) { return HWC2_ERROR_BAD_DISPLAY; }
static int32_t output_buffer(dev *device, display which, buffer_handle_t buffer, int32_t fence) { return HWC2_ERROR_UNSUPPORTED; }

static void dump(dev *device, uint32_t *size, char *out) { *size = 0; }	/* SurfaceFlinger's report needs OpenGL and ends the program, so the numbers go into the log */

static void log_numbers(void)
{
	int64_t t = now();

	SAY("%u pictures in %u ms, %u with parts from SurfaceFlinger, each %u us of work, %u us with waiting, %u pixels", s.pictures, (unsigned int)((t - s.since) / 1000000), s.with_client,
	    (unsigned int)(s.work_ns / 1000 / s.pictures), (unsigned int)(s.ns / 1000 / s.pictures), s.pixels / s.pictures);
	s.since = t;
	for (int i = 0; i < s.count; i++) {
		const struct layer *l = s.order[i];

		SAY("  type %d blend %d alpha %.2f transform %d frame %d,%d-%d,%d crop %.1f,%.1f-%.1f,%.1f format %x, %d visible parts", l->type, l->blend, l->alpha, l->transform, l->frame.x1, l->frame.y1,
		    l->frame.x2, l->frame.y2, l->crop.left, l->crop.top, l->crop.right, l->crop.bottom, usable(l->buffer) ? l->buffer->format : 0, l->visible.n);
	}
	s.pictures = s.with_client = s.pixels = s.ns = s.work_ns = 0;
}

static hwc2_function_pointer_t function(dev *device, int32_t which)
{
#define IS(name, f) case HWC2_FUNCTION_##name: return (hwc2_function_pointer_t)f
	switch (which) {
	IS(ACCEPT_DISPLAY_CHANGES, accept_changes); IS(CREATE_LAYER, create_layer); IS(CREATE_VIRTUAL_DISPLAY, create_virtual); IS(DESTROY_LAYER, destroy_layer);
	IS(DESTROY_VIRTUAL_DISPLAY, destroy_virtual); IS(DUMP, dump); IS(GET_ACTIVE_CONFIG, active_config); IS(GET_CHANGED_COMPOSITION_TYPES, changed_types);
	IS(GET_CLIENT_TARGET_SUPPORT, target_support); IS(GET_COLOR_MODES, color_modes); IS(GET_DISPLAY_ATTRIBUTE, attribute); IS(GET_DISPLAY_CONFIGS, configs); IS(GET_DISPLAY_NAME, name);
	IS(GET_DISPLAY_REQUESTS, requests); IS(GET_DISPLAY_TYPE, type); IS(GET_DOZE_SUPPORT, doze); IS(GET_HDR_CAPABILITIES, hdr); IS(GET_MAX_VIRTUAL_DISPLAY_COUNT, no_virtual);
	IS(GET_RELEASE_FENCES, release_fences); IS(PRESENT_DISPLAY, present); IS(REGISTER_CALLBACK, callback); IS(SET_ACTIVE_CONFIG, set_config); IS(SET_CLIENT_TARGET, client_target);
	IS(SET_COLOR_MODE, set_color_mode); IS(SET_COLOR_TRANSFORM, set_color_transform); IS(SET_CURSOR_POSITION, cursor); IS(SET_LAYER_BLEND_MODE, layer_blend); IS(SET_LAYER_BUFFER, layer_buffer);
	IS(SET_LAYER_COLOR, layer_color); IS(SET_LAYER_COMPOSITION_TYPE, layer_type); IS(SET_LAYER_DATASPACE, layer_dataspace); IS(SET_LAYER_DISPLAY_FRAME, layer_frame);
	IS(SET_LAYER_PLANE_ALPHA, layer_alpha); IS(SET_LAYER_SOURCE_CROP, layer_crop); IS(SET_LAYER_SURFACE_DAMAGE, layer_damage); IS(SET_LAYER_TRANSFORM, layer_transform);
	IS(SET_LAYER_VISIBLE_REGION, layer_visible); IS(SET_LAYER_Z_ORDER, layer_z); IS(SET_OUTPUT_BUFFER, output_buffer); IS(SET_POWER_MODE, set_power); IS(SET_VSYNC_ENABLED, set_vsync);
	IS(VALIDATE_DISPLAY, validate);
	}
	return NULL;
}

static void capabilities(dev *device, uint32_t *n, int32_t *out) { *n = 0; }

/* The mode with square pixels if there is one (cxd90014_drm.c), or else the first one. */
static int find_mode(uint32_t *crtc, uint32_t *connector, struct drm_mode_modeinfo *mode)
{
	uint32_t crtcs[4], connectors[4], encoders[4];
	struct drm_mode_modeinfo modes[64];
	struct drm_mode_card_res r = { .count_crtcs = 4, .count_connectors = 4, .crtc_id_ptr = (uintptr_t)crtcs, .connector_id_ptr = (uintptr_t)connectors };
	struct drm_mode_get_connector c = { 0 };

	if (ioctl(s.card, DRM_IOCTL_MODE_GETRESOURCES, &r) || !r.count_crtcs || !r.count_connectors)
		return -ENODEV;
	c.connector_id = connectors[0];
	if (ioctl(s.card, DRM_IOCTL_MODE_GETCONNECTOR, &c))	/* the first call looks for modes and counts them */
		return -errno;
	c.count_modes = least(c.count_modes, 64); c.modes_ptr = (uintptr_t)modes;
	c.count_encoders = least(c.count_encoders, 4); c.encoders_ptr = (uintptr_t)encoders;
	c.count_props = 0;
	if (ioctl(s.card, DRM_IOCTL_MODE_GETCONNECTOR, &c) || !c.count_modes)
		return -ENODEV;
	*mode = modes[0];
	for (uint32_t i = 0; i < c.count_modes; i++)
		if (modes[i].hdisplay == 640 && modes[i].vdisplay == 360)
			*mode = modes[i];
	*crtc = crtcs[0]; *connector = connectors[0];
	return mode->hdisplay > WIDEST ? -EINVAL : 0;
}

static int close_screen(struct hw_device_t *device) { return 0; }	/* the service runs as long as Android */

static int open_screen(const struct hw_module_t *module, const char *id, struct hw_device_t **out)
{
	struct drm_mode_create_dumb memory = { .bpp = 32 };
	struct drm_mode_fb_cmd2 picture = { .pixel_format = DRM_FORMAT_XBGR8888 };
	struct drm_mode_map_dumb map = { 0 };
	struct drm_mode_crtc mode = { .count_connectors = 1, .mode_valid = 1 };
	uint32_t connector;
	pthread_t thread;
	void *p;

	if (strcmp(id, HWC_HARDWARE_COMPOSER))
		return -EINVAL;
	s.card = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
	if (s.card < 0 || find_mode(&mode.crtc_id, &connector, &mode.mode))
		goto failed;
	picture.width = memory.width = s.width = mode.mode.hdisplay;
	picture.height = memory.height = s.height = mode.mode.vdisplay;
	if (ioctl(s.card, DRM_IOCTL_MODE_CREATE_DUMB, &memory))
		goto failed;
	picture.handles[0] = map.handle = memory.handle; picture.pitches[0] = memory.pitch; s.stride = memory.pitch / 4;
	if (ioctl(s.card, DRM_IOCTL_MODE_ADDFB2, &picture)) {	/* the emulator */
		s.swap = 1; picture.pixel_format = DRM_FORMAT_XRGB8888;
		if (ioctl(s.card, DRM_IOCTL_MODE_ADDFB2, &picture))
			goto failed;
	}
	if (ioctl(s.card, DRM_IOCTL_MODE_MAP_DUMB, &map))
		goto failed;
	p = mmap(NULL, memory.size, PROT_READ | PROT_WRITE, MAP_SHARED, s.card, map.offset);
	if (p == MAP_FAILED)
		goto failed;
	s.at = p;
	memset(p, 0, memory.size);
	mode.fb_id = s.picture = picture.fb_id; mode.set_connectors_ptr = (uintptr_t)&connector;
	if (ioctl(s.card, DRM_IOCTL_MODE_SETCRTC, &mode))
		goto failed;
	s.all = 1;
	s.device = (hwc2_device_t){ .common = { .tag = HARDWARE_DEVICE_TAG, .version = HWC_DEVICE_API_VERSION_2_0, .module = (struct hw_module_t *)module, .close = close_screen },
				    .getCapabilities = capabilities, .getFunction = function };
	pthread_create(&thread, NULL, vsync_thread, NULL);
	SAY("%dx%d%s", s.width, s.height, s.swap ? ", red and blue swapped" : "");
	*out = &s.device.common;
	return 0;
failed:
	SAY("no screen: %s", strerror(errno));
	return -ENODEV;
}

static struct hw_module_methods_t methods = { .open = open_screen };

__attribute__((visibility("default"))) struct hw_module_t HAL_MODULE_INFO_SYM = {
	.tag = HARDWARE_MODULE_TAG, .module_api_version = HWC_MODULE_API_VERSION_0_1, .id = HWC_HARDWARE_MODULE_ID, .name = "Windows onto a screen, by the processor", .author = "a5100-mainline-linux", .methods = &methods,
};
