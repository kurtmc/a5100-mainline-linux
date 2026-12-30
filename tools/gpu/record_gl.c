/*
 * Writes down everything that Android's programs ask of OpenGL ES, so that tools/gpu/play_gl.c can do it again on a PC. It is a "GLES layer" of Android:
 *   tools/gpu/record_gl.py build, on, get, off   makes it, puts it into an emulated machine and takes the recordings out
 * From then on each new program writes /data/local/tmp/gl/PROCESS-THREAD.gl, one file for each thread that draws.
 * The file is a row of entries: number of the function, how many words follow, the arguments, then data as its length and its bytes.
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "gl_file.h"

#ifndef FOLDER
#define FOLDER "/data/local/tmp/gl"
#endif

struct recorder {
	int file;
	uint32_t *at;
	size_t used, room, start;
	/* what the size of data depends on */
	GLuint array, element;
	int alignment, row;
	void *mapped; uint32_t mapped_size;
	struct { int on, size, stride; GLenum type; const uint8_t *client; } attribute[16];
};
static pthread_key_t key;
static pthread_once_t once = PTHREAD_ONCE_INIT;

static void finish(void *p)
{
	struct recorder *r = p;

	write(r->file, r->at, r->used * 4); close(r->file); free(r->at); free(r);
}
static void make_key(void) { pthread_key_create(&key, finish); }

static struct recorder *me(void)
{
	struct recorder *r;

	pthread_once(&once, make_key);
	r = pthread_getspecific(key);
	if (!r) {
		char name[80];

		r = calloc(1, sizeof(*r));
		snprintf(name, sizeof(name), FOLDER "/%d-%d.gl", getpid(), gettid());
		r->file = open(name, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
		r->alignment = 4;
		pthread_setspecific(key, r);
	}
	return r;
}

static void note(uint32_t id, const uint32_t *w);
static uint32_t *room(size_t words)
{
	struct recorder *r = me();
	uint32_t *at;

	if (r->used + words > r->room) r->at = realloc(r->at, (r->room = 2 * r->room + words + 4096) * 4);
	at = r->at + r->used; r->used += words;
	return at;
}
static void word(uint32_t v) { *room(1) = v; }
static void real(float v) { memcpy(room(1), &v, 4); }
static void begin(uint32_t id) { word(id); word(0); me()->start = me()->used; }
static void end(void)
{
	struct recorder *r = me();
	uint32_t is = r->at[r->start - 2];

	r->at[r->start - 1] = r->used - r->start;
	note(is, r->at + r->start);
	/* At the end of a picture, too: Android's programs are killed */
	if (r->used > 1 << 18 || is == ID_eglSwapBuffers || is == ID_eglSwapBuffersWithDamageKHR || is == ID_eglCreateSyncKHR) { if (write(r->file, r->at, r->used * 4) < 0) {} r->used = 0; }
}
static void some(const void *d, size_t size)
{
	if (!d) { word(NONE); return; }
	word(size); memcpy(room((size + 3) / 4), d, size);
}
/* Remembers what the size of data depends on */
static void note(uint32_t id, const uint32_t *w)
{
	struct recorder *r = me();

	if (id == ID_glBindBuffer) *(w[0] == GL_ARRAY_BUFFER ? &r->array : &r->element) = w[1];
	if (id == ID_glPixelStorei && w[0] == GL_UNPACK_ALIGNMENT) r->alignment = w[1];
	if (id == ID_glPixelStorei && w[0] == GL_UNPACK_ROW_LENGTH_EXT) r->row = w[1];
	if (id == ID_glEnableVertexAttribArray) r->attribute[w[0]].on = 1;
	if (id == ID_glDisableVertexAttribArray) r->attribute[w[0]].on = 0;
}
static size_t text(const char *s) { return strlen(s) + 1; }
static size_t point(GLenum format, GLenum type)
{
	if (type != GL_UNSIGNED_BYTE) return type == GL_HALF_FLOAT_OES ? 8 : 2;
	return format == GL_RGBA || format == GL_BGRA_EXT ? 4 : format == GL_RGB ? 3 : format == GL_LUMINANCE_ALPHA || format == GL_RG_EXT ? 2 : 1;
}
static size_t picture(int w, int h, GLenum format, GLenum type)
{
	struct recorder *r = me();
	size_t each = point(format, type), line = ((r->row ? r->row : w) * each + r->alignment - 1) & ~(r->alignment - 1);

	return h && w ? line * (h - 1) + w * each : 0;
}

static void *next[1024];
#define NEXT(name) ((T_##name)next[ID_##name])
/* --- Functions with more than numbers and one piece of data --- */

static void my_glShaderSource(GLuint shader, GLsizei count, const GLchar *const *string, const GLint *length)
{
	char *all = strdup("");

	for (int i = 0; i < count; i++) {
		size_t have = strlen(all), more = length && length[i] >= 0 ? (size_t)length[i] : strlen(string[i]);

		all = realloc(all, have + more + 1); memcpy(all + have, string[i], more); all[have + more] = 0;
	}
	begin(ID_glShaderSource); word(shader); some(all, text(all)); end();
	free(all);
	NEXT(glShaderSource)(shader, count, string, length);
}

static void my_glBindFramebuffer(GLenum target, GLuint framebuffer) { begin(ID_glBindFramebuffer); word(target); word(framebuffer); end(); NEXT(glBindFramebuffer)(target, framebuffer); }

/* Programs that an application saved belong to this Mesa. Without them it gives the text of its shaders. */
static void my_glGetIntegerv(GLenum name, GLint *d)
{
	NEXT(glGetIntegerv)(name, d);
	if (name == GL_NUM_PROGRAM_BINARY_FORMATS_OES) *d = 0;
	begin(ID_glGetIntegerv); word(name); end();
}
static const GLubyte *my_glGetString(GLenum name) { begin(ID_glGetString); word(name); end(); return NEXT(glGetString)(name); }

static void my_glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void *pointer)
{
	struct recorder *r = me();

	r->attribute[index].size = size; r->attribute[index].type = type; r->attribute[index].stride = stride; r->attribute[index].client = r->array ? NULL : pointer;
	begin(ID_glVertexAttribPointer); word(index); word(size); word(type); word(normalized); word(stride); word(r->array ? (uintptr_t)pointer : NONE); end();
	NEXT(glVertexAttribPointer)(index, size, type, normalized, stride, pointer);
}

/* The vertices that are not in a buffer: for each of the 16 elements its data or NONE */
static void vertices(size_t count)
{
	struct recorder *r = me();

	for (int i = 0; i < 16; i++) {
		size_t each = r->attribute[i].size * (r->attribute[i].type == GL_FLOAT ? 4 : r->attribute[i].type == GL_UNSIGNED_BYTE || r->attribute[i].type == GL_BYTE ? 1 : 2), step = r->attribute[i].stride ? r->attribute[i].stride : each;

		some(r->attribute[i].on ? r->attribute[i].client : NULL, count ? step * (count - 1) + each : 0);
	}
}
static void my_glDrawArrays(GLenum mode, GLint first, GLsizei count) { begin(ID_glDrawArrays); word(mode); word(first); word(count); vertices(first + count); end(); NEXT(glDrawArrays)(mode, first, count); }
static void my_glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices)
{
	size_t most = 0;

	if (!me()->element) for (int i = 0; i < count; i++) { size_t v = type == GL_UNSIGNED_SHORT ? ((const uint16_t *)indices)[i] : ((const uint8_t *)indices)[i]; if (v >= most) most = v + 1; }
	begin(ID_glDrawElements); word(mode); word(count); word(type); word((uintptr_t)indices);
	some(me()->element ? NULL : indices, count * (type == GL_UNSIGNED_SHORT ? 2 : 1)); vertices(most); end();
	NEXT(glDrawElements)(mode, count, type, indices);
}

static void *my_glMapBufferRangeEXT(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access)
{
	struct recorder *r = me();

	begin(ID_glMapBufferRangeEXT); word(target); word(offset); word(length); word(access); end();
	r->mapped_size = length;
	return r->mapped = NEXT(glMapBufferRangeEXT)(target, offset, length, access);
}
static void *my_glMapBufferOES(GLenum target, GLenum access) { __builtin_trap(); }	/* its size would have to be known */
static GLboolean my_glUnmapBufferOES(GLenum target)
{
	struct recorder *r = me();

	begin(ID_glUnmapBufferOES); word(target); some(r->mapped, r->mapped_size); end();
	return NEXT(glUnmapBufferOES)(target);
}

static void my_glEGLImageTargetTexture2DOES(GLenum target, GLeglImageOES image) { begin(ID_glEGLImageTargetTexture2DOES); word(target); word((uintptr_t)image); end(); NEXT(glEGLImageTargetTexture2DOES)(target, image); }

#include "gl_record.h"

/* --- EGL --- */

#define EGL(name) ((__typeof__(&my_##name))next[ID_##name])
static EGLBoolean my_eglMakeCurrent(EGLDisplay d, EGLSurface draw, EGLSurface read, EGLContext c) { begin(ID_eglMakeCurrent); word((uintptr_t)draw); word((uintptr_t)c); end(); return EGL(eglMakeCurrent)(d, draw, read, c); }
static EGLBoolean my_eglSwapBuffers(EGLDisplay d, EGLSurface s) { begin(ID_eglSwapBuffers); word((uintptr_t)s); end(); return EGL(eglSwapBuffers)(d, s); }
static EGLBoolean my_eglSwapBuffersWithDamageKHR(EGLDisplay d, EGLSurface s, const EGLint *rects, EGLint n) { begin(ID_eglSwapBuffersWithDamageKHR); word((uintptr_t)s); some(rects, 16 * n); end(); return EGL(eglSwapBuffersWithDamageKHR)(d, s, rects, n); }
static EGLBoolean my_eglQuerySurface(EGLDisplay d, EGLSurface s, EGLint what, EGLint *value) { EGLBoolean r = EGL(eglQuerySurface)(d, s, what, value); begin(ID_eglQuerySurface); word((uintptr_t)s); word(what); word(*value); end(); return r; }
static EGLImageKHR my_eglCreateImageKHR(EGLDisplay d, EGLContext c, EGLenum target, EGLClientBuffer b, const EGLint *what)
{
	EGLImageKHR image = EGL(eglCreateImageKHR)(d, c, target, b, what);

	begin(ID_eglCreateImageKHR); word((uintptr_t)image); word(target);
	if (target == EGL_NATIVE_BUFFER_ANDROID) for (int i = 0; i < 4; i++) word(((const uint32_t *)b)[12 + i]);	/* struct ANativeWindowBuffer: width, height, stride, format */
	else for (; what && *what != EGL_NONE; what += 2) { word(what[0]); word(what[1]); }
	end();
	return image;
}
static EGLBoolean my_eglDestroyImageKHR(EGLDisplay d, EGLImageKHR i) { begin(ID_eglDestroyImageKHR); word((uintptr_t)i); end(); return EGL(eglDestroyImageKHR)(d, i); }
static EGLSyncKHR my_eglCreateSyncKHR(EGLDisplay d, EGLenum type, const EGLint *what) { EGLSyncKHR s = EGL(eglCreateSyncKHR)(d, type, what); begin(ID_eglCreateSyncKHR); word((uintptr_t)s); word(type); word(what && what[0] != EGL_NONE); end(); return s; }
static EGLBoolean my_eglDestroySyncKHR(EGLDisplay d, EGLSyncKHR s) { begin(ID_eglDestroySyncKHR); word((uintptr_t)s); end(); return EGL(eglDestroySyncKHR)(d, s); }
static EGLint my_eglDupNativeFenceFDANDROID(EGLDisplay d, EGLSyncKHR s) { begin(ID_eglDupNativeFenceFDANDROID); word((uintptr_t)s); end(); return EGL(eglDupNativeFenceFDANDROID)(d, s); }
static EGLint my_eglWaitSyncKHR(EGLDisplay d, EGLSyncKHR s, EGLint flags) { begin(ID_eglWaitSyncKHR); word((uintptr_t)s); end(); return EGL(eglWaitSyncKHR)(d, s, flags); }
static EGLint my_eglClientWaitSyncKHR(EGLDisplay d, EGLSyncKHR s, EGLint flags, EGLTimeKHR t) { begin(ID_eglClientWaitSyncKHR); word((uintptr_t)s); word(flags); end(); return EGL(eglClientWaitSyncKHR)(d, s, flags, t); }
static void *const egl_mine[] = { my_eglMakeCurrent, my_eglSwapBuffers, my_eglSwapBuffersWithDamageKHR, my_eglQuerySurface, my_eglCreateImageKHR, my_eglDestroyImageKHR, my_eglCreateSyncKHR, my_eglDestroySyncKHR,
	my_eglDupNativeFenceFDANDROID, my_eglWaitSyncKHR, my_eglClientWaitSyncKHR };

__attribute__((visibility("default"))) void AndroidGLESLayer_Initialize(void *layer, void *(*get)(void *, const char *)) {}
__attribute__((visibility("default"))) void *AndroidGLESLayer_GetProcAddress(const char *name, void *following)
{
	for (int i = 0; i < ID_GL; i++) if (!strcmp(name, gl_names[i])) { next[i] = following; return mine[i]; }
	for (int i = 0; i < ID_ALL - ID_GL; i++) if (!strcmp(name, egl_names[i])) { next[ID_GL + i] = following; return egl_mine[i]; }
	return following;
}
