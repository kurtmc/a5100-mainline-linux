/* How long does the graphics chip need for what Android draws? speed [ROUNDS] [NUMBER]: a picture of 640x360 points without a window. For each kind of drawing it prints the time the processor needs to
 * prepare one and the time until the chip has finished it. On a PC: EGL_PLATFORM=surfaceless. NUMBER picks one kind (tools/gpu/replay.py --speed gives those to the real chip). */
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { W = 640, H = 360 };
static double ms(clockid_t c) { struct timespec t; clock_gettime(c, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static GLuint shader(GLenum type, const char *text)
{
	GLuint s = glCreateShader(type); GLint ok; char log[2000]; const char *all[] = { type == GL_FRAGMENT_SHADER ? "precision mediump float;\n" : "", text };
	glShaderSource(s, 2, all, NULL); glCompileShader(s); glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) { glGetShaderInfoLog(s, sizeof log, NULL, log); printf("%s\n%s\n", text, log); exit(1); }
	return s;
}
static void program(const char *fs)
{
	GLuint p = glCreateProgram(); GLint ok;
	glAttachShader(p, shader(GL_VERTEX_SHADER, "attribute vec2 p; attribute vec2 a; varying vec2 v; void main() { gl_Position = vec4(p, 0., 1.); v = a; }")); glAttachShader(p, shader(GL_FRAGMENT_SHADER, fs));
	glBindAttribLocation(p, 0, "p"); glBindAttribLocation(p, 1, "a"); glLinkProgram(p); glGetProgramiv(p, GL_LINK_STATUS, &ok); if (!ok) { printf("not linked\n"); exit(1); }
	glUseProgram(p);
}
static void texture(int w, int h, GLenum format, int size, GLenum filter)
{
	GLuint t; unsigned char *d = malloc(w * h * size); for (int i = 0; i < w * h * size; i++) d[i] = i * 7;
	glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glTexImage2D(GL_TEXTURE_2D, 0, format, w, h, 0, format, GL_UNSIGNED_BYTE, d); free(d);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}
static const float all[] = { -1, -1, 0, 0, 1, -1, 1, 0, -1, 1, 0, 1, 1, 1, 1, 1 };
static void quad(void) { glVertexAttribPointer(0, 2, GL_FLOAT, 0, 16, all); glVertexAttribPointer(1, 2, GL_FLOAT, 0, 16, all + 2); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }

/* 600 letters of 10x14 points in one draw, 40 in a line */
static float letters[600 * 4 * 4]; static GLushort numbers[600 * 6];
static void letters_make(void)
{
	for (int i = 0; i < 600; i++) for (int k = 0; k < 4; k++) {
		float *f = letters + (i * 4 + k) * 4, x = i % 40 * 16 + (k & 1) * 10, y = i / 40 * 24 + (k >> 1) * 14; static const GLushort n[] = { 0, 1, 2, 2, 1, 3 };
		f[0] = x / W * 2 - 1; f[1] = y / H * 2 - 1; f[2] = (i % 32 * 16 + (k & 1) * 10) / 512.f; f[3] = (i / 32 * 16 + (k >> 1) * 14) / 512.f;
		for (int j = 0; j < 6; j++) numbers[i * 6 + j] = i * 4 + n[j];
	}
}
static void text(void) { glVertexAttribPointer(0, 2, GL_FLOAT, 0, 16, letters); glVertexAttribPointer(1, 2, GL_FLOAT, 0, 16, letters + 2); glDrawElements(GL_TRIANGLES, 3600, GL_UNSIGNED_SHORT, numbers); }
static void text_apart(void) { glVertexAttribPointer(0, 2, GL_FLOAT, 0, 16, letters); glVertexAttribPointer(1, 2, GL_FLOAT, 0, 16, letters + 2); for (int i = 0; i < 100; i++) glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, numbers + 36 * i); }
static void nothing(void) { glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 8, 8); quad(); glDisable(GL_SCISSOR_TEST); }
static void clear(void) { glClearColor(.1f, .2f, .3f, 1); glClear(GL_COLOR_BUFFER_BIT); }
static void upload(void) { static unsigned char d[W * H * 4]; glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, d); quad(); }
static void read_back(void) { static unsigned char d[W * H * 4]; quad(); glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, d); }

#define V "varying vec2 v; uniform sampler2D s; "
static const struct { const char *name, *fs; int texture, blend; void (*draw)(void); } kinds[] = {
	{ "8x8 points", V "void main() { gl_FragColor = vec4(1.); }", 0, 0, nothing },
	{ "clear", V "void main() { gl_FragColor = vec4(1.); }", 0, 0, clear },
	{ "one colour", V "void main() { gl_FragColor = vec4(.1, .5, .9, 1.); }", 0, 0, quad },
	{ "one colour, blended", V "void main() { gl_FragColor = vec4(.1, .2, .3, .5); }", 0, 1, quad },
	{ "texture 640x360", V "void main() { gl_FragColor = texture2D(s, v); }", 1, 0, quad },
	{ "the same, blended", V "void main() { gl_FragColor = texture2D(s, v); }", 1, 1, quad },
	{ "the same, smooth", V "void main() { gl_FragColor = texture2D(s, v); }", 2, 1, quad },
	{ "gradient", V "void main() { gl_FragColor = mix(vec4(.1, .2, .3, 1.), vec4(.9, .8, .7, 1.), clamp(v.y, 0., 1.)); }", 0, 0, quad },
	{ "rounded corners", V "void main() { vec2 d = max(abs(v - .5) * vec2(640., 360.) - vec2(300., 160.), 0.); gl_FragColor = vec4(.1, .5, .9, 1.) * clamp(20.5 - length(d), 0., 1.); }", 0, 1, quad },
	{ "20 instructions", V "void main() { vec4 c = v.xyxy; c = c * c.yzwx + .1; c = c * c.yzwx + .1; c = c * c.yzwx + .1; c = c * c.yzwx + .1; c = c * c.yzwx + .1; c = c * c.yzwx + .1; c = c * c.yzwx + .1; c = c * c.yzwx + .1; c = c * c.yzwx + .1; c = c * c.yzwx + .1; gl_FragColor = c; }", 0, 0, quad },
	{ "600 letters", V "void main() { gl_FragColor = vec4(1.) * texture2D(s, v).a; }", 3, 1, text },
	{ "in 100 draws", V "void main() { gl_FragColor = vec4(1.) * texture2D(s, v).a; }", 3, 1, text_apart },
	{ "new texture 640x360", V "void main() { gl_FragColor = texture2D(s, v); }", 1, 0, upload },
	{ "read 640x360 back", V "void main() { gl_FragColor = vec4(.1, .5, .9, 1.); }", 0, 0, read_back },
};

int main(int argc, char **argv)
{
	static const EGLint want[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE }, version[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE }, size[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
	EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY); EGLConfig config; EGLint n; EGLContext c; EGLSurface surface; GLuint f, t; int rounds = argc > 1 ? atoi(argv[1]) : 20;
	if (!eglInitialize(d, NULL, NULL) || !eglBindAPI(EGL_OPENGL_ES_API) || !eglChooseConfig(d, want, &config, 1, &n) || !n) return printf("no display: %x\n", eglGetError()), 1;
	c = eglCreateContext(d, config, EGL_NO_CONTEXT, version); surface = eglCreatePbufferSurface(d, config, size);
	if (!eglMakeCurrent(d, surface, surface, c)) return printf("no context: %x\n", eglGetError()), 1;
	printf("%s, %s\n%-22s %10s %10s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION), "ms for one", "processor", "all");
	glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glGenFramebuffers(1, &f); glBindFramebuffer(GL_FRAMEBUFFER, f); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0); glViewport(0, 0, W, H); letters_make();
	glEnableVertexAttribArray(0); glEnableVertexAttribArray(1); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	for (unsigned k = 0; k < sizeof kinds / sizeof *kinds; k++) {
		double cpu, wall;
		if (argc > 2 && atoi(argv[2]) != (int)k) continue;
		program(kinds[k].fs); if (kinds[k].blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
		if (kinds[k].texture == 3) texture(512, 512, GL_ALPHA, 1, GL_NEAREST); else if (kinds[k].texture) texture(W, H, GL_RGBA, 4, kinds[k].texture == 2 ? GL_LINEAR : GL_NEAREST);
		kinds[k].draw(); glFinish(); cpu = ms(CLOCK_PROCESS_CPUTIME_ID); wall = ms(CLOCK_MONOTONIC);
		for (int i = 0; i < rounds; i++) { kinds[k].draw(); glFlush(); }
		cpu = ms(CLOCK_PROCESS_CPUTIME_ID) - cpu; glFinish(); wall = ms(CLOCK_MONOTONIC) - wall;
		printf("%-22s %10.3f %10.3f%s\n", kinds[k].name, cpu / rounds, wall / rounds, glGetError() ? "  ERROR" : ""); fflush(stdout);
	}
	return 0;
}
