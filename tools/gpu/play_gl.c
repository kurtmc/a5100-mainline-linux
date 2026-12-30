/*
 * Draws again on a PC what tools/gpu/record_gl.c wrote down in Android, with the driver of the chip on the pretended chip (mainline/mesa/shim) or with another one:
 * play_gl FILE [FIRST LAST [PICTURES]]. The work for the pictures FIRST to LAST is what callgrind counts (valgrind --tool=callgrind --collect-atstart=no). PICTURES is a folder for each finished picture, as RGBA.
 * tools/gpu/play_gl.sh does both. Windows are pictures in shared memory as Android's are, with the same age as in Android.
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <valgrind/callgrind.h>
#include "../../mainline/drivers/sugilite/sugilite_drm.h"
#include "gl_file.h"
#include "gl_play.h"

enum { OWN = 0x700000, IMAGES = 4096, AGES = 8 };	/* OWN: names of textures that Android's programs do not have */
#define FOURCC(a, b, c, d) ((a) | (b) << 8 | (c) << 16 | (uint32_t)(d) << 24)
static int chip, width = 640, height = 360;
static EGLDisplay display;
static unsigned calls[ID_ALL], different[2];
static uint8_t scratch[1 << 22];

static float real(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }
static const void *bytes(const uint32_t *d) { return d[0] == NONE ? NULL : d + 1; }
static const uint32_t *behind(const uint32_t *d) { return d + 1 + (d[0] == NONE ? 0 : (d[0] + 3) / 4); }
enum { made_name, other };
static void check(int kind, uint32_t is, const uint32_t *was) { if (is != *was) different[kind]++; }
static void same(const GLuint *made, const uint32_t *d, uint32_t n) { for (uint32_t i = 0; i < n; i++) check(made_name, made[i], d + 1 + i); }

/* --- Pictures in shared memory --- */

struct picture { EGLImageKHR image; GLuint texture; uint8_t *at; uint32_t handle; int w, h, stride, bytes, drawn; };
static PFNEGLCREATEIMAGEKHRPROC create_image; static PFNEGLDESTROYIMAGEKHRPROC destroy_image; static PFNEGLCREATESYNCKHRPROC create_sync; static PFNEGLDESTROYSYNCKHRPROC destroy_sync; static PFNEGLDUPNATIVEFENCEFDANDROIDPROC sync_file;
static int memory;

static struct picture shared(int w, int h, uint32_t format, int flags)
{
	int each = format == FOURCC('R', 'G', '1', '6') || format == FOURCC('R', 'A', '1', '2') ? 2 : 4, stride = (w + 15) & ~15;
	struct drm_sugilite_gem_new a = { .size = stride * ((h + 7) & ~7) * each, .flags = flags };
	struct drm_prime_handle p = { .flags = DRM_CLOEXEC | DRM_RDWR, .fd = -1 };
	struct picture s = { .w = w, .h = h, .stride = stride, .bytes = each };

	if (ioctl(chip, DRM_IOCTL_SUGILITE_GEM_NEW, &a)) { perror("memory"); exit(1); }
	p.handle = s.handle = a.handle;
	if (ioctl(chip, DRM_IOCTL_PRIME_HANDLE_TO_FD, &p)) { perror("a file for the memory"); exit(1); }
	s.at = mmap(NULL, a.size, PROT_READ | PROT_WRITE, MAP_SHARED, chip, a.offset);
	const EGLint what[] = { EGL_WIDTH, w, EGL_HEIGHT, h, EGL_LINUX_DRM_FOURCC_EXT, format, EGL_DMA_BUF_PLANE0_FD_EXT, p.fd, EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0, EGL_DMA_BUF_PLANE0_PITCH_EXT, stride * each, EGL_NONE };
	s.image = create_image(display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, what);
	if (!s.image) { printf("no image of %dx%d, format %x: %x\n", w, h, format, eglGetError()); exit(1); }
	close(p.fd); memory += a.size;
	return s;
}

static struct picture windows[AGES]; static int window = -1, number = 1; static GLuint target, bound;

/* The window's next picture: the one that is as old as in Android */
static void take_window(int age)
{
	GLint before; int pick = -1;

	for (int i = 0; i < AGES; i++) if (windows[i].image && (age > 0 ? windows[i].drawn == number - age : 0)) pick = i;
	if (pick < 0) for (int i = 0; i < AGES; i++) if (pick < 0 || windows[i].drawn < windows[pick].drawn) pick = i;	/* a new one, or none is as old as that */
	window = pick;
	if (!windows[pick].image) {
		windows[pick] = shared(width, height, FOURCC('A', 'B', '2', '4'), SUGILITE_BO_CACHED);
		glGetIntegerv(GL_TEXTURE_BINDING_2D, &before);
		windows[pick].texture = OWN + pick; glBindTexture(GL_TEXTURE_2D, OWN + pick); ((PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)gl.EGLImageTargetTexture2DOES)(GL_TEXTURE_2D, windows[pick].image);
		glBindTexture(GL_TEXTURE_2D, before);
	}
	glBindFramebuffer(GL_FRAMEBUFFER, target);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, windows[pick].texture, 0);
	if (bound) glBindFramebuffer(GL_FRAMEBUFFER, bound);
}
static void need_window(void) { if (window < 0) take_window(-1); }

static void swap(const char *folder)
{
	static int before = -1;
	EGLSyncKHR s = create_sync(display, EGL_SYNC_NATIVE_FENCE_ANDROID, NULL);

	glFlush();
	if (before >= 0) close(before);
	before = s ? sync_file(display, s) : -1;
	if (s) destroy_sync(display, s);
	if (window < 0) return;
	windows[window].drawn = number;
	if (folder) {
		char name[300]; FILE *f; struct drm_sugilite_gem_sync a = { .handle = windows[window].handle, .to = SUGILITE_SYNC_FOR_CPU, .size = windows[window].stride * height * 4 };

		snprintf(name, sizeof(name), "%s/%04d.rgba", folder, number); f = fopen(name, "wb");
		ioctl(chip, DRM_IOCTL_SUGILITE_GEM_SYNC, &a);
		for (int y = 0; y < height; y++) fwrite(windows[window].at + y * windows[window].stride * 4, 4, width, f);
		fclose(f);
	}
	window = -1;
}

/* --- The calls --- */

static struct { uint32_t was; struct picture p; } images[IMAGES];

static struct { uint32_t w[6]; } attribute[16];
static const uint32_t *vertices(const uint32_t *d)
{
	for (int i = 0; i < 16; i++, d = behind(d)) if (d[0] != NONE) glVertexAttribPointer(i, attribute[i].w[1], attribute[i].w[2], attribute[i].w[3], attribute[i].w[4], d + 1);
	return d;
}

static void own(uint32_t id, const uint32_t *w, uint32_t n, const char *folder)
{
	static void *mapped;
	const uint32_t *d;

	switch (id) {
	case ID_glShaderSource: gl.ShaderSource(w[0], 1, &(const char *){ bytes(w + 1) }, NULL); break;
	case ID_glBindFramebuffer: bound = w[1]; if (!bound) need_window(); gl.BindFramebuffer(w[0], bound ? bound : target); break;
	case ID_glGetIntegerv: gl.GetIntegerv(w[0], (GLint *)scratch); break;
	case ID_glGetString: gl.GetString(w[0]); break;
	case ID_glVertexAttribPointer: memcpy(attribute[w[0]].w, w, 24); if (w[5] != NONE) gl.VertexAttribPointer(w[0], w[1], w[2], w[3], w[4], (void *)(uintptr_t)w[5]); break;
	case ID_glDrawArrays: vertices(w + 3); gl.DrawArrays(w[0], w[1], w[2]); break;
	case ID_glDrawElements: d = w + 4; vertices(behind(d)); gl.DrawElements(w[0], w[1], w[2], d[0] == NONE ? (void *)(uintptr_t)w[3] : d + 1); break;
	case ID_glMapBufferRangeEXT: mapped = gl.MapBufferRangeEXT(w[0], w[1], w[2], w[3]); break;
	case ID_glUnmapBufferOES: if (mapped) memcpy(mapped, w + 2, w[1]); gl.UnmapBufferOES(w[0]); break;
	case ID_glEGLImageTargetTexture2DOES: for (int i = 0; i < IMAGES; i++) if (images[i].was == w[1]) { gl.EGLImageTargetTexture2DOES(w[0], images[i].p.image); break; } break;
	case ID_eglSwapBuffers: case ID_eglSwapBuffersWithDamageKHR: swap(folder); break;
	case ID_eglQuerySurface:
		if (w[1] == EGL_WIDTH && !windows[0].image) width = w[2];
		if (w[1] == EGL_HEIGHT && !windows[0].image) height = w[2];
		if (w[1] == EGL_BUFFER_AGE_EXT) take_window(w[2]);
		break;
	case ID_eglCreateImageKHR: {
		int i = 0, iw = 0, ih = 0, flags = SUGILITE_BO_CACHED; uint32_t format = FOURCC('A', 'B', '2', '4');
		while (images[i].was) i++;
		if (w[1] == EGL_NATIVE_BUFFER_ANDROID) { iw = w[2]; ih = w[3]; if (w[5] == 4) format = FOURCC('R', 'G', '1', '6'); if (w[5] == 2) format = FOURCC('X', 'B', '2', '4'); }
		else for (uint32_t k = 2; k + 1 < n; k += 2) { if (w[k] == EGL_WIDTH) iw = w[k + 1]; if (w[k] == EGL_HEIGHT) ih = w[k + 1]; if (w[k] == EGL_LINUX_DRM_FOURCC_EXT) format = w[k + 1]; }
		if (format == FOURCC('R', 'A', '1', '2')) flags = 0;	/* what the display shows */
		if (!w[0] || !iw) break;
		images[i].was = w[0]; images[i].p = shared(iw, ih, format, flags);
		for (int y = 0; y < ih; y++) for (int x = 0; x < iw * images[i].p.bytes; x++) images[i].p.at[y * images[i].p.stride * images[i].p.bytes + x] = x * 3 + y;
		ioctl(chip, DRM_IOCTL_SUGILITE_GEM_SYNC, &(struct drm_sugilite_gem_sync){ .handle = images[i].p.handle, .to = SUGILITE_SYNC_FOR_CHIP, .size = images[i].p.stride * ((ih + 7) & ~7) * images[i].p.bytes });
		break;
	}
	case ID_eglDestroyImageKHR:
		for (int i = 0; i < IMAGES; i++) if (images[i].was == w[0]) {
			struct drm_gem_close c = { .handle = images[i].p.handle };
			destroy_image(display, images[i].p.image); munmap(images[i].p.at, images[i].p.stride * ((images[i].p.h + 7) & ~7) * images[i].p.bytes); ioctl(chip, DRM_IOCTL_GEM_CLOSE, &c); images[i].was = 0; break;
		}
		break;
	case ID_eglCreateSyncKHR: { EGLSyncKHR s = w[2] ? NULL : create_sync(display, w[1], NULL); if (s) { if (w[1] == EGL_SYNC_NATIVE_FENCE_ANDROID) close(sync_file(display, s)); destroy_sync(display, s); } break; }
	default: break;
	}
}

/* --- The cache for programs that Android gives to Mesa (EGL_ANDROID_blob_cache). BLOBS=FILE: what is in it at the start and at the end, for each entry the lengths of name and value, name, value --- */

static struct blob { struct blob *next; uint32_t name, value; uint8_t data[]; } *blobs;
static unsigned blob_asked, blob_found;

static struct blob *find_blob(const void *name, long size)
{
	struct blob *b = blobs;

	while (b && (b->name != size || memcmp(b->data, name, size))) b = b->next;
	return b;
}
static void set_blob(const void *name, EGLsizeiANDROID n, const void *value, EGLsizeiANDROID v)	/* Mesa calls it from threads of its own, one after the other here */
{
	struct blob *b = find_blob(name, n) ? NULL : malloc(sizeof(*b) + n + v);

	if (!b) return;
	b->name = n; b->value = v; memcpy(b->data, name, n); memcpy(b->data + n, value, v); b->next = blobs; __atomic_store_n(&blobs, b, __ATOMIC_RELEASE);
}
static EGLsizeiANDROID get_blob(const void *name, EGLsizeiANDROID n, void *value, EGLsizeiANDROID v)
{
	struct blob *b = find_blob(name, n);

	blob_asked++; blob_found += !!b;
	if (b && b->value <= v) memcpy(value, b->data + n, b->value);
	return b ? b->value : 0;
}
static void load_blobs(const char *file)
{
	FILE *f = fopen(file, "rb"); uint32_t size[2]; static uint8_t data[1 << 20];

	while (f && fread(size, 8, 1, f) == 1 && size[0] + size[1] <= sizeof(data) && fread(data, size[0] + size[1], 1, f) == 1) set_blob(data, size[0], data + size[0], size[1]);
	if (f) fclose(f);
	((PFNEGLSETBLOBCACHEFUNCSANDROIDPROC)eglGetProcAddress("eglSetBlobCacheFuncsANDROID"))(display, set_blob, get_blob);
}
static void save_blobs(const char *file)
{
	unsigned n = 0, bytes = 0; FILE *f;

	usleep(300000);	/* Mesa's thread still packs */
	f = fopen(file, "wb");
	for (struct blob *b = blobs; b && f; b = b->next) { fwrite(&b->name, 8, 1, f); fwrite(b->data, b->name + b->value, 1, f); n++; bytes += b->value; }
	if (f) fclose(f);
	printf("programs in the cache: %u entries, %u bytes; asked %u times, found %u\n", n, bytes, blob_asked, blob_found);
}

int main(int argc, char **argv)
{
	static const EGLint want[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE }, version[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE }, size[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
	int f = argc > 1 ? open(argv[1], O_RDONLY) : -1, first = argc > 3 ? atoi(argv[2]) : -1, last = argc > 3 ? atoi(argv[3]) : -1; struct stat s; EGLConfig config; EGLint n; EGLSurface surface; const uint32_t *w, *end;
	unsigned counted[ID_ALL] = { 0 }, counting = 0;

	if (f < 0 || fstat(f, &s)) return perror("play_gl FILE [FIRST LAST [PICTURES]]"), 2;
	w = mmap(NULL, s.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, f, 0); end = w + s.st_size / 4;
	chip = open("/dev/dri/renderD128", O_RDWR); display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	if (!eglInitialize(display, NULL, NULL) || !eglBindAPI(EGL_OPENGL_ES_API) || !eglChooseConfig(display, want, &config, 1, &n) || !n) return printf("no display: %x\n", eglGetError()), 1;
	if (getenv("BLOBS")) load_blobs(getenv("BLOBS"));
	surface = eglCreatePbufferSurface(display, config, size);
	if (!eglMakeCurrent(display, surface, surface, eglCreateContext(display, config, EGL_NO_CONTEXT, version))) return printf("no context: %x\n", eglGetError()), 1;
	printf("%s, %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
	for (int i = 0; i < ID_GL; i++) ((void **)&gl)[i] = (void *)eglGetProcAddress(gl_names[i]);
	create_image = (void *)eglGetProcAddress("eglCreateImageKHR"); destroy_image = (void *)eglGetProcAddress("eglDestroyImageKHR"); create_sync = (void *)eglGetProcAddress("eglCreateSyncKHR"); destroy_sync = (void *)eglGetProcAddress("eglDestroySyncKHR");
	sync_file = (void *)eglGetProcAddress("eglDupNativeFenceFDANDROID");
	target = OWN; glBindFramebuffer(GL_FRAMEBUFFER, target);

	for (; w + 2 <= end && w + 2 + w[1] <= end; w += 2 + w[1]) {
		uint32_t id = w[0], length = w[1];

		if (number == first && !counting) { counting = 1; CALLGRIND_START_INSTRUMENTATION; CALLGRIND_TOGGLE_COLLECT; }
		calls[id]++; counted[id] += counting;
		w += 2;
		if (!bound && (id == ID_glClear || id == ID_glDrawArrays || id == ID_glDrawElements)) need_window();	/* Skia binds it only once */
		switch (id) {
		SIMPLE_CALLS
		default: own(id, w, length, argc > 4 ? argv[4] : NULL);
		}
		w -= 2;
		if (id == ID_eglSwapBuffers || id == ID_eglSwapBuffersWithDamageKHR) {
			if (number == last) { CALLGRIND_TOGGLE_COLLECT; CALLGRIND_STOP_INSTRUMENTATION; counting = 0; break; }
			number++;
		}
	}
	if (getenv("BLOBS")) save_blobs(getenv("BLOBS"));
	printf("%d pictures, %d calls with another name and %d with another result than in Android, error %x\n", number - 1, different[0], different[1], glGetError());
	for (int i = 0; i < ID_ALL; i++) if (first > 0 ? counted[i] : calls[i]) printf("%8.1f %s\n", first > 0 ? counted[i] / (double)(last - first + 1) : calls[i], i < ID_GL ? gl_names[i] : egl_names[i - ID_GL]);
	return 0;
}
