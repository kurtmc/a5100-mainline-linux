/*
 * Puts the windows together with the graphics chip, by OpenGL ES. The result has the format of the camera's screen (640x480, 4 bits for each colour), and the display driver shows it from
 * where it is. The screen's pixels are not square: Android has 360 lines, and the chip stretches them to 480 while it draws. Nothing here waits for the chip. The display driver gets the
 * picture with a fence, and so does whoever draws into a window next.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include "../drivers/sugilite/sugilite_drm.h"
#include "screen.h"

#define W 640
#define H 480
#define TARGETS 3
#define PICTURES 48	/* windows' buffers that are kept ready */

enum { OPAQUE, BLENDED, FADED, COLOUR, VIDEO, PROGRAMS };

static struct {
	int card, direct;		/* direct: the display driver shows the chip's memory */
	int width, height;
	uint32_t plane, fb_property, fence_property;
	EGLDisplay display;
	EGLContext context;
	GLuint program[PROGRAMS];
	GLint value[PROGRAMS];		/* the opacity or the colour, in a video what makes RGB of its numbers */
	GLint green;
	struct target { uint32_t fb; GLuint frame; const uint16_t *at; struct region stale; } targets[TARGETS];
	int front, next;		/* on the screen, and given to the display driver but not shown yet. Or -1 */
	int drawn;
	struct picture { ino_t file; EGLImageKHR image; GLuint texture; unsigned int used; } pictures[PICTURES];
	struct { GLuint texture[3]; int stride, height; const struct buffer *from; unsigned int used; } video;	/* Y, U and V of the last picture of a video. A second video on the same screen takes them, too */
	unsigned int count;
	int done, done_before;		/* fences of the last two pictures */
	PFNEGLCREATEIMAGEKHRPROC create_image;
	PFNEGLDESTROYIMAGEKHRPROC destroy_image;
	PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_texture;
	PFNGLDISCARDFRAMEBUFFEREXTPROC discard;
	PFNEGLCREATESYNCKHRPROC create_sync;
	PFNEGLDESTROYSYNCKHRPROC destroy_sync;
	PFNEGLWAITSYNCKHRPROC wait_sync;
	PFNEGLDUPNATIVEFENCEFDANDROIDPROC sync_file;
} c = { .front = -1, .next = -1, .done = -1, .done_before = -1 };

static int failed(const char *what) { SAY("the graphics chip does not draw the screen: %s (%s, EGL %x, GL %x)", what, strerror(errno), eglGetError(), c.context ? glGetError() : 0); return -1; }

/* --- Pictures --- */

static uint32_t name_of(int format)
{
	switch (format) {
	case HAL_PIXEL_FORMAT_RGBA_8888: case HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED: return DRM_FORMAT_ABGR8888;
	case HAL_PIXEL_FORMAT_RGBX_8888: return DRM_FORMAT_XBGR8888;
	case HAL_PIXEL_FORMAT_BGRA_8888: return DRM_FORMAT_ARGB8888;
	case HAL_PIXEL_FORMAT_RGB_565: return DRM_FORMAT_RGB565;
	}
	return 0;
}

static EGLImageKHR image_of(int fd, int width, int height, uint32_t format, int pitch)
{
	const EGLint what[] = { EGL_WIDTH, width, EGL_HEIGHT, height, EGL_LINUX_DRM_FOURCC_EXT, format, EGL_DMA_BUF_PLANE0_FD_EXT, fd, EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0, EGL_DMA_BUF_PLANE0_PITCH_EXT, pitch, EGL_NONE };

	return c.create_image(c.display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, what);
}

static GLuint texture_of(EGLImageKHR image)
{
	GLuint t;

	glGenTextures(1, &t);
	glBindTexture(GL_TEXTURE_2D, t);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	c.image_texture(GL_TEXTURE_2D, image);
	return t;
}

static void forget(struct picture *p)
{
	glDeleteTextures(1, &p->texture);
	c.destroy_image(c.display, p->image);
	memset(p, 0, sizeof(*p));
}

/* Binds the texture of a window's buffer. Handles come and go at the same address, but the number of the file is only used once. */
static int bind(const struct buffer *b)
{
	struct picture *p, *oldest = c.pictures;
	struct stat s;

	if (fstat(b->fd, &s))
		return -1;
	for (p = c.pictures; p < c.pictures + PICTURES; p++) {
		if (p->image && p->file == s.st_ino) {
			p->used = c.count;
			glBindTexture(GL_TEXTURE_2D, p->texture);
			return 0;
		}
		if (p->used < oldest->used) oldest = p;
	}
	if (oldest->image) forget(oldest);
	oldest->image = image_of(b->fd, b->width, b->height, name_of(b->format), b->stride * (b->format == HAL_PIXEL_FORMAT_RGB_565 ? 2 : 4));
	if (!oldest->image)
		return failed("a window's picture");
	oldest->texture = texture_of(oldest->image);
	oldest->file = s.st_ino;
	oldest->used = c.count;
	return 0;
}

/* A picture that was not drawn for a while may belong to a window that is gone, and keeps its memory. To get it ready again is not much work. */
static void tidy(void)
{
	for (struct picture *p = c.pictures; p < c.pictures + PICTURES; p++)
		if (p->image && c.count - p->used > 12) forget(p);
}

/* --- Drawing --- */

static int is_video(const struct buffer *b) { return b->format == HAL_PIXEL_FORMAT_YV12 || b->format == HAL_PIXEL_FORMAT_YCbCr_420_888; }

int compose_can(const struct layer *l)
{
	static int last;

	if (usable(l->buffer) && is_video(l->buffer) && l->alpha >= 1)
		return 1;
	if (usable(l->buffer) && (!l->buffer->chip || !name_of(l->buffer->format)) && l->buffer->format != last)
		SAY("SurfaceFlinger has to draw pictures of the format %x", last = l->buffer->format);
	return usable(l->buffer) && l->buffer->chip && name_of(l->buffer->format) && (l->blend == HWC2_BLEND_MODE_PREMULTIPLIED || l->blend == HWC2_BLEND_MODE_NONE);
}

static int solid(const struct layer *l)
{
	if (l->type == HWC2_COMPOSITION_DEVICE && is_video(l->buffer))
		return 1;
	return l->type == HWC2_COMPOSITION_SOLID_COLOR ? l->color >> 24 == 255 : l->type == HWC2_COMPOSITION_DEVICE && l->alpha >= 1 && (l->blend == HWC2_BLEND_MODE_NONE || l->buffer->format == HAL_PIXEL_FORMAT_RGBX_8888 || l->buffer->format == HAL_PIXEL_FORMAT_RGB_565);
}

/* The lines of the screen that a part of Android's touches. One more on each side, because lines are mixed. */
static struct rect on_screen(struct rect r)
{
	r.x1 = r.x1 * W / c.width; r.x2 = (r.x2 * W + c.width - 1) / c.width;
	r.y1 = r.y1 * H / c.height - 1; r.y2 = (r.y2 * H + c.height - 1) / c.height + 1;
	return both(r, (struct rect){ 0, 0, W, H });
}

static void quad(struct rect f, hwc_frect_t crop, int transform, int width, int height)
{
	float v[4][4];

	for (int i = 0; i < 4; i++) {
		float x = i & 1, y = i >> 1, a = transform & HAL_TRANSFORM_ROT_90 ? y : x, b = transform & HAL_TRANSFORM_ROT_90 ? 1 - x : y;

		if (transform & HAL_TRANSFORM_FLIP_H) a = 1 - a;
		if (transform & HAL_TRANSFORM_FLIP_V) b = 1 - b;
		v[i][0] = 2.f * (x ? f.x2 : f.x1) / c.width - 1;
		v[i][1] = 2.f * (y ? f.y2 : f.y1) / c.height - 1;	/* the first line of the memory is the lowest one of OpenGL and the highest one of the screen */
		v[i][2] = (crop.left + a * (crop.right - crop.left)) / width;
		v[i][3] = (crop.top + b * (crop.bottom - crop.top)) / height;
	}
	glVertexAttribPointer(0, 4, GL_FLOAT, 0, 0, v);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void use(int program, int blend)
{
	glUseProgram(c.program[program]);
	if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
}

static void wait_for(int *fence)	/* the chip does, not this program */
{
	const EGLint what[] = { EGL_SYNC_NATIVE_FENCE_FD_ANDROID, *fence, EGL_NONE };
	EGLSyncKHR s;

	if (*fence < 0)
		return;
	s = c.create_sync(c.display, EGL_SYNC_NATIVE_FENCE_ANDROID, what);
	if (s) {
		c.wait_sync(c.display, s, 0);
		c.destroy_sync(c.display, s);
	} else {
		poll(&(struct pollfd){ .fd = *fence, .events = POLLIN }, 1, 1000);
		close(*fence);
	}
	*fence = -1;
}

/*
 * The chip cannot read YUV, and a video decoder writes it into memory that the chip does not know. So the three planes are copied into textures of their own, with one number for each point, and the
 * program for the points of the screen makes RGB of them. The whole stride is copied, because OpenGL ES 2 has no other way to leave out the end of each line.
 */
static void bind_video(const struct buffer *b)
{
	int new = c.video.stride != b->stride || c.video.height != b->height, there = c.video.from == b && c.video.used == c.count, w = b->stride / 2, h = (b->height + 1) / 2;	/* there: another part of the screen has needed it */
	const uint8_t *y = (const uint8_t *)b->at, *second = y + b->stride * b->height, *third = second + w * h;
	const uint8_t *from[3] = { y, b->format == HAL_PIXEL_FORMAT_YV12 ? third : second, b->format == HAL_PIXEL_FORMAT_YV12 ? second : third };

	if (!c.video.texture[0]) glGenTextures(3, c.video.texture);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	for (int i = 0; i < 3; i++) {
		glActiveTexture(GL_TEXTURE0 + i);
		glBindTexture(GL_TEXTURE_2D, c.video.texture[i]);
		if (new) {
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, i ? w : b->stride, i ? h : b->height, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, from[i]);
		} else if (!there) {
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, i ? w : b->stride, i ? h : b->height, GL_LUMINANCE, GL_UNSIGNED_BYTE, from[i]);
		}
	}
	glActiveTexture(GL_TEXTURE0);
	c.video.stride = b->stride;
	c.video.height = b->height;
	c.video.from = b;
	c.video.used = c.count;
}

/* What makes RGB of Y, U and V: the lowest Y and how much Y counts, how much V counts in red and U in blue, and both in green. A video that says nothing has 16 to 235 and BT.601. */
static void video_colours(int dataspace)
{
	int full = (dataspace >> 27 & 7) == 1, hd = (dataspace >> 16 & 63) == 1 || (dataspace & 0xffff) == 0x104;	/* the last one is how old programs say BT.709 */
	float colour = full ? 1 : 255 / 224.f;

	glUniform4f(c.value[VIDEO], full ? 0 : 16 / 255.f, full ? 1 : 255 / 219.f, (hd ? 1.5748f : 1.402f) * colour, (hd ? 1.8556f : 1.772f) * colour);
	glUniform2f(c.green, (hd ? .1873f : .3441f) * colour, (hd ? .4681f : .7141f) * colour);
}

static int draw(struct layer **order, int count, const struct buffer *target, struct rect d)
{
	struct rect r = on_screen(d);
	int first = count, client = 0;

	glScissor(r.x1, r.y1, r.x2 - r.x1, r.y2 - r.y1);
	while (first > 0) {	/* what is below a window that covers all is not seen */
		const struct rect f = order[--first]->frame;

		if (solid(order[first]) && f.x1 <= most(d.x1 - 1, 0) && f.y1 <= most(d.y1 - 1, 0) && f.x2 >= least(d.x2 + 1, c.width) && f.y2 >= least(d.y2 + 1, c.height)) goto covered;
	}
	glClear(GL_COLOR_BUFFER_BIT);
covered:
	for (int i = first; i < count; i++) {
		const struct layer *l = order[i];
		int program;

		if (l->type == HWC2_COMPOSITION_CLIENT) {
			if (client++ || !usable(target)) continue;
			if (bind(target)) return -1;
			use(BLENDED, 1);
			quad((struct rect){ 0, 0, c.width, c.height }, (hwc_frect_t){ 0, 0, c.width, c.height }, 0, target->width, target->height);
			continue;
		}
		if (empty(both(l->frame, d)))
			continue;
		if (l->type == HWC2_COMPOSITION_SOLID_COLOR) {
			const uint32_t p = l->color;

			if (!p) continue;
			use(COLOUR, p >> 24 != 255);
			glUniform4f(c.value[COLOUR], (p & 255) / 255.f, (p >> 8 & 255) / 255.f, (p >> 16 & 255) / 255.f, (p >> 24) / 255.f);
			quad(l->frame, (hwc_frect_t){ 0, 0, 1, 1 }, 0, 1, 1);
			continue;
		}
		if (is_video(l->buffer)) {
			hwc_frect_t crop = l->crop;

			if (crop.right > l->buffer->width - .5f) crop.right = l->buffer->width - .5f;	/* what follows in the line is not the picture */
			bind_video(l->buffer);
			use(VIDEO, 0);
			video_colours(l->dataspace);
			quad(l->frame, crop, l->transform, l->buffer->stride, l->buffer->height);
			continue;
		}
		if (bind(l->buffer)) return -1;
		program = l->alpha < 1 ? FADED : solid(l) ? OPAQUE : BLENDED;
		use(program, program != OPAQUE);
		if (program == FADED) glUniform1f(c.value[FADED], l->alpha);
		quad(l->frame, l->crop, l->transform, l->buffer->width, l->buffer->height);
	}
	return 0;
}

/* --- The display driver --- */

/* Until the last picture is on the screen. Only then the driver takes another one. */
static void shown(void)
{
	char event[256];

	if (c.next < 0)
		return;
	if (poll(&(struct pollfd){ .fd = c.card, .events = POLLIN }, 1, 200) != 1 || read(c.card, event, sizeof(event)) <= 0)
		SAY("a picture was not shown in time");
	c.front = c.next;
	c.next = -1;
}

static int show(int target, int fence)
{
	uint32_t count = 2, properties[2] = { c.fb_property, c.fence_property };
	uint64_t values[2] = { c.targets[target].fb, (int64_t)fence };
	struct drm_mode_atomic a = { .flags = DRM_MODE_PAGE_FLIP_EVENT | DRM_MODE_ATOMIC_NONBLOCK, .count_objs = 1, .objs_ptr = (uintptr_t)&c.plane, .count_props_ptr = (uintptr_t)&count,
				     .props_ptr = (uintptr_t)properties, .prop_values_ptr = (uintptr_t)values };

	shown();
	if (ioctl(c.card, DRM_IOCTL_MODE_ATOMIC, &a))
		return failed("a picture is refused");
	c.next = target;
	return 0;
}

int compose(struct layer **order, int count, const struct buffer *target, int *target_fence, const struct region *dirty)
{
	EGLSyncKHR sync;
	int t = 0, result = 0;

	for (int i = 0; i < TARGETS; i++)
		for (int k = 0; k < dirty->n; k++) add(&c.targets[i].stale, dirty->r[k]);
	while (c.direct && (t == c.front || t == c.next)) t++;
	if (!eglMakeCurrent(c.display, EGL_NO_SURFACE, EGL_NO_SURFACE, c.context))
		return failed("its state");
	c.count++;
	glBindFramebuffer(GL_FRAMEBUFFER, c.targets[t].frame);
	if (c.discard && c.targets[t].stale.n == 1 && !memcmp(c.targets[t].stale.r, &(struct rect){ 0, 0, c.width, c.height }, sizeof(struct rect)))
		c.discard(GL_FRAMEBUFFER, 1, &(GLenum){ GL_COLOR_ATTACHMENT0 });	/* all of it is drawn, so the old contents need not be fetched */
	for (int i = 0; i < count; i++) {
		if (order[i]->fence >= 0 && order[i]->type == HWC2_COMPOSITION_DEVICE && is_video(order[i]->buffer))	/* the processor reads it */
			poll(&(struct pollfd){ .fd = order[i]->fence, .events = POLLIN }, 1, 1000);
		wait_for(&order[i]->fence);
	}
	wait_for(target_fence);
	for (int k = 0; k < c.targets[t].stale.n && !result; k++) result = draw(order, count, target, c.targets[t].stale.r[k]);
	c.targets[t].stale.n = 0;
	sync = c.create_sync(c.display, EGL_SYNC_NATIVE_FENCE_ANDROID, NULL);
	glFlush();
	if (c.done_before >= 0) close(c.done_before);
	c.done_before = c.done;
	c.done = sync ? c.sync_file(c.display, sync) : -1;
	if (sync) c.destroy_sync(c.display, sync);
	if (c.count % 8 == 0) tidy();
	c.drawn = t;
	if (c.direct && !result)
		result = show(t, c.done);
	else if (!c.direct && c.done >= 0)
		poll(&(struct pollfd){ .fd = c.done, .events = POLLIN }, 1, 1000);
	eglMakeCurrent(c.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	return result;
}

int compose_done(void) { return c.done_before < 0 ? -1 : fcntl(c.done_before, F_DUPFD_CLOEXEC, 0); }
const uint16_t *compose_pixels(void) { return c.direct ? NULL : c.targets[c.drawn].at; }

/* --- Start --- */

static GLuint shader(GLenum kind, const char *text)
{
	GLuint s = glCreateShader(kind);
	GLint good = 0;

	glShaderSource(s, 1, &text, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &good);
	return good ? s : 0;
}

static int programs(void)
{
	static const char *const pixel[PROGRAMS] = {
		[OPAQUE] = "precision mediump float; varying vec2 v; uniform sampler2D s; void main() { gl_FragColor = vec4(texture2D(s, v).rgb, 1.); }",
		[BLENDED] = "precision mediump float; varying vec2 v; uniform sampler2D s; void main() { gl_FragColor = texture2D(s, v); }",
		[FADED] = "precision mediump float; varying vec2 v; uniform sampler2D s; uniform float a; void main() { gl_FragColor = texture2D(s, v) * a; }",
		[COLOUR] = "precision mediump float; uniform vec4 a; void main() { gl_FragColor = a; }",
		[VIDEO] = "precision mediump float; varying vec2 v; uniform sampler2D s, t, w; uniform vec4 a; uniform vec2 g; void main() { float y = (texture2D(s, v).r - a.x) * a.y, b = texture2D(t, v).r - .5, r = texture2D(w, v).r - .5;"
			  "gl_FragColor = vec4(y + a.z * r, y - g.x * b - g.y * r, y + a.w * b, 1.); }",
	};
	GLuint corner = shader(GL_VERTEX_SHADER, "attribute vec4 p; varying vec2 v; void main() { gl_Position = vec4(p.xy, 0., 1.); v = p.zw; }");

	for (int i = 0; i < PROGRAMS; i++) {
		GLuint p = c.program[i] = glCreateProgram(), s = shader(GL_FRAGMENT_SHADER, pixel[i]);
		GLint good = 0;

		if (!corner || !s)
			return -1;
		glAttachShader(p, corner); glAttachShader(p, s);
		glBindAttribLocation(p, 0, "p");
		glLinkProgram(p);
		glGetProgramiv(p, GL_LINK_STATUS, &good);
		if (!good)
			return -1;
		c.value[i] = glGetUniformLocation(p, "a");
		if (i == VIDEO) {
			glUseProgram(p);
			c.green = glGetUniformLocation(p, "g");
			glUniform1i(glGetUniformLocation(p, "s"), 0); glUniform1i(glGetUniformLocation(p, "t"), 1); glUniform1i(glGetUniformLocation(p, "w"), 2);
		}
	}
	return 0;
}

/* The numbers of a plane that can show something on the first screen, and of its properties */
static int find_plane(void)
{
	struct drm_set_client_cap atomic = { DRM_CLIENT_CAP_ATOMIC, 1 };
	uint32_t planes[4], names[32];
	uint64_t values[32];
	struct drm_mode_get_plane_res r = { .plane_id_ptr = (uintptr_t)planes, .count_planes = 4 };
	struct drm_mode_obj_get_properties o = { .props_ptr = (uintptr_t)names, .prop_values_ptr = (uintptr_t)values, .count_props = 32, .obj_type = DRM_MODE_OBJECT_PLANE };

	if (ioctl(c.card, DRM_IOCTL_SET_CLIENT_CAP, &atomic) || ioctl(c.card, DRM_IOCTL_MODE_GETPLANERESOURCES, &r) || !r.count_planes)
		return -1;
	c.plane = o.obj_id = planes[0];
	if (ioctl(c.card, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &o))
		return -1;
	for (uint32_t i = 0; i < o.count_props && i < 32; i++) {
		struct drm_mode_get_property p = { .prop_id = names[i] };

		if (ioctl(c.card, DRM_IOCTL_MODE_GETPROPERTY, &p)) continue;
		if (!strcmp(p.name, "FB_ID")) c.fb_property = p.prop_id;
		if (!strcmp(p.name, "IN_FENCE_FD")) c.fence_property = p.prop_id;
	}
	return c.fb_property && c.fence_property ? 0 : -1;
}

static int find_chip(void)
{
	for (int i = 0; i < 4; i++) {
		char name[16] = "", path[] = "/dev/dri/renderD128";
		struct drm_version v = { .name = name, .name_len = sizeof(name) - 1 };
		int fd;

		path[sizeof(path) - 2] += i;
		fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd >= 0 && !ioctl(fd, DRM_IOCTL_VERSION, &v) && !strcmp(name, "sugilite"))
			return fd;
		if (fd >= 0) close(fd);
	}
	return -1;
}

static int make_target(int chip, struct target *t)
{
	struct drm_sugilite_gem_new a = { .size = W * H * 2 };
	struct drm_prime_handle p = { .flags = DRM_CLOEXEC | DRM_RDWR, .fd = -1 };
	struct drm_mode_fb_cmd2 f = { .width = W, .height = H, .pixel_format = DRM_FORMAT_RGBA4444, .pitches = { W * 2 } };
	EGLImageKHR image;
	int fd;

	if (ioctl(chip, DRM_IOCTL_SUGILITE_GEM_NEW, &a))
		return -1;
	p.handle = a.handle;
	if (ioctl(chip, DRM_IOCTL_PRIME_HANDLE_TO_FD, &p))
		return -1;
	fd = p.fd;
	t->at = mmap(NULL, a.size, PROT_READ, MAP_SHARED, chip, a.offset);
	if (c.direct) {
		if (!ioctl(c.card, DRM_IOCTL_PRIME_FD_TO_HANDLE, &p)) f.handles[0] = p.handle;
		if (!f.handles[0] || ioctl(c.card, DRM_IOCTL_MODE_ADDFB2, &f)) c.direct = 0;	/* the emulator */
		t->fb = f.fb_id;
	}
	image = image_of(fd, W, H, DRM_FORMAT_RGBA4444, W * 2);
	close(fd);
	if (!image || t->at == MAP_FAILED)
		return -1;
	glGenFramebuffers(1, &t->frame);
	glBindFramebuffer(GL_FRAMEBUFFER, t->frame);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture_of(image), 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		return -1;
	glClear(GL_COLOR_BUFFER_BIT);
	return 0;
}

int compose_open(int card, uint32_t crtc, uint32_t connector, const struct drm_mode_modeinfo *mode, int width, int height)
{
	static const EGLint wanted[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE }, version[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	struct drm_mode_crtc set = { .set_connectors_ptr = (uintptr_t)&connector, .count_connectors = 1, .crtc_id = crtc, .mode_valid = 1 };
	EGLConfig config;
	EGLint n = 0;
	int chip = find_chip();

	if (chip < 0)
		return -1;
	c.card = card; c.width = width; c.height = height;
	c.direct = mode && !find_plane();
	c.display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	if (!eglInitialize(c.display, NULL, NULL) || !eglChooseConfig(c.display, wanted, &config, 1, &n) || !n)
		return failed("no display");
	c.context = eglCreateContext(c.display, config, EGL_NO_CONTEXT, version);
	if (!c.context || !eglMakeCurrent(c.display, EGL_NO_SURFACE, EGL_NO_SURFACE, c.context))
		return failed("no state");
#define GET(what, name) (*(void **)&c.what = (void *)eglGetProcAddress(name))
	if (!GET(create_image, "eglCreateImageKHR") || !GET(destroy_image, "eglDestroyImageKHR") || !GET(image_texture, "glEGLImageTargetTexture2DOES") || !GET(create_sync, "eglCreateSyncKHR") ||
	    !GET(destroy_sync, "eglDestroySyncKHR") || !GET(wait_sync, "eglWaitSyncKHR") || !GET(sync_file, "eglDupNativeFenceFDANDROID"))
		return failed("functions are missing");
	GET(discard, "glDiscardFramebufferEXT");
	if (programs())
		return failed("programs");
	glClearColor(0, 0, 0, 1);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	glEnableVertexAttribArray(0);
	glViewport(0, 0, W, H);
	for (int i = 0; i < TARGETS; i++)
		if (make_target(chip, &c.targets[i]))
			return failed("memory for the screen");
	close(chip);
	glFinish();
	glEnable(GL_SCISSOR_TEST);
	if (c.direct) {
		set.mode = *mode;
		set.fb_id = c.targets[0].fb;
		if (ioctl(card, DRM_IOCTL_MODE_SETCRTC, &set))
			return failed("the display driver does not want its pictures");
		c.front = 0;
	}
	eglMakeCurrent(c.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	SAY("the graphics chip draws the screen%s, %s", c.direct ? "" : ", and the processor copies it", (const char *)eglQueryString(c.display, EGL_VERSION));
	return 0;
}
