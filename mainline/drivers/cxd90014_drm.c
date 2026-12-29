// SPDX-License-Identifier: GPL-2.0-only
/*
 * Screen of Sony CXD90014 cameras.
 *
 * Sony's software has set the display up by the time Linux starts, and this driver keeps that setup: 640x480 at 50 Hz,
 * 16 bits a pixel. It wakes the panel over its serial port and then feeds it. The picture reader works through one
 * picture and stops, so it has to be started again for every frame.
 *
 * Pictures with 32 bits a pixel are copied and converted by the processor. A picture that already has the format of the
 * screen and lies in one piece, as the graphics chip makes them, is read from where it is.
 */
#include <drm/clients/drm_client_setup.h>
#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_atomic_state_helper.h>
#include <drm/drm_crtc_helper.h>
#include <drm/drm_damage_helper.h>
#include <drm/drm_drv.h>
#include <drm/drm_fbdev_shmem.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem_atomic_helper.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_gem_shmem_helper.h>
#include <drm/drm_managed.h>
#include <drm/drm_modes.h>
#include <drm/drm_print.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_vblank.h>
#include <drm/drm_vblank_helper.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/prefetch.h>

#define WIDTH		640
#define HEIGHT		480
#define SQUARE_HEIGHT	360	/* lines of the mode with square pixels */
#define PITCH		(WIDTH * 2)

/* Picture reader */
#define READER_CTRL	0x00
#define READER_ON	0x3	/* bit 0 clears itself at the end of the picture */
#define READER_ADDR	0x20

/* Serial port. The meaning of most settings is unknown, the values are the ones Sony's software uses. */
#define SIO_CTRL	0x00
#define SIO_START	BIT(29)
#define SIO_BUSY	BIT(25)
#define SIO_SELECT	0x10
#define SIO_COUNT	0x40
#define SIO_DATA	0x100

struct cxd90014_display {
	struct drm_device drm;
	struct drm_plane plane;
	struct drm_crtc crtc;
	struct drm_encoder encoder;
	struct drm_connector connector;
	void __iomem *reader;
	void __iomem *sio;
	u16 *picture;
	u32 picture_addr;
	u32 shown_addr;		/* what the reader gets for the next frame */
	int irq;
};

#define to_display(d) container_of(d, struct cxd90014_display, drm)

/* Panel start-up: fd selects a page of registers, the pairs after it are register and value. */
static const struct {
	u8 len;
	u8 data[98];
} panel_start[] = {
	{ .len = 4, .data = {
		0xfd, 0x00, 0x02, 0x00,
	} },
	{ .len = 98, .data = {
		0xfd, 0xa3, 0x01, 0x09, 0x02, 0xb8, 0x03, 0x10, 0x04, 0x25, 0x05, 0x02,
		0x11, 0x05, 0x12, 0xdf, 0x13, 0x00, 0x14, 0x09, 0x15, 0x00, 0x16, 0x00,
		0x17, 0x00, 0x18, 0x00, 0x19, 0x00, 0x1a, 0x00, 0x1b, 0x00, 0x1c, 0x00,
		0x21, 0xff, 0x22, 0xff, 0x23, 0x59, 0x24, 0x31, 0x25, 0x18, 0x26, 0x08,
		0x27, 0xe0, 0x28, 0x00, 0x29, 0x68, 0x2a, 0xf2, 0x2b, 0xa1, 0x2c, 0x55,
		0x2d, 0x86, 0x31, 0xc3, 0x32, 0x08, 0x33, 0x20, 0x34, 0x40, 0x35, 0xff,
		0x36, 0x00, 0x37, 0xc0, 0x38, 0x30, 0x39, 0x00, 0x3a, 0xff, 0x3b, 0x00,
		0x3c, 0xff, 0xfd, 0x00, 0x1c, 0x00, 0xfd, 0x00, 0x1c, 0x00, 0xfd, 0x00,
		0x01, 0x00,
	} },
	{ .len = 24, .data = {
		0xfd, 0xa2, 0x01, 0x00, 0x02, 0x00, 0x03, 0x00, 0x04, 0x00, 0x05, 0x00,
		0xfd, 0x00, 0x1c, 0x00, 0xfd, 0x00, 0x1c, 0x00, 0xfd, 0x00, 0x01, 0x00,
	} },
	{ .len = 70, .data = {
		0xfd, 0x00, 0x03, 0x01, 0x04, 0x40, 0x05, 0x14, 0x0c, 0x00, 0x0d, 0x40,
		0x0e, 0x40, 0x0f, 0x40, 0x17, 0x00, 0x18, 0x00, 0x19, 0x95, 0x1a, 0x7a,
		0x1c, 0x00, 0x1d, 0x06, 0x2b, 0x01, 0x44, 0x00, 0x45, 0x50, 0x51, 0xc3,
		0x53, 0x24, 0x55, 0x14, 0x59, 0x00, 0x5a, 0x00, 0x5b, 0x00, 0x5c, 0x00,
		0x5d, 0x01, 0x5e, 0x00, 0x8a, 0x00, 0x8b, 0x3f, 0x8c, 0x00, 0xfd, 0x00,
		0x1c, 0x00, 0xfd, 0x00, 0x1c, 0x00, 0xfd, 0x00, 0x01, 0x00,
	} },
	{ .len = 18, .data = {
		0xfd, 0xff, 0x81, 0x58, 0x82, 0x01, 0xfd, 0x00, 0x1c, 0x00, 0xfd, 0x00,
		0x1c, 0x00, 0xfd, 0x00, 0x01, 0x00,
	} },
	{ .len = 20, .data = {
		0xfd, 0xc5, 0x81, 0x94, 0xfd, 0xca, 0xb1, 0x02, 0xfd, 0x00, 0x1c, 0x00,
		0xfd, 0x00, 0x1c, 0x00, 0xfd, 0x00, 0x01, 0x01,
	} },
	{ .len = 16, .data = {
		0xfd, 0x00, 0x01, 0x01, 0xfd, 0x00, 0x1c, 0x00, 0xfd, 0x00, 0x1c, 0x00,
		0xfd, 0x00, 0x01, 0x01,
	} },
	{ .len = 98, .data = {
		0xfd, 0xa3, 0x01, 0x09, 0x02, 0xb8, 0x03, 0x10, 0x04, 0x25, 0x05, 0x02,
		0x11, 0x05, 0x12, 0xdf, 0x13, 0x00, 0x14, 0x09, 0x15, 0x00, 0x16, 0x00,
		0x17, 0x00, 0x18, 0x00, 0x19, 0x00, 0x1a, 0x00, 0x1b, 0x00, 0x1c, 0x00,
		0x21, 0xff, 0x22, 0xff, 0x23, 0x59, 0x24, 0x31, 0x25, 0x18, 0x26, 0x08,
		0x27, 0xe0, 0x28, 0x00, 0x29, 0x68, 0x2a, 0xf2, 0x2b, 0xa1, 0x2c, 0x55,
		0x2d, 0x86, 0x31, 0xc3, 0x32, 0x08, 0x33, 0x20, 0x34, 0x40, 0x35, 0xff,
		0x36, 0x00, 0x37, 0xc0, 0x38, 0x30, 0x39, 0x00, 0x3a, 0xff, 0x3b, 0x00,
		0x3c, 0xff, 0xfd, 0x00, 0x1c, 0x00, 0xfd, 0x00, 0x1c, 0x00, 0xfd, 0x00,
		0x01, 0x01,
	} },
};

static void sio_update(struct cxd90014_display *d, u32 reg, u32 set)
{
	writel(readl(d->sio + reg) | set, d->sio + reg);
}

static void sio_setup(struct cxd90014_display *d)
{
	static const struct { u8 reg; u32 value; } setup[] = {
		{ 0x4c, 0x00000000 },
		{ 0x00, 0x1c000000 },
		{ 0x04, 0x01000000 },
		{ 0x08, 0x00000000 },
		{ 0x0c, 0xff000000 },
		{ 0x14, 0x13000000 },
		{ 0x18, 0x00000000 },
		{ 0x1c, 0x00000000 },
		{ 0x20, 0x00000000 },
		{ 0x24, 0x01000000 },
		{ 0x28, 0x05000000 },
		{ 0x2c, 0x00000000 },
		{ 0x30, 0x01000000 },
		{ 0x34, 0x0f000000 },
		{ 0x38, 0x00000000 },
		{ 0x3c, 0x01000000 },
		{ 0x44, 0x5f000000 },
		{ 0x48, 0x00000000 },
	};

	sio_update(d, SIO_CTRL, BIT(31));
	sio_update(d, SIO_CTRL, BIT(30));
	for (int i = 0; i < ARRAY_SIZE(setup); i++)
		writel(setup[i].value, d->sio + setup[i].reg);
}

static int sio_send(struct cxd90014_display *d, const u8 *data, unsigned int len)
{
	u32 v;
	int ret;

	writel(BIT(24), d->sio + SIO_SELECT);
	writel(0, d->sio + 0x08);
	for (unsigned int i = 0; i < len; i += 4) {
		v = data[i] | data[i + 1] << 8;
		if (i + 2 < len)
			v |= data[i + 2] << 16 | data[i + 3] << 24;
		writel(v, d->sio + SIO_DATA + i);
	}
	sio_update(d, SIO_CTRL, BIT(31));
	sio_update(d, SIO_CTRL, BIT(30));
	writel(0x21000000, d->sio + 0x04);
	writel(0x01000000, d->sio + 0x0c);
	writel((len / 2 - 1) << 24, d->sio + SIO_COUNT);
	sio_update(d, SIO_CTRL, SIO_START);
	ret = readl_poll_timeout(d->sio + SIO_CTRL, v, !(v & (SIO_START | SIO_BUSY)), 100, 50000);
	writel(0, d->sio + SIO_SELECT);
	return ret;
}

static void panel_wake(struct cxd90014_display *d)
{
	sio_setup(d);
	for (int i = 0; i < ARRAY_SIZE(panel_start); i++) {
		if (sio_send(d, panel_start[i].data, panel_start[i].len))
			drm_err(&d->drm, "panel command %d timed out\n", i);
		msleep(40);	/* two frames, as Sony's software leaves */
	}
}

/* Once a frame, 50 times a second. */
static irqreturn_t cxd90014_display_irq(int irq, void *data)
{
	struct cxd90014_display *d = data;

	writel(READ_ONCE(d->shown_addr), d->reader + READER_ADDR);
	writel(READER_ON, d->reader + READER_CTRL);
	drm_crtc_handle_vblank(&d->crtc);
	return IRQ_HANDLED;
}

/*
 * A pixel of the screen has 4 bits for each colour. This adds a different part of a step at every place before the rest is
 * cut off, so that a smooth area does not get stripes.
 */
static const u8 dither[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };

/* The mean of each of the four bytes, rounded down */
static __always_inline u32 mean(u32 a, u32 b)
{
	asm("uhadd8	%0, %1, %2" : "=r" (a) : "r" (a), "r" (b));
	return a;
}

/* Red, green, blue and opacity, 4 bits each, in the lower half. The upper half is not clean. */
static __always_inline u32 screen_pixel(u32 p, u32 add, bool red_first)
{
	p += add - ((p & 0xf0f0f0) >> 4);
	p &= 0xf0f0f0;
	if (red_first)
		return p << 8 | p >> 4 | p >> 16;
	return (p >> 8 & 0xf000) | (p >> 4 & 0x0f00) | (p & 0x00f0);
}

/* One line of the screen: line a, or the mean of the lines a and b. x1 and x2 are multiples of 4. */
static __always_inline void copy_line(struct cxd90014_display *d, unsigned int y, const u32 *a, const u32 *b, int x1,
				      int x2, bool red_first)
{
	u32 *to = (u32 *)(d->picture + y * WIDTH + x1);
	const u8 *add = dither[y & 3];
	const u32 add0 = add[0] * 0x010101, add1 = add[1] * 0x010101, add2 = add[2] * 0x010101, add3 = add[3] * 0x010101;

	for (int x = x1; x < x2; x += 4, to += 2) {
		u32 p = a[x], q = a[x + 1], r = a[x + 2], s = a[x + 3];

		prefetch(a + x + 32);
		if (b) {
			prefetch(b + x + 32);
			p = mean(p, b[x]);
			q = mean(q, b[x + 1]);
			r = mean(r, b[x + 2]);
			s = mean(s, b[x + 3]);
		}
		p = screen_pixel(p, add0, red_first);
		q = screen_pixel(q, add1, red_first);
		r = screen_pixel(r, add2, red_first);
		s = screen_pixel(s, add3, red_first);
		to[0] = (p & 0xffff) | q << 16 | 0x000f000f;
		to[1] = (r & 0xffff) | s << 16 | 0x000f000f;
	}
}

static __always_inline void copy_lines(struct cxd90014_display *d, const void *from, unsigned int pitch, bool square,
				       const struct drm_rect *r, bool red_first)
{
	int x1 = round_down(r->x1, 4), x2 = round_up(r->x2, 4);

	if (!square) {
		for (int y = r->y1; y < r->y2; y++)
			copy_line(d, y, from + y * pitch, NULL, x1, x2, red_first);
		return;
	}
	/* three lines become four */
	for (int k = r->y1 / 3; k < DIV_ROUND_UP(r->y2, 3); k++) {
		const void *a = from + 3 * k * pitch, *b = a + pitch, *c = b + pitch;

		copy_line(d, 4 * k, a, NULL, x1, x2, red_first);
		copy_line(d, 4 * k + 1, a, b, x1, x2, red_first);
		copy_line(d, 4 * k + 2, b, c, x1, x2, red_first);
		copy_line(d, 4 * k + 3, c, NULL, x1, x2, red_first);
	}
}

static void copy_rect(struct cxd90014_display *d, const struct iosys_map *src, const struct drm_framebuffer *fb,
		      const struct drm_rect *r)
{
	bool square = fb->height == SQUARE_HEIGHT;

	if (fb->format->format == DRM_FORMAT_XBGR8888)
		copy_lines(d, src->vaddr, fb->pitches[0], square, r, true);
	else
		copy_lines(d, src->vaddr, fb->pitches[0], square, r, false);
}

/* Where a picture in the format of the screen lies, or 0 if the reader cannot get it there */
static u32 direct_addr(const struct drm_framebuffer *fb)
{
	const struct drm_gem_object *obj = fb->obj[0];
	const struct sg_table *sgt = to_drm_gem_shmem_obj(obj)->sgt;

	if (!drm_gem_is_imported(obj) || !sgt || sgt->nents != 1 || fb->height != HEIGHT || fb->pitches[0] != PITCH ||
	    !IS_ALIGNED(fb->offsets[0], 64) || sg_dma_len(sgt->sgl) < fb->offsets[0] + PITCH * HEIGHT)
		return 0;
	return sg_dma_address(sgt->sgl) + fb->offsets[0];
}

static int plane_check(struct drm_plane *plane, struct drm_atomic_commit *state)
{
	struct cxd90014_display *d = to_display(plane->dev);
	const struct drm_plane_state *new = drm_atomic_get_new_plane_state(state, plane);

	if (new->fb && new->fb->format->format == DRM_FORMAT_RGBA4444 && !direct_addr(new->fb))
		return -EINVAL;
	return drm_atomic_helper_check_plane_state(drm_atomic_get_new_plane_state(state, plane),
						   drm_atomic_get_new_crtc_state(state, &d->crtc),
						   DRM_PLANE_NO_SCALING, DRM_PLANE_NO_SCALING, false, false);
}

static void plane_update(struct drm_plane *plane, struct drm_atomic_commit *state)
{
	struct cxd90014_display *d = to_display(plane->dev);
	struct drm_plane_state *new = drm_atomic_get_new_plane_state(state, plane);
	struct drm_plane_state *old = drm_atomic_get_old_plane_state(state, plane);
	struct drm_atomic_helper_damage_iter iter;
	struct drm_rect damage;

	if (!new->fb)
		return;
	if (new->fb->format->format == DRM_FORMAT_RGBA4444) {
		WRITE_ONCE(d->shown_addr, direct_addr(new->fb));
		return;
	}
	if (drm_gem_fb_begin_cpu_access(new->fb, DMA_FROM_DEVICE))
		return;
	drm_atomic_helper_damage_iter_init(&iter, old, new);
	drm_atomic_for_each_plane_damage(&iter, &damage)
		copy_rect(d, to_drm_shadow_plane_state(new)->data, new->fb, &damage);
	drm_gem_fb_end_cpu_access(new->fb, DMA_FROM_DEVICE);
	WRITE_ONCE(d->shown_addr, d->picture_addr);
}

static const struct drm_plane_helper_funcs plane_helper_funcs = {
	DRM_GEM_SHADOW_PLANE_HELPER_FUNCS,
	.atomic_check = plane_check,
	.atomic_update = plane_update,
};

static const struct drm_plane_funcs plane_funcs = {
	DRM_GEM_SHADOW_PLANE_FUNCS,
	.update_plane = drm_atomic_helper_update_plane,
	.disable_plane = drm_atomic_helper_disable_plane,
	.destroy = drm_plane_cleanup,
};

static void crtc_enable(struct drm_crtc *crtc, struct drm_atomic_commit *state)
{
	struct cxd90014_display *d = to_display(crtc->dev);

	panel_wake(d);
	drm_crtc_vblank_on(crtc);
	enable_irq(d->irq);
}

/* Once the reader stops, the screen repeats the last line it was given, so make that a black one. */
static void crtc_disable(struct drm_crtc *crtc, struct drm_atomic_commit *state)
{
	struct cxd90014_display *d = to_display(crtc->dev);

	memset(d->picture, 0, PITCH * HEIGHT);
	WRITE_ONCE(d->shown_addr, d->picture_addr);
	msleep(40);
	disable_irq(d->irq);
	drm_crtc_vblank_off(crtc);
}

static enum drm_mode_status crtc_mode_valid(struct drm_crtc *crtc, const struct drm_display_mode *mode)
{
	return mode->hdisplay == WIDTH && (mode->vdisplay == HEIGHT || mode->vdisplay == SQUARE_HEIGHT) ? MODE_OK : MODE_BAD;
}

static const struct drm_crtc_helper_funcs crtc_helper_funcs = {
	.mode_valid = crtc_mode_valid,
	.atomic_check = drm_crtc_helper_atomic_check,
	.atomic_flush = drm_crtc_vblank_atomic_flush,
	.atomic_enable = crtc_enable,
	.atomic_disable = crtc_disable,
};

/* The frame interrupt runs whenever the screen is on, because the reader needs it. */
static int crtc_enable_vblank(struct drm_crtc *crtc)
{
	return 0;
}

static void crtc_disable_vblank(struct drm_crtc *crtc)
{
}

static const struct drm_crtc_funcs crtc_funcs = {
	.atomic_create_state = drm_atomic_helper_crtc_create_state,
	.set_config = drm_atomic_helper_set_config,
	.page_flip = drm_atomic_helper_page_flip,
	.atomic_duplicate_state = drm_atomic_helper_crtc_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_crtc_destroy_state,
	.enable_vblank = crtc_enable_vblank,
	.disable_vblank = crtc_disable_vblank,
};

/*
 * 3 inch 16:9 panel, so its pixels are wider than they are high. The second mode has square ones, and the driver stretches
 * it. The timing is a plausible one for 50 Hz, not measured.
 */
static const struct drm_display_mode panel_modes[] = {
	{
		DRM_MODE("640x480", DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED, 20000,
			 640, 656, 752, 800, 0, 480, 483, 487, 500, 0, 0),
		.width_mm = 66,
		.height_mm = 37,
	}, {
		DRM_MODE("640x360", DRM_MODE_TYPE_DRIVER, 20000,
			 640, 656, 752, 800, 0, 360, 363, 367, 500, 0, 0),
		.width_mm = 66,
		.height_mm = 37,
	},
};

static int connector_get_modes(struct drm_connector *connector)
{
	struct drm_display_mode *square = drm_mode_duplicate(connector->dev, &panel_modes[1]);

	if (square)
		drm_mode_probed_add(connector, square);
	return !!square + drm_connector_helper_get_modes_fixed(connector, &panel_modes[0]);
}

static const struct drm_connector_helper_funcs connector_helper_funcs = {
	.get_modes = connector_get_modes,
};

static const struct drm_connector_funcs connector_funcs = {
	.reset = drm_atomic_helper_connector_reset,
	.fill_modes = drm_helper_probe_single_connector_modes,
	.atomic_duplicate_state = drm_atomic_helper_connector_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_connector_destroy_state,
};

static const struct drm_mode_config_funcs mode_config_funcs = {
	.fb_create = drm_gem_fb_create_with_dirty,
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};

DEFINE_DRM_GEM_FOPS(cxd90014_display_fops);

static const struct drm_driver cxd90014_drm_driver = {
	.dumb_create = drm_gem_shmem_dumb_create,
	.gem_prime_import_sg_table = drm_gem_shmem_prime_import_sg_table,	/* with addresses, for direct_addr() */
	DRM_FBDEV_SHMEM_DRIVER_OPS,
	.name = "cxd90014",
	.desc = "Sony CXD90014 camera screen",
	.major = 1,
	.driver_features = DRIVER_ATOMIC | DRIVER_GEM | DRIVER_MODESET,
	.fops = &cxd90014_display_fops,
};

static int cxd90014_display_probe(struct platform_device *pdev)
{
	static const u32 formats[] = { DRM_FORMAT_XRGB8888, DRM_FORMAT_XBGR8888, DRM_FORMAT_RGBA4444 };
	struct device *dev = &pdev->dev;
	struct cxd90014_display *d;
	struct clk_bulk_data *clks;
	struct drm_device *drm;
	struct resource *res;
	int ret;

	d = devm_drm_dev_alloc(dev, &cxd90014_drm_driver, struct cxd90014_display, drm);
	if (IS_ERR(d))
		return PTR_ERR(d);
	drm = &d->drm;
	platform_set_drvdata(pdev, d);

	d->reader = devm_platform_ioremap_resource_byname(pdev, "reader");
	if (IS_ERR(d->reader))
		return PTR_ERR(d->reader);
	d->sio = devm_platform_ioremap_resource_byname(pdev, "panel");
	if (IS_ERR(d->sio))
		return PTR_ERR(d->sio);
	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, "picture");
	if (!res || resource_size(res) < PITCH * HEIGHT)
		return dev_err_probe(dev, -EINVAL, "no memory for the picture\n");
	d->picture = devm_memremap(dev, res->start, resource_size(res), MEMREMAP_WC);
	if (IS_ERR(d->picture))
		return PTR_ERR(d->picture);
	d->picture_addr = d->shown_addr = res->start;

	ret = devm_clk_bulk_get_all_enabled(dev, &clks);
	if (ret < 0)
		return dev_err_probe(dev, ret, "clocks\n");
	d->irq = platform_get_irq(pdev, 0);
	if (d->irq < 0)
		return d->irq;

	ret = drmm_mode_config_init(drm);
	if (ret)
		return ret;
	drm->mode_config.min_width = drm->mode_config.max_width = WIDTH;
	drm->mode_config.min_height = SQUARE_HEIGHT;
	drm->mode_config.max_height = HEIGHT;
	drm->mode_config.preferred_depth = 24;
	drm->mode_config.funcs = &mode_config_funcs;

	ret = drm_universal_plane_init(drm, &d->plane, 1, &plane_funcs, formats, ARRAY_SIZE(formats), NULL,
				       DRM_PLANE_TYPE_PRIMARY, NULL);
	if (ret)
		return ret;
	drm_plane_helper_add(&d->plane, &plane_helper_funcs);
	drm_plane_enable_fb_damage_clips(&d->plane);
	ret = drmm_crtc_init_with_planes(drm, &d->crtc, &d->plane, NULL, &crtc_funcs, NULL);
	if (ret)
		return ret;
	drm_crtc_helper_add(&d->crtc, &crtc_helper_funcs);
	d->encoder.possible_crtcs = drm_crtc_mask(&d->crtc);
	ret = drmm_encoder_init(drm, &d->encoder, NULL, DRM_MODE_ENCODER_NONE, NULL);
	if (ret)
		return ret;
	ret = drmm_connector_init(drm, &d->connector, &connector_funcs, DRM_MODE_CONNECTOR_SPI, NULL);
	if (ret)
		return ret;
	drm_connector_helper_add(&d->connector, &connector_helper_funcs);
	ret = drm_connector_attach_encoder(&d->connector, &d->encoder);
	if (ret)
		return ret;
	ret = drm_vblank_init(drm, 1);
	if (ret)
		return ret;
	drm_mode_config_reset(drm);

	ret = devm_request_irq(dev, d->irq, cxd90014_display_irq, IRQF_NO_AUTOEN, "cxd90014-display", d);
	if (ret)
		return ret;
	ret = drm_dev_register(drm, 0);
	if (ret)
		return ret;
	drm_client_setup(drm, NULL);
	return 0;
}

static void cxd90014_display_remove(struct platform_device *pdev)
{
	struct cxd90014_display *d = platform_get_drvdata(pdev);

	drm_dev_unregister(&d->drm);
	drm_atomic_helper_shutdown(&d->drm);
}

static void cxd90014_display_shutdown(struct platform_device *pdev)
{
	struct cxd90014_display *d = platform_get_drvdata(pdev);

	drm_atomic_helper_shutdown(&d->drm);
}

static const struct of_device_id cxd90014_display_of_match[] = {
	{ .compatible = "sony,cxd90014-display" },
	{ }
};
MODULE_DEVICE_TABLE(of, cxd90014_display_of_match);

static struct platform_driver cxd90014_display_driver = {
	.probe = cxd90014_display_probe,
	.remove = cxd90014_display_remove,
	.shutdown = cxd90014_display_shutdown,
	.driver = {
		.name = "cxd90014-display",
		.of_match_table = cxd90014_display_of_match,
	},
};
module_platform_driver(cxd90014_display_driver);

MODULE_DESCRIPTION("Screen of Sony CXD90014 cameras");
MODULE_LICENSE("GPL");
