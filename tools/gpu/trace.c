// SPDX-License-Identifier: MIT
/*
 * Draws with the camera's OpenGL ES 1 library as a script says, and records what would go to the chip: trace LIBRARYFOLDER OUT SCRIPT.
 *
 * A line of the script is a call: glBlendFunc 0x302 0x303. A number with a point is a float, @NAME is the memory called NAME. Also:
 *   floats NAME 1.0 2.0 ...     bytes NAME 1 2 ...     shorts NAME 1 2 ...
 *   picture NAME WIDTH HEIGHT BYTES     WIDTH x HEIGHT points of BYTES bytes, every byte different from its neighbours
 *   mark TEXT     sends everything to the chip and gives it a name in the record
 * The surface is 64x32, or SURFACE=WIDTHxHEIGHT. ES=2 takes the ES 2 library, which has no shader compiler. "ask NUMBER" prints what glGetIntegerv says.
 */
#include <ctype.h>
#include "loader.h"
static FILE *out;
static void record(uint32_t kind, uint32_t address, uint32_t entries, const void *data, uint32_t size)
{
	uint32_t head[5] = { 0x4d454552, kind, address, entries, size };

	fwrite(head, 4, 5, out); fwrite(data, 1, size, out);
}
static void submitted(const struct request *r)
{
	if ((r->kind == 1 || r->kind == 7 || r->kind == 8) && r->u.draw.size)	/* flush and finish carry the last list */
		record(1, r->u.draw.address, r->u.draw.size, chip, chip_used);
	else if (r->kind == 2 || r->kind == 3) record(r->kind, 0, 0, r->u.words, 56);
}
#define GET(ret, name, ...) ret (*name)(__VA_ARGS__) = find(#name); if (!name) { fprintf(stderr, "no " #name "\n"); return 1; }
static struct { char name[24]; void *at; } memory[64];
static int memories;
static void *called(const char *name)
{
	for (int i = 0; i < memories; i++) if (!strcmp(memory[i].name, name)) return memory[i].at;
	fprintf(stderr, "nothing is called %s\n", name); exit(1);
}
int main(int argc, char **argv)
{
	int two = getenv("ES") && atoi(getenv("ES")) == 2; const int32_t version[] = { 0x3098, 2, 0x3038 };
	const char *const names[] = { "liboswrap.so", "libDMPeglNative.so", "libEGL_dmp.so", two ? "libGLESv2_dmp.so" : "libGLESv1_CM_dmp.so", NULL };
	int32_t want[] = { 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3025, 24, 0x3026, 8, 0x3033, 1, 0x3040, two ? 4 : 1, 0x3038 }, size[] = { 0x3057, 64, 0x3056, 32, 0x3038 }, major, minor, n = 0, line = 0; void *config = NULL;
	static char text[65536]; FILE *script;

	setvbuf(stderr, NULL, _IONBF, 0);
	if (argc != 4 || !(out = fopen(argv[2], "wb")) || !(script = fopen(argv[3], "r"))) return 2;
	if (getenv("SURFACE")) sscanf(getenv("SURFACE"), "%dx%d", &size[1], &size[3]);
	load(argv[1], names);
	GET(void *, eglGetDisplay, void *) GET(int, eglInitialize, void *, int32_t *, int32_t *) GET(int, eglChooseConfig, void *, const int32_t *, void **, int, int32_t *)
	GET(void *, eglCreatePbufferSurface, void *, void *, const int32_t *) GET(void *, eglCreateContext, void *, void *, void *, const int32_t *) GET(int, eglMakeCurrent, void *, void *, void *, void *) GET(int, eglGetError, void)
	GET(void, glFinish, void) GET(uint32_t, glGetError, void) GET(void, glGetIntegerv, uint32_t, int32_t *) GET(const char *, glGetString, uint32_t)
	void *d = eglGetDisplay(0); eglInitialize(d, &major, &minor); eglChooseConfig(d, want, &config, 1, &n);
	void *s = eglCreatePbufferSurface(d, config, size), *c = eglCreateContext(d, config, NULL, two ? version : NULL);
	if (!eglMakeCurrent(d, s, s, c)) { fprintf(stderr, "EGL error %x\n", eglGetError()); return 1; }
	while (fgets(text, sizeof(text), script)) {
		char *word[4096]; int words = 0; uint32_t a[12] = { 0 };

		line++;
		if (strchr(text, '#')) *strchr(text, '#') = 0;
		for (char *t = strtok(text, " \t\r\n"); t && words < 4096; t = strtok(NULL, " \t\r\n")) word[words++] = t;
		if (!words) continue;
		if (!strcmp(word[0], "mark")) { glFinish(); char name[64] = ""; for (int i = 1; i < words; i++) { strncat(name, word[i], 63 - strlen(name)); strncat(name, " ", 63 - strlen(name)); } record(100, 0, 0, name, 64); continue; }
		if (!strcmp(word[0], "ask")) { int32_t v[16] = { -1, -1 }; glGetIntegerv(strtoul(word[1], NULL, 0), v); printf("%s %d %d\n", words > 2 ? word[2] : word[1], v[0], v[1]); glGetError(); continue; }
		if (!strcmp(word[0], "tell")) { printf("%s\n", glGetString(strtoul(word[1], NULL, 0))); continue; }
		int kind = !strcmp(word[0], "floats") ? 4 : !strcmp(word[0], "shorts") ? 2 : !strcmp(word[0], "bytes") ? 1 : !strcmp(word[0], "picture") ? 8 : 0;
		if (kind) {
			void *p = memalign(64, kind == 8 ? atoi(word[2]) * atoi(word[3]) * atoi(word[4]) : words * kind);

			if (kind == 8) for (int i = 0; i < atoi(word[2]) * atoi(word[3]) * atoi(word[4]); i++) ((uint8_t *)p)[i] = i * 7 + (i >> 8) * 13;
			else for (int i = 2; i < words; i++) if (kind == 4) ((float *)p)[i - 2] = strtof(word[i], NULL); else if (kind == 2) ((uint16_t *)p)[i - 2] = strtol(word[i], NULL, 0); else ((uint8_t *)p)[i - 2] = strtol(word[i], NULL, 0);
			snprintf(memory[memories].name, 24, "%s", word[1]); memory[memories++].at = p; continue;
		}
		void (*f)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) = find(word[0]);
		if (!f) { fprintf(stderr, "line %d: no %s\n", line, word[0]); return 1; }
		for (int i = 1; i < words && i < 11; i++) {
			if (word[i][0] == '@') a[i - 1] = (uint32_t)called(word[i] + 1);
			else if (strchr(word[i], '.')) { float x = strtof(word[i], NULL); memcpy(&a[i - 1], &x, 4); }
			else a[i - 1] = strtoul(word[i], NULL, 0);
		}
		f(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9]);
		uint32_t e = glGetError(); if (e) fprintf(stderr, "line %d: %s gives error %x\n", line, word[0], e);
	}
	glFinish(); fclose(out); return 0;
}
