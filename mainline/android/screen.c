/*
 * The way from Android to the screen. Android's display service has an adapter for a plain "framebuffer device" (libhwc2onfbadapter), and this is that device. It copies what changed in a
 * finished picture into a buffer of the kernel's display driver and tells the driver which part that is. No display server and no second copy of everything in between.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <android/log.h>
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <hardware/fb.h>
#include <hardware/gralloc.h>
#include "picture_memory.h"

#define SAY(...) __android_log_print(ANDROID_LOG_INFO, "a5100-screen", __VA_ARGS__)
#define RATE 25		/* pictures a second that Android draws at most. The processor draws them all, more only makes everything slower */
#define BANDS 8		/* separate changed parts that the driver is told of */

struct screen {
	framebuffer_device_t device;	/* first */
	int card, swap;			/* swap: the driver wants blue first, Android draws red first */
	uint32_t buffer, width, height, stride;	/* stride in pixels */
	uint32_t *at;
};

static uint32_t swapped(uint32_t p) { return (p & 0xff00ff00) | (p >> 16 & 0xff) | (p & 0xff) << 16; }

/* Copies the pixels of a line that changed. Returns whether there are any, and makes the range from *x1 to *x2 include them. */
static int copy_line(uint32_t *to, const uint32_t *from, uint32_t width, int swap, uint32_t *x1, uint32_t *x2)
{
	uint32_t first = 0, last = width & ~7u;

#define DIFFERS(i) ((to[i] ^ from[i]) | (to[i + 1] ^ from[i + 1]) | (to[i + 2] ^ from[i + 2]) | (to[i + 3] ^ from[i + 3]) | (to[i + 4] ^ from[i + 4]) | (to[i + 5] ^ from[i + 5]) | (to[i + 6] ^ from[i + 6]) | (to[i + 7] ^ from[i + 7]))
	if (swap) {	/* only the emulator */
		for (uint32_t x = 0; x < width; x++)
			to[x] = swapped(from[x]);
		*x1 = 0; *x2 = width;
		return 1;
	}
	while (first < last && !DIFFERS(first)) first += 8;
	if (first == last) return 0;
	while (!DIFFERS(last - 8)) last -= 8;
	memcpy(to + first, from + first, (last - first) * 4);
	if (first < *x1) *x1 = first;
	if (last > *x2) *x2 = last;
	return 1;
}

static int post(struct framebuffer_device_t *device, buffer_handle_t handle)
{
	struct screen *s = (struct screen *)device;
	const struct buffer *b = (const struct buffer *)handle;
	struct drm_clip_rect clips[BANDS];
	struct drm_mode_fb_dirty_cmd dirty = { .fb_id = s->buffer, .clips_ptr = (uintptr_t)clips };
	uint32_t quiet = ~0u, n = 0;

	if (!b || b->magic != PICTURE_MAGIC || !b->at || (uint32_t)b->width < s->width || (uint32_t)b->height < s->height)
		return -EINVAL;
	for (uint32_t y = 0; y < s->height; y++) {
		uint32_t x1 = s->width, x2 = 0;

		if (!copy_line(s->at + y * s->stride, (const uint32_t *)(uintptr_t)b->at + y * b->stride, s->width, s->swap, &x1, &x2))
			continue;
		if (!n || (y - quiet > 8 && n < BANDS))
			clips[n++] = (struct drm_clip_rect){ x1, y, x2, y + 1 };
		else {
			struct drm_clip_rect *c = &clips[n - 1];

			if (x1 < c->x1) c->x1 = x1;
			if (x2 > c->x2) c->x2 = x2;
			c->y2 = y + 1;
		}
		quiet = y;
	}
	dirty.num_clips = n;
	return n && ioctl(s->card, DRM_IOCTL_MODE_DIRTYFB, &dirty) ? -errno : 0;
}

static int swap_interval(struct framebuffer_device_t *device, int interval) { return 0; }
static int enable(struct framebuffer_device_t *device, int on) { return 0; }
static int close_screen(struct hw_device_t *device) { close(((struct screen *)device)->card); free(device); return 0; }

/* The mode with square pixels if there is one (cxd90014_drm.c), or else the first one. */
static int find_mode(int card, uint32_t *crtc, uint32_t *connector, struct drm_mode_modeinfo *mode)
{
	uint32_t crtcs[4], connectors[4], encoders[4];
	struct drm_mode_modeinfo modes[64];
	struct drm_mode_card_res r = { .count_crtcs = 4, .count_connectors = 4, .crtc_id_ptr = (uintptr_t)crtcs, .connector_id_ptr = (uintptr_t)connectors };
	struct drm_mode_get_connector c = { 0 };

	if (ioctl(card, DRM_IOCTL_MODE_GETRESOURCES, &r) || !r.count_crtcs || !r.count_connectors)
		return -ENODEV;
	c.connector_id = connectors[0];
	if (ioctl(card, DRM_IOCTL_MODE_GETCONNECTOR, &c))	/* the first call looks for modes and counts them */
		return -errno;
	c.count_modes = c.count_modes > 64 ? 64 : c.count_modes; c.modes_ptr = (uintptr_t)modes;
	c.count_encoders = c.count_encoders > 4 ? 4 : c.count_encoders; c.encoders_ptr = (uintptr_t)encoders;
	c.count_props = 0;
	if (ioctl(card, DRM_IOCTL_MODE_GETCONNECTOR, &c) || !c.count_modes)
		return -ENODEV;
	*mode = modes[0];
	for (uint32_t i = 0; i < c.count_modes; i++)
		if (modes[i].hdisplay == 640 && modes[i].vdisplay == 360)
			*mode = modes[i];
	*crtc = crtcs[0]; *connector = connectors[0];
	return 0;
}

int screen_open(const struct hw_module_t *module, struct hw_device_t **out)
{
	struct screen *s = calloc(1, sizeof(*s));
	struct drm_mode_create_dumb memory = { .bpp = 32 };
	struct drm_mode_fb_cmd2 picture = { .pixel_format = DRM_FORMAT_XBGR8888 };
	struct drm_mode_map_dumb map = { 0 };
	struct drm_mode_crtc show = { .count_connectors = 1, .mode_valid = 1 };
	uint32_t connector;
	void *p;

	if (!s)
		return -ENOMEM;
	s->card = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
	if (s->card < 0 || find_mode(s->card, &show.crtc_id, &connector, &show.mode))
		goto failed;
	picture.width = memory.width = s->width = show.mode.hdisplay;
	picture.height = memory.height = s->height = show.mode.vdisplay;
	if (ioctl(s->card, DRM_IOCTL_MODE_CREATE_DUMB, &memory))
		goto failed;
	picture.handles[0] = map.handle = memory.handle; picture.pitches[0] = memory.pitch; s->stride = memory.pitch / 4;
	if (ioctl(s->card, DRM_IOCTL_MODE_ADDFB2, &picture)) {
		s->swap = 1; picture.pixel_format = DRM_FORMAT_XRGB8888;
		if (ioctl(s->card, DRM_IOCTL_MODE_ADDFB2, &picture))
			goto failed;
	}
	if (ioctl(s->card, DRM_IOCTL_MODE_MAP_DUMB, &map))
		goto failed;
	p = mmap(NULL, memory.size, PROT_READ | PROT_WRITE, MAP_SHARED, s->card, map.offset);
	if (p == MAP_FAILED)
		goto failed;
	s->at = p;
	memset(p, 0, memory.size);
	show.fb_id = s->buffer = picture.fb_id; show.set_connectors_ptr = (uintptr_t)&connector;
	if (ioctl(s->card, DRM_IOCTL_MODE_SETCRTC, &show))
		goto failed;
	SAY("%ux%u%s", s->width, s->height, s->swap ? ", red and blue swapped" : "");

	/* the numbers in the structure are constants for everybody else */
	{
		const framebuffer_device_t d = {
			.common = { .tag = HARDWARE_DEVICE_TAG, .module = (struct hw_module_t *)module, .close = close_screen },
			.width = s->width, .height = s->height, .stride = s->width, .format = HAL_PIXEL_FORMAT_RGBA_8888, .xdpi = 160, .ydpi = 160, .fps = RATE,
			.minSwapInterval = 1, .maxSwapInterval = 1, .numFramebuffers = 2,
			.setSwapInterval = swap_interval, .post = post, .enableScreen = enable,
		};
		memcpy(&s->device, &d, sizeof(d));
	}
	*out = &s->device.common;
	return 0;
failed:
	SAY("no screen: %s", strerror(errno));
	if (s->card >= 0) close(s->card);
	free(s);
	return -ENODEV;
}
