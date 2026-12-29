// SPDX-License-Identifier: MIT
/* Draws with the camera's OpenGL ES 1 library and shows which register writes come out: trace1 LIBRARYFOLDER OUT. */
#include "loader.h"
static FILE *out;
/* A record: magic, kind (1 drawing list, 2 copy, 3 fill), address, size, then for a list how much memory follows and the memory, otherwise the numbers */
static void submitted(const struct request *r)
{
	int draws = (r->kind == 1 || r->kind == 7 || r->kind == 8) && r->u.draw.size;	/* flush and finish carry the last list */
	uint32_t head[5] = { 0x4d454552, draws ? 1 : r->kind, draws ? r->u.draw.address : 0, draws ? r->u.draw.size : 0, draws ? chip_used : 56 };

	if (!draws && r->kind != 2 && r->kind != 3) return;
	fwrite(head, 4, 5, out); fwrite(draws ? (void *)chip : (void *)r->u.words, 1, head[4], out);
}
#define GET(ret, name, ...) ret (*name)(__VA_ARGS__) = find(#name); if (!name) { fprintf(stderr, "no " #name "\n"); return 1; }
int main(int argc, char **argv)
{
	static const char *const names[] = { "liboswrap.so", "libDMPeglNative.so", "libEGL_dmp.so", "libGLESv1_CM_dmp.so", NULL };
	int32_t want[] = { 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3033, 1, 0x3038 }, size[] = { 0x3057, 64, 0x3056, 32, 0x3038 }, major = 0, minor = 0, n = 0; void *config = NULL;

	setvbuf(stderr, NULL, _IONBF, 0);
	if (argc != 3 || !(out = fopen(argv[2], "wb"))) return 2;
	load(argv[1], names); fprintf(stderr, "loaded\n");
	GET(void *, eglGetDisplay, void *) GET(int, eglInitialize, void *, int32_t *, int32_t *) GET(int, eglChooseConfig, void *, const int32_t *, void **, int, int32_t *)
	GET(void *, eglCreatePbufferSurface, void *, void *, const int32_t *) GET(void *, eglCreateContext, void *, void *, void *, const int32_t *) GET(int, eglMakeCurrent, void *, void *, void *, void *) GET(int, eglGetError, void)
	GET(void, glClearColor, float, float, float, float) GET(void, glClear, uint32_t) GET(void, glFinish, void) GET(const char *, glGetString, uint32_t) GET(uint32_t, glGetError, void)
	GET(void, glEnableClientState, uint32_t) GET(void, glVertexPointer, int, uint32_t, int, const void *) GET(void, glDrawArrays, uint32_t, int, int) GET(void, glColor4f, float, float, float, float)
	void *d = eglGetDisplay(0); int ok = eglInitialize(d, &major, &minor); fprintf(stderr, "display %p initialize %d version %d.%d error %x\n", d, ok, major, minor, eglGetError());
	ok = eglChooseConfig(d, want, &config, 1, &n); fprintf(stderr, "configs %d %d error %x\n", ok, n, eglGetError());
	void *s = eglCreatePbufferSurface(d, config, size); fprintf(stderr, "surface %p error %x\n", s, eglGetError());
	void *c = eglCreateContext(d, config, NULL, NULL); fprintf(stderr, "context %p error %x\n", c, eglGetError());
	ok = eglMakeCurrent(d, s, s, c); fprintf(stderr, "current %d error %x\n", ok, eglGetError());
	fprintf(stderr, "%s | %s | %s\n", glGetString(0x1f00), glGetString(0x1f01), glGetString(0x1f02));
	static const float v[] = { -.5f, -.5f, .5f, -.5f, 0, .5f };
	glClearColor(.25f, .5f, .75f, 1); glClear(0x4000); glFinish(); fprintf(stderr, "cleared, error %x\n", glGetError());
	glEnableClientState(0x8074); glVertexPointer(2, 0x1406, 0, v); glColor4f(1, .5f, .25f, 1); glDrawArrays(4, 0, 3); fprintf(stderr, "drawn, error %x\n", glGetError()); glFinish(); fprintf(stderr, "finished, error %x\n", glGetError());
	GET(void, glFlush, void) GET(int, eglSwapBuffers, void *, void *) GET(void, glReadPixels, int, int, int, int, uint32_t, uint32_t, void *) static uint32_t px[64 * 32];
	glDrawArrays(4, 0, 3); glFlush(); fprintf(stderr, "flushed, error %x\n", glGetError()); glDrawArrays(4, 0, 3); glReadPixels(0, 0, 64, 32, 0x1908, 0x1401, px); fprintf(stderr, "read, error %x\n", glGetError()); eglSwapBuffers(d, s); fprintf(stderr, "swapped %x\n", eglGetError());
	fclose(out); return 0;
}
