/*
 * Shared pictures between two programs, as Android's windows are: one draws, the other one puts the picture together, and the processor reads and writes between them. Every point is compared.
 * tools/gpu/share_test.sh runs it on a PC with the driver on the pretended chip, with each way that the kernel and the driver can treat such pictures.
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "../../mainline/drivers/sugilite/sugilite_drm.h"

enum { W = 640, H = 360, LONG = 8 };
#define RGBA8 ('A' | 'B' << 8 | '2' << 16 | '4' << 24)
#define RGBA4 ('R' | 'A' << 8 | '1' << 16 | '2' << 24)
static int chip, bad, good;
static EGLDisplay display;
static EGLContext app, composer;
static EGLSurface surface;
static PFNEGLCREATEIMAGEKHRPROC create_image;
static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC to_texture;

struct picture { uint32_t handle, size; int fd, bytes; void *at; };
struct view { GLuint texture, frame; };	/* of one context */

static void die(const char *what) { printf("BAD  %s, error %x\n", what, eglGetError()); exit(1); }

static struct picture picture(int bytes, int flags)
{
	struct drm_sugilite_gem_new a = { .size = W * ((H + 7) & ~7) * bytes, .flags = flags };
	struct drm_prime_handle p = { .flags = DRM_CLOEXEC | DRM_RDWR };

	if (ioctl(chip, DRM_IOCTL_SUGILITE_GEM_NEW, &a) || (p.handle = a.handle, ioctl(chip, DRM_IOCTL_PRIME_HANDLE_TO_FD, &p))) die("memory");
	return (struct picture){ a.handle, a.size, p.fd, bytes, mmap(NULL, a.size, PROT_READ | PROT_WRITE, MAP_SHARED, chip, a.offset) };
}

static struct view view(const struct picture *p)
{
	const EGLint what[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_LINUX_DRM_FOURCC_EXT, p->bytes == 4 ? RGBA8 : RGBA4, EGL_DMA_BUF_PLANE0_FD_EXT, p->fd, EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0, EGL_DMA_BUF_PLANE0_PITCH_EXT, W * p->bytes, EGL_NONE };
	EGLImageKHR image = create_image(display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, what);
	struct view v;

	if (!image) die("image");
	glGenTextures(1, &v.texture); glBindTexture(GL_TEXTURE_2D, v.texture); to_texture(GL_TEXTURE_2D, image);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glGenFramebuffers(1, &v.frame); glBindFramebuffer(GL_FRAMEBUFFER, v.frame); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, v.texture, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) die("frame");
	return v;
}

static uint32_t value(int kind, int x, int y) { return kind ? (uint32_t)(x * 7 + y * 131 + kind * 977) * 0x01000193u : 0; }
static uint32_t scene[2][W * H];	/* what the app's picture and the composer's should hold */
static uint32_t small[W * H];
static uint32_t four(uint32_t v) { return (v & 0xf0f0f0f0) >> 4 | (v & 0xf0f0f0f0); }	/* what RGBA4 keeps, as 8 bits */

static void sync_picture(struct picture *p, int to)
{
	if (ioctl(chip, DRM_IOCTL_SUGILITE_GEM_SYNC, &(struct drm_sugilite_gem_sync){ .handle = p->handle, .to = to, .size = p->size })) die("sync");
}

static void result(const char *what, uint32_t (*is)(const void *, int, int), const void *from, const uint32_t *want)
{
	int wrong = 0, x0 = 0, y0 = 0;

	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (is(from, x, y) != want[y * W + x] && !wrong++) x0 = x, y0 = y;
	if (wrong) printf("BAD  %s: %d points, the first at %d,%d is %08x instead of %08x\n", what, wrong, x0, y0, is(from, x0, y0), want[y0 * W + x0]), bad++;
	else good++;
}
static uint32_t read_8888(const void *p, int x, int y) { return ((const uint32_t *)p)[y * W + x]; }
static uint32_t read_4444(const void *p, int x, int y) { uint32_t v = ((const uint16_t *)p)[y * W + x]; v = v >> 12 | (v >> 8 & 15) << 8 | (v >> 4 & 15) << 16 | (v & 15) << 24; return v << 4 | v; }
static uint32_t read_flipped(const void *p, int x, int y) { return ((const uint32_t *)p)[y * W + x]; }

static void use(EGLContext c) { if (!eglMakeCurrent(display, surface, surface, c)) die("context"); }

/* Draws a picture with each point of the texture on one point, only between two lines */
static void draw(GLuint frame, GLuint texture, int from, int to)
{
	static const GLfloat corners[] = { -1, -1, 1, -1, -1, 1, 1, 1 };

	glBindFramebuffer(GL_FRAMEBUFFER, frame); glViewport(0, 0, W, H);
	if (from || to != H) { glEnable(GL_SCISSOR_TEST); glScissor(0, from, W, to - from); } else glDisable(GL_SCISSOR_TEST);
	glBindTexture(GL_TEXTURE_2D, texture); glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, corners); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void program(void)
{
	static const char *vs = "attribute vec2 at; varying vec2 t; void main() { gl_Position = vec4(at, 0.0, 1.0); t = at * 0.5 + 0.5; }", *fs = "precision mediump float; varying vec2 t; uniform sampler2D s; void main() { gl_FragColor = texture2D(s, t); }";
	GLuint p = glCreateProgram(), v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER);

	glShaderSource(v, 1, &vs, NULL); glShaderSource(f, 1, &fs, NULL); glCompileShader(v); glCompileShader(f);
	glAttachShader(p, v); glAttachShader(p, f); glBindAttribLocation(p, 0, "at"); glLinkProgram(p); glUseProgram(p); glDisable(GL_DITHER);
}

static GLuint pattern(int kind)
{
	GLuint t;

	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) small[y * W + x] = value(kind, x, y);
	glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, small);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	return t;
}
static void expect(int kind, int from, int to) { for (int y = from; y < to; y++) for (int x = 0; x < W; x++) scene[0][y * W + x] = value(kind, x, y); }

int main(void)
{
	static const EGLint want[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE }, version[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE }, size[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
	static uint32_t pixels[W * H];
	EGLConfig config; EGLint n;

	chip = open("/dev/dri/renderD128", O_RDWR); display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	if (!eglInitialize(display, NULL, NULL) || !eglBindAPI(EGL_OPENGL_ES_API) || !eglChooseConfig(display, want, &config, 1, &n) || !n) die("display");
	surface = eglCreatePbufferSurface(display, config, size);
	app = eglCreateContext(display, config, EGL_NO_CONTEXT, version); composer = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
	create_image = (void *)eglGetProcAddress("eglCreateImageKHR"); to_texture = (void *)eglGetProcAddress("glEGLImageTargetTexture2DOES");

	struct picture window = picture(4, SUGILITE_BO_CACHED), screen = picture(2, 0);
	use(composer); program(); struct view c_window = view(&window), c_screen = view(&screen);
	use(app); program(); struct view a_window = view(&window); GLuint patterns[4] = { 0, pattern(1), pattern(2), pattern(3) };

	/* compose: the composer's picture of the app's, read by the processor as the display reads it */
#define COMPOSE(what, from, to) do { \
		use(composer); draw(c_screen.frame, c_window.texture, from, to); glFinish(); \
		for (int y = from; y < to; y++) for (int x = 0; x < W; x++) scene[1][y * W + x] = four(scene[0][y * W + x]); \
		sync_picture(&screen, SUGILITE_SYNC_FOR_CPU); result(what ", on the screen", read_4444, screen.at, scene[1]); } while (0)
#define READ(what) do { sync_picture(&window, SUGILITE_SYNC_FOR_CPU); result(what ", read by the processor", read_8888, window.at, scene[0]); } while (0)

	draw(a_window.frame, patterns[1], 0, H); glFlush(); expect(1, 0, H);
	COMPOSE("a new window", 0, H);
	use(app); draw(a_window.frame, patterns[2], 100, 215); glFlush(); expect(2, 100, 215);
	COMPOSE("a part of it is new", 96, 220);
	use(app); glBindFramebuffer(GL_FRAMEBUFFER, a_window.frame); glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels); result("read with OpenGL", read_flipped, pixels, scene[0]);
	READ("a window");
	COMPOSE("after the processor has read it", 0, H);
	use(app); draw(a_window.frame, patterns[3], 200, 203); draw(a_window.frame, patterns[1], 40, 60); draw(a_window.frame, patterns[2], 300, H); glFlush(); expect(3, 200, 203); expect(1, 40, 60); expect(2, 300, H);
	COMPOSE("parts are new, the rest is what the processor had", 0, H);
	READ("parts of a window");
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) ((uint32_t *)window.at)[y * W + x] = value(3, x, y);
	sync_picture(&window, SUGILITE_SYNC_FOR_CHIP); expect(3, 0, H);
	COMPOSE("written by the processor", 0, H);
	use(app); glBindFramebuffer(GL_FRAMEBUFFER, a_window.frame); glDisable(GL_SCISSOR_TEST); glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT); draw(a_window.frame, patterns[1], 8, 301); glFlush(); expect(0, 0, H); expect(1, 8, 301);
	COMPOSE("cleared and drawn", 0, H);
	use(app); glBindTexture(GL_TEXTURE_2D, a_window.texture); expect(2, 33, 77);
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) small[y * W + x] = value(2, x, y);
	glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 33, W, 77 - 33, GL_RGBA, GL_UNSIGNED_BYTE, small + 33 * W); glFlush();
	COMPOSE("a part was loaded", 0, H);
	READ("a loaded part");
	for (int i = 0; i < LONG; i++) {
		use(app); draw(a_window.frame, patterns[1 + i % 3], 10 * i, 10 * i + 50); glFlush(); expect(1 + i % 3, 10 * i, 10 * i + 50);
		COMPOSE("many in turns", 8, 200);
	}
	READ("many in turns");
	printf("%d good, %d bad\n", good, bad);
	return !!bad;
}
