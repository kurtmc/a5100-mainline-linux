/* Draws small scenes with OpenGL ES 2.0 and writes each as a picture: es2test FOLDER [SCENE]. tools/gpu/es2test.py compares two drivers. */
#define EGL_EGLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 96, H = 64 };
static const char *folder, *only, *scene;
static GLuint fbo, depth, target;
static int failed;

static GLuint shader(GLenum type, const char *text)
{
	GLuint s = glCreateShader(type); GLint ok; char log[4000];
	const char *parts[] = { type == GL_FRAGMENT_SHADER ? "precision highp float;\n" : "", text };
	glShaderSource(s, 2, parts, NULL); glCompileShader(s); glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) { glGetShaderInfoLog(s, sizeof log, NULL, log); printf("%s: %s\n%s\n", scene, log, text); failed = 1; }
	return s;
}

static GLuint program(const char *vs, const char *fs)
{
	GLuint p = glCreateProgram(); GLint ok; char log[4000];
	glAttachShader(p, shader(GL_VERTEX_SHADER, vs)); glAttachShader(p, shader(GL_FRAGMENT_SHADER, fs));
	glBindAttribLocation(p, 0, "p"); glBindAttribLocation(p, 1, "a"); glBindAttribLocation(p, 2, "b"); glLinkProgram(p); glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) { glGetProgramInfoLog(p, sizeof log, NULL, log); printf("%s: %s\n", scene, log); failed = 1; }
	glUseProgram(p);
	return p;
}

static void attribute(int n, int size, const float *v) { glBindBuffer(GL_ARRAY_BUFFER, 0); glEnableVertexAttribArray(n); glVertexAttribPointer(n, size, GL_FLOAT, 0, 0, v); }
static const float square[] = { -1, -1, 1, -1, -1, 1, 1, 1 }, corners[] = { 0, 0, 1, 0, 0, 1, 1, 1 };
static const float tri[] = { -.9f, -.8f, .8f, -.7f, .1f, .9f }, rgb[] = { 1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1 };
static void quad(void) { attribute(0, 2, square); attribute(1, 2, corners); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }
#define PLAIN "attribute vec4 p; attribute vec4 a; varying vec4 v; void main() { gl_Position = p; v = a; }"
#define SHOW "varying vec4 v; void main() { gl_FragColor = v; }"
/* A formula of the place t, from 0 to 1 */
static void formula(const char *text)
{
	char fs[2000]; snprintf(fs, sizeof fs, "varying vec4 v; uniform vec4 u; void main() { vec2 t = v.xy; vec4 c = vec4(0., 0., 0., 1.); %s gl_FragColor = c; }", text);
	glUniform4f(glGetUniformLocation(program(PLAIN, fs), "u"), .25f, .5f, .75f, 1); quad();
}

static GLuint texture(int w, int h, GLenum format, GLenum type, int size, GLenum filter, GLenum wrap)
{
	GLuint t; unsigned char *d = malloc(w * h * size + 64); glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	for (int i = 0; i < w * h * size; i++) d[i] = i * 37 + (i >> 4) * 11;
	glTexImage2D(GL_TEXTURE_2D, 0, format, w, h, 0, format, type, d); free(d);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter == GL_NEAREST ? GL_NEAREST : GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
	return t;
}
#define TEXTURED(scale) program(PLAIN, "varying vec4 v; uniform sampler2D s; void main() { gl_FragColor = texture2D(s, v.xy * " scale "); }")

/* --- Scenes --- */

static void clear(void) { glClearColor(.2f, .4f, .6f, .8f); glClear(GL_COLOR_BUFFER_BIT); }
static void clear_part(void) { glEnable(GL_SCISSOR_TEST); glScissor(11, 7, 41, 33); glClearColor(1, .5f, 0, 1); glClear(GL_COLOR_BUFFER_BIT); }
static void clear_mask(void) { glColorMask(1, 0, 1, 0); glClearColor(1, 1, .5f, .5f); glClear(GL_COLOR_BUFFER_BIT); }
static void triangle(void) { program(PLAIN, SHOW); attribute(0, 2, tri); attribute(1, 4, rgb); glDrawArrays(GL_TRIANGLES, 0, 3); }
static void view(void) { program(PLAIN, SHOW); glViewport(13, 9, 57, 39); attribute(0, 2, tri); attribute(1, 4, rgb); glDrawArrays(GL_TRIANGLES, 0, 3); }
static void view_outside(void) { program(PLAIN, SHOW); glViewport(30, 20, 120, 90); attribute(0, 2, tri); attribute(1, 4, rgb); glDrawArrays(GL_TRIANGLES, 0, 3); }
static void scissor(void) { glEnable(GL_SCISSOR_TEST); glScissor(21, 13, 37, 29); triangle(); }
static void cull(void) { glEnable(GL_CULL_FACE); triangle(); static const float back[] = { -.9f, .9f, -.2f, .9f, -.9f, .1f }; attribute(0, 2, back); glDrawArrays(GL_TRIANGLES, 0, 3); }
static void cull_front(void) { glEnable(GL_CULL_FACE); glCullFace(GL_FRONT); static const float back[] = { -.9f, .9f, -.2f, .9f, -.9f, .1f }; triangle(); attribute(0, 2, back); glDrawArrays(GL_TRIANGLES, 0, 3); }
static void same_value(void) { program(PLAIN, SHOW); attribute(0, 2, tri); glDisableVertexAttribArray(1); glVertexAttrib4f(1, .1f, .7f, .3f, 1); glDrawArrays(GL_TRIANGLES, 0, 3); }
static void perspective(void)
{
	static const float p[] = { -1, -1, 0, 1, 2, -2, 0, 2, -1, 1, 0, 1, 3, 3, 0, 3 };
	program(PLAIN, "varying vec4 v; void main() { vec2 q = floor(v.xy * 8.); gl_FragColor = vec4(v.xy, mod(q.x + q.y, 2.), 1.); }"); attribute(0, 4, p); attribute(1, 2, corners); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
static void clipped(void)
{
	static const float p[] = { -1, -1, -3, 1, 1, -1, 0, 1, 0, 1, 3, 1 }; program(PLAIN, SHOW); attribute(0, 4, p); attribute(1, 4, rgb); glDrawArrays(GL_TRIANGLES, 0, 3);
}
static void vertex_types(void)
{
	static const struct { short p[2]; unsigned char c[4]; } v[] = { { { -30000, -30000 }, { 255, 0, 128, 255 } }, { { 30000, -20000 }, { 0, 255, 0, 255 } }, { { 0, 30000 }, { 64, 64, 255, 255 } } }; GLuint b;
	program(PLAIN, SHOW); glGenBuffers(1, &b); glBindBuffer(GL_ARRAY_BUFFER, b); glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW);
	glEnableVertexAttribArray(0); glEnableVertexAttribArray(1); glVertexAttribPointer(0, 2, GL_SHORT, 1, sizeof *v, 0); glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, 1, sizeof *v, (void *)4); glDrawArrays(GL_TRIANGLES, 0, 3);
}
static void odd_types(void)
{
	static const signed char p[] = { -100, -100, 100, -90, 5, 100 }; static const unsigned short c[] = { 65535, 0, 0, 0, 65535, 0, 0, 0, 65535 };
	program(PLAIN, SHOW); glBindBuffer(GL_ARRAY_BUFFER, 0); glEnableVertexAttribArray(0); glEnableVertexAttribArray(1); glVertexAttribPointer(0, 2, GL_BYTE, 1, 2, p); glVertexAttribPointer(1, 3, GL_UNSIGNED_SHORT, 1, 6, c); glDrawArrays(GL_TRIANGLES, 0, 3);
}
static void far_apart(void)
{
	static float v[3 * 100]; for (int i = 0; i < 3; i++) { memcpy(v + 100 * i, tri + 2 * i, 8); memcpy(v + 100 * i + 50, rgb + 4 * i, 16); }
	program(PLAIN, SHOW); attribute(0, 2, v); attribute(1, 4, v); glVertexAttribPointer(0, 2, GL_FLOAT, 0, 400, v); glVertexAttribPointer(1, 4, GL_FLOAT, 0, 400, v + 50); glDrawArrays(GL_TRIANGLES, 0, 3);
}
static void indexed(void) { static const unsigned short i[] = { 0, 1, 3, 0, 3, 2 }; formula("c.rg = t;"); glClear(GL_COLOR_BUFFER_BIT); glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, i); }
static void indexed_8(void) { static const unsigned char i[] = { 0, 1, 3 }; formula("c.rg = t;"); glClear(GL_COLOR_BUFFER_BIT); glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_BYTE, i); }
static void indexed_32(void) { static const unsigned i[] = { 1, 3, 2 }; formula("c.rg = t;"); glClear(GL_COLOR_BUFFER_BIT); glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_INT, i); }
static void indexed_buffer(void)
{
	static const unsigned short i[] = { 9, 0, 1, 3, 0, 3, 2 }; GLuint b; formula("c.rg = t;"); glClear(GL_COLOR_BUFFER_BIT); glGenBuffers(1, &b); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof i, i, GL_STATIC_DRAW);
	glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, (void *)2); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}
static void fan(void) { float p[20] = { 0, 0 }, c[40]; for (int i = 0; i < 9; i++) { p[2 + 2 * i] = .9f * cosf(i * .7854f); p[3 + 2 * i] = .9f * sinf(i * .7854f); } for (int i = 0; i < 40; i++) c[i] = i % 4 == 3 ? 1 : (i * 7 % 10) / 10.f; program(PLAIN, SHOW); attribute(0, 2, p); attribute(1, 4, c); glDrawArrays(GL_TRIANGLE_FAN, 0, 10); }
static void blend(void) { triangle(); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); formula("c = vec4(t, .5, t.x);"); }
static void blend_other(void) { triangle(); glEnable(GL_BLEND); glBlendColor(.2f, .4f, .6f, .8f); glBlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD); glBlendFuncSeparate(GL_CONSTANT_COLOR, GL_ONE, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); formula("c = vec4(t, .5, t.x);"); }
static void masked(void) { glColorMask(0, 1, 0, 1); formula("c = vec4(t, .5, t.x);"); }
static void depths(void)
{
	static const float a[] = { -.9f, -.9f, -.8f, .9f, -.9f, .2f, 0, .9f, .5f }, b[] = { -.9f, .7f, .6f, .9f, .7f, -.7f, 0, -.9f, 0 };
	glEnable(GL_DEPTH_TEST); program(PLAIN, SHOW); attribute(0, 3, a); attribute(1, 4, rgb); glDrawArrays(GL_TRIANGLES, 0, 3); glDisableVertexAttribArray(1); glVertexAttrib4f(1, 1, 1, 0, 1); attribute(0, 3, b); glDrawArrays(GL_TRIANGLES, 0, 3);
}
static void stencils(void)
{
	glEnable(GL_STENCIL_TEST); glStencilFunc(GL_ALWAYS, 5, 255); glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE); triangle(); glStencilFunc(GL_NOTEQUAL, 5, 255); glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP); formula("c = vec4(t, .5, 1.);");
}
static void nearest(void) { texture(16, 8, GL_RGBA, GL_UNSIGNED_BYTE, 4, GL_NEAREST, GL_REPEAT); TEXTURED("1.9"); quad(); }
static void smooth(void) { texture(16, 8, GL_RGBA, GL_UNSIGNED_BYTE, 4, GL_LINEAR, GL_REPEAT); TEXTURED("1.9"); quad(); }
static void mirror(void) { texture(16, 8, GL_RGBA, GL_UNSIGNED_BYTE, 4, GL_LINEAR, GL_MIRRORED_REPEAT); TEXTURED("2.9"); quad(); }
static void odd_size(void) { texture(13, 21, GL_RGBA, GL_UNSIGNED_BYTE, 4, GL_LINEAR, GL_CLAMP_TO_EDGE); TEXTURED("1.1"); quad(); }
static void format_rgb(void) { texture(16, 8, GL_RGB, GL_UNSIGNED_BYTE, 3, GL_NEAREST, GL_REPEAT); TEXTURED("1.0"); quad(); }
static void format_565(void) { texture(16, 8, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, 2, GL_NEAREST, GL_REPEAT); TEXTURED("1.0"); quad(); }
static void format_4444(void) { texture(16, 8, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, 2, GL_NEAREST, GL_REPEAT); TEXTURED("1.0"); quad(); }
static void format_5551(void) { texture(16, 8, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, 2, GL_NEAREST, GL_REPEAT); TEXTURED("1.0"); quad(); }
static void format_a(void) { texture(16, 8, GL_ALPHA, GL_UNSIGNED_BYTE, 1, GL_LINEAR, GL_REPEAT); TEXTURED("1.0"); quad(); }
static void format_l(void) { texture(16, 8, GL_LUMINANCE, GL_UNSIGNED_BYTE, 1, GL_LINEAR, GL_REPEAT); TEXTURED("1.0"); quad(); }
static void format_la(void) { texture(16, 8, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, 2, GL_LINEAR, GL_REPEAT); TEXTURED("1.0"); quad(); }
static void smaller(void) { texture(64, 64, GL_RGBA, GL_UNSIGNED_BYTE, 4, GL_LINEAR_MIPMAP_NEAREST, GL_REPEAT); glGenerateMipmap(GL_TEXTURE_2D); TEXTURED("3.0"); quad(); }
static void part_of_texture(void) { unsigned d[15]; for (int i = 0; i < 15; i++) d[i] = 0xff0000ff + i * 0x1100; texture(16, 8, GL_RGBA, GL_UNSIGNED_BYTE, 4, GL_NEAREST, GL_REPEAT); TEXTURED("1.0"); quad(); glTexSubImage2D(GL_TEXTURE_2D, 0, 3, 2, 5, 3, GL_RGBA, GL_UNSIGNED_BYTE, d); quad(); }
static void two_textures(void)
{
	GLuint p; texture(16, 8, GL_RGBA, GL_UNSIGNED_BYTE, 4, GL_LINEAR, GL_REPEAT); glActiveTexture(GL_TEXTURE1); texture(8, 8, GL_ALPHA, GL_UNSIGNED_BYTE, 1, GL_NEAREST, GL_REPEAT); glActiveTexture(GL_TEXTURE0);
	p = program(PLAIN, "varying vec4 v; uniform sampler2D s, q; void main() { gl_FragColor = texture2D(s, v.xy) * texture2D(q, v.yx).a; }"); glUniform1i(glGetUniformLocation(p, "s"), 0); glUniform1i(glGetUniformLocation(p, "q"), 1); quad();
}
/* Small pictures as a program has for its symbols: each new, or all in the same texture, or the old one deleted. Every one has its own colour and shape. */
static void symbols(void)
{
	static uint8_t p[32 * 32 * 4]; GLuint t = 0; program("attribute vec4 p; attribute vec4 a; varying vec2 v; void main() { gl_Position = p; v = a.xy + .008; }", "varying vec2 v; uniform sampler2D s; void main() { gl_FragColor = texture2D(s, v); }");
	for (int n = 0; n < 24; n++) {
		float x = -1 + n % 6 / 3.f, y = -1 + n / 6 / 2.f, at[] = { x, y, x + 1 / 3.f, y, x, y + .5f, x + 1 / 3.f, y + .5f };
		for (int i = 0; i < 32 * 32; i++) { int dx = i % 32 - 16, dy = i / 32 - 16, in = n % 3 == 0 ? dx * dx + dy * dy < 200 : n % 3 == 1 ? abs(dx) < 11 && abs(dy) < 11 : abs(dy) < 16 + dx; p[4 * i] = in ? 255 - n * 5 : 0; p[4 * i + 1] = in ? n * 10 : 40; p[4 * i + 2] = i / 32 * 8; p[4 * i + 3] = 255; }
		if (n < 8 || n >= 16) {
			if (n >= 16) glDeleteTextures(1, &t);
			glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		}
		else glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 32, 32, GL_RGBA, GL_UNSIGNED_BYTE, p);
		attribute(0, 2, at); attribute(1, 2, corners); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		if (n % 5 == 4) glFlush();
	}
}
/* A question of one's own: OWN='c = texture2D(q, v.yx);' es2test FOLDER own. v is the place, s and q are the two textures, u is .25 .5 .75 1. */
static void own(void)
{
	char fs[4000]; const char *text = getenv("OWN"); GLuint p; texture(16, 8, GL_RGBA, GL_UNSIGNED_BYTE, 4, GL_LINEAR, GL_REPEAT); glActiveTexture(GL_TEXTURE1); texture(8, 8, GL_ALPHA, GL_UNSIGNED_BYTE, 1, GL_NEAREST, GL_REPEAT); glActiveTexture(GL_TEXTURE0);
	snprintf(fs, sizeof fs, "varying vec4 v; uniform vec4 u; uniform sampler2D s, q; void main() { vec4 c = vec4(0., 0., 0., 1.); %s gl_FragColor = c; }", text ? text : "c.rg = v.xy;");
	p = program(PLAIN, fs); glUniform4f(glGetUniformLocation(p, "u"), .25f, .5f, .75f, 1); glUniform1i(glGetUniformLocation(p, "s"), 0); glUniform1i(glGetUniformLocation(p, "q"), 1); quad();
}
static void place_from_texture(void) { texture(16, 8, GL_RGBA, GL_UNSIGNED_BYTE, 4, GL_LINEAR, GL_REPEAT); program(PLAIN, "varying vec4 v; uniform sampler2D s; void main() { gl_FragColor = texture2D(s, texture2D(s, v.xy).xy * .5 + v.xy); }"); quad(); }
static void projected(void) { texture(16, 8, GL_RGBA, GL_UNSIGNED_BYTE, 4, GL_LINEAR, GL_REPEAT); program(PLAIN, "varying vec4 v; uniform sampler2D s; void main() { gl_FragColor = texture2DProj(s, vec3(v.xy, 1. + v.x)); }"); quad(); }
static void to_texture(void)
{
	GLuint t, f; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 40, 24, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glGenFramebuffers(1, &f); glBindFramebuffer(GL_FRAMEBUFFER, f); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0); glViewport(0, 0, 40, 24); glClearColor(0, 0, .5f, 1); glClear(GL_COLOR_BUFFER_BIT); triangle();
	glBindFramebuffer(GL_FRAMEBUFFER, fbo); glViewport(0, 0, W, H); TEXTURED("1.0"); quad();
}
/* 16 bits for a point. Only colours that 4 bits can hold, as others are rounded in different ways. */
static void to_16_bits(void)
{
	GLuint t, f;

	glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 48, 24, 0, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glGenFramebuffers(1, &f); glBindFramebuffer(GL_FRAMEBUFFER, f); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0); glViewport(0, 0, 48, 24); glDisable(GL_DITHER);
	glClearColor(.2f, .4f, .6f, 1); glClear(GL_COLOR_BUFFER_BIT); glEnable(GL_SCISSOR_TEST); glScissor(5, 3, 20, 11); formula("c = vec4(.8, .2, .4, 1.);");
	glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE); glScissor(17, 9, 27, 13); formula("c = vec4(.2, .2, 0., 0.);"); glDisable(GL_BLEND);
	glColorMask(0, 1, 0, 0); glScissor(1, 18, 9, 5); formula("c = vec4(1.);"); glColorMask(1, 1, 1, 1); glDisable(GL_SCISSOR_TEST);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo); glViewport(0, 0, W, H); TEXTURED("1.0"); quad();
}
static void copied(void) { triangle(); GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 20, 8, 32, 32, 0); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST); TEXTURED("1.0"); quad(); }
static void arithmetic(void) { formula("c.rgb = vec3(t.x * t.y, t.x + t.y * u.x, max(t.x, t.y) - min(t.x, u.y));"); }
static void divided(void) { formula("c.rgb = vec3(t.x / (t.y + .5), sqrt(t.x), inversesqrt(t.y + 1.));"); }
static void powers(void) { formula("c.rgb = vec3(pow(t.x, 2.2), exp2(-3. * t.y), log2(t.x + 1.));"); }
static void stepped(void) { formula("c.rgb = vec3(floor(t.x * 5.) / 5., fract(t.y * 3.), ceil(t.x * 4.) / 5.);"); }
static void waves(void) { formula("c.rgb = vec3(sin(t.x * 9.) * .5 + .5, cos(t.y * 12.) * .5 + .5, sin(t.x * t.y * 20.) * .5 + .5);"); }
static void signs(void) { formula("vec2 s = t - .5; c.rgb = vec3(abs(s.x) * 2., sign(s.y) * .5 + .5, clamp(s.x * 3., 0., 1.));"); }
static void chosen(void) { formula("if (t.x < .3) c.rgb = vec3(1., t.y, 0.); else if (t.y > .6) c.rgb = vec3(0., t.x, 1.); else c.rgb = t.x > t.y ? vec3(.5) : vec3(.2, .8, t.x);"); }
static void compared(void) { formula("c.r = float(t.x < .5 && t.y < .5); c.g = float(t.x >= .25 || t.y == 0.); c.b = float(any(greaterThan(t, vec2(.7))));"); }
static void repeated(void) { formula("float s = 0.; for (int i = 0; i < 6; i++) { s += t.x * float(i) * .05; if (i == 3) s *= t.y; } c.rgb = vec3(s, s * s, 1. - s);"); }
static void lengths(void) { formula("vec3 q = vec3(t, .3); c.rgb = normalize(q) * dot(q, u.xyz) + vec3(length(t - .5), 0., distance(t, u.xy));"); }
static void mixes(void) { formula("c = mix(vec4(t, 0., 1.), u, smoothstep(.2, .8, t.x));"); }
static void thrown_away(void) { formula("if (length(t - .5) > .4) discard; c.rg = t;"); }
static void on_screen(void) { formula("c.rgb = vec3(gl_FragCoord.xy / vec2(96., 64.), fract(gl_FragCoord.x * .125));"); }
static void many_values(void) { formula("vec4 a = v * 1.1, b = v.yxzw * u, d = a * b, e = a + b, f = d * e, g = f + a, h = g * b, i = h + d, j = i * e, k = j + f, l = k * g, m = l + h, n = m * i, o = n + j; c.rgb = (a + b * d + e * f + g * h + i * j + k * l + m * n + o).xyz * .1;"); }
static void array(void)
{
	static const float list[] = { 1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1, 1, 1, 0, 1 }; static const float which[] = { 0, 1, 2 };
	GLuint p = program("attribute vec4 p; attribute float a; uniform vec4 list[4]; varying vec4 v; void main() { gl_Position = p; v = list[int(a)] * .8; }", SHOW); glUniform4fv(glGetUniformLocation(p, "list"), 4, list); attribute(0, 2, tri); attribute(1, 1, which); glDrawArrays(GL_TRIANGLES, 0, 3);
}
static void matrix(void)
{
	static const float m[] = { .7f, .3f, 0, 0, -.3f, .7f, 0, 0, 0, 0, 1, 0, .1f, -.1f, 0, 1 }, n[] = { 0, 1, 0, 0, 0, 1, 1, 0, 0 };
	GLuint p = program("attribute vec4 p; attribute vec4 a; uniform mat4 m; uniform mat3 n; varying vec4 v; void main() { gl_Position = m * p; v = vec4(n * a.xyz, 1.); }", SHOW); glUniformMatrix4fv(glGetUniformLocation(p, "m"), 1, 0, m); glUniformMatrix3fv(glGetUniformLocation(p, "n"), 1, 0, n); attribute(0, 2, tri); attribute(1, 4, rgb); glDrawArrays(GL_TRIANGLES, 0, 3);
}
static void many_varyings(void)
{
	program("attribute vec4 p, a, b; varying vec4 v0, v1, v2, v3; varying vec2 v4; varying float v5; void main() { gl_Position = p; v0 = a; v1 = a.yzxw; v2 = b; v3 = a * .5 + b * .5; v4 = b.xy; v5 = p.x; }",
		"varying vec4 v0, v1, v2, v3; varying vec2 v4; varying float v5; void main() { gl_FragColor = vec4((v0 * v2 + v1 * v3).rgb * .5 + vec3(v4, v5) * .4, 1.); }"); attribute(0, 2, tri); attribute(1, 4, rgb); attribute(2, 2, corners); glDrawArrays(GL_TRIANGLES, 0, 3); glDisableVertexAttribArray(2);
}
/* As Skia does it: the arrays move along a buffer before each drawing. On the left with buffers, on the right the same without them, where Mesa takes another way. */
static void moved(void)
{
	static struct { float p[2]; unsigned char c[4]; } v[24]; static unsigned char out[2][W * H * 4 / 2]; GLuint b[2];
	program(PLAIN, SHOW);
	for (int i = 0; i < 24; i++) { int k = i / 3; v[i].p[0] = -.9f + k % 3 * .6f + (i % 3 == 1) * .5f; v[i].p[1] = -.9f + k / 3 * .6f + (i % 3 == 2) * .5f; for (int c = 0; c < 4; c++) v[i].c[c] = c == 3 ? 255 : i * 70 + c * 90; }
	glGenBuffers(2, b); for (int i = 0; i < 2; i++) { glBindBuffer(GL_ARRAY_BUFFER, b[i]); glBufferData(GL_ARRAY_BUFFER, sizeof v / 2, v + 12 * i, GL_STATIC_DRAW); }
	glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
	for (int side = 0; side < 2; side++) {
		glViewport(side * W / 2, 0, W / 2, H);
		for (int k = 0; k < 8; k++) {
			const char *from = side ? (const char *)(v + 3 * k) : (const char *)(3 * (k % 4) * sizeof *v);
			glBindBuffer(GL_ARRAY_BUFFER, side ? 0 : b[k / 4]);
			if (k == 5) glDisableVertexAttribArray(1);	/* it moves while it is off */
			glVertexAttribPointer(0, 2, GL_FLOAT, 0, sizeof *v, from); glVertexAttribPointer(1, k == 2 ? 3 : 4, GL_UNSIGNED_BYTE, k != 6, sizeof *v, from + 8);
			if (k == 5) { glVertexAttrib4f(1, 0, 1, 1, 1); glDrawArrays(GL_TRIANGLES, 0, 3); glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, 1, sizeof *v, from + 8); }
			else glDrawArrays(GL_TRIANGLES, 0, 3);
			if (k == 5) glDrawArrays(GL_TRIANGLES, 0, 3);
		}
		glReadPixels(side * W / 2, 0, W / 2, H, GL_RGBA, GL_UNSIGNED_BYTE, out[side]);
	}
	if (memcmp(out[0], out[1], sizeof *out)) { printf("%s: the sides differ\n", scene); failed = 1; }
	glViewport(0, 0, W, H);
}
static void swapped(void) { program("attribute vec4 p, a, b; varying vec4 v, w; void main() { gl_Position = a; v = p; w = b; }", "varying vec4 v, w; void main() { gl_FragColor = vec4(v.xy * .5 + .5, w.x, 1.); }"); attribute(1, 2, tri); attribute(0, 2, corners); attribute(2, 2, corners); glDrawArrays(GL_TRIANGLES, 0, 3); glDisableVertexAttribArray(2); }
static void many_draws(void) { GLuint p = program("attribute vec4 p; uniform vec4 at; void main() { gl_Position = vec4(p.xy * .08 + at.xy, 0., 1.); }", "uniform vec4 u; void main() { gl_FragColor = u; }"); attribute(0, 2, square); for (int i = 0; i < 80; i++) { glUniform4f(glGetUniformLocation(p, "at"), (i % 10) * .2f - .9f, (i / 10) * .25f - .87f, 0, 0); glUniform4f(glGetUniformLocation(p, "u"), i % 3 * .5f, i % 5 * .25f, i % 7 / 6.f, 1); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); } }

#define SCENE(name) { #name, name }
static const struct { const char *name; void (*draw)(void); } scenes[] = {
	SCENE(clear), SCENE(clear_part), SCENE(clear_mask), SCENE(triangle), SCENE(view), SCENE(view_outside), SCENE(scissor), SCENE(cull), SCENE(cull_front), SCENE(same_value), SCENE(perspective), SCENE(clipped), SCENE(vertex_types), SCENE(odd_types), SCENE(far_apart),
	SCENE(indexed), SCENE(indexed_8), SCENE(indexed_32), SCENE(indexed_buffer), SCENE(fan), SCENE(blend), SCENE(blend_other), SCENE(masked), SCENE(depths), SCENE(stencils), SCENE(nearest), SCENE(smooth), SCENE(mirror), SCENE(odd_size), SCENE(format_rgb), SCENE(format_565), SCENE(format_4444),
	SCENE(format_5551), SCENE(format_a), SCENE(format_l), SCENE(format_la), SCENE(smaller), SCENE(part_of_texture), SCENE(two_textures), SCENE(place_from_texture), SCENE(projected), SCENE(to_texture), SCENE(to_16_bits), SCENE(copied), SCENE(arithmetic), SCENE(divided), SCENE(powers), SCENE(stepped), SCENE(waves),
	SCENE(signs), SCENE(chosen), SCENE(compared), SCENE(repeated), SCENE(lengths), SCENE(mixes), SCENE(thrown_away), SCENE(on_screen), SCENE(many_values), SCENE(array), SCENE(matrix), SCENE(many_varyings), SCENE(moved), SCENE(swapped), SCENE(many_draws), SCENE(symbols), SCENE(own),
};

int main(int argc, char **argv)
{
	EGLDisplay d = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL); EGLint n, major, minor; EGLConfig config; EGLContext c; static unsigned char out[W * H * 4];
	static const EGLint want[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE }, version[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	folder = argv[1]; only = argc > 2 ? argv[2] : NULL;
	if (argc < 2 || !eglInitialize(d, &major, &minor) || !eglBindAPI(EGL_OPENGL_ES_API) || !eglChooseConfig(d, want, &config, 1, &n) || !n) return printf("no display: %x\n", eglGetError()), 1;
	for (unsigned i = 0; i < sizeof scenes / sizeof *scenes; i++) {
		char name[500]; FILE *f; GLenum e;
		if (only && strcmp(only, scenes[i].name)) continue;
		scene = scenes[i].name; c = eglCreateContext(d, config, EGL_NO_CONTEXT, version);
		if (!c || !eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c)) return printf("no context: %x\n", eglGetError()), 1;
		if (!i || only) printf("%s, %s, %s\n", glGetString(GL_VENDOR), glGetString(GL_RENDERER), glGetString(GL_VERSION));
		glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo); glGenRenderbuffers(1, &target); glBindRenderbuffer(GL_RENDERBUFFER, target); glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8_OES, W, H); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, target);
		glGenRenderbuffers(1, &depth); glBindRenderbuffer(GL_RENDERBUFFER, depth); glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8_OES, W, H); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { printf("%s: buffers are not complete\n", scene); failed = 1; }
		glViewport(0, 0, W, H); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT); scenes[i].draw();
		glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, out);
		if ((e = glGetError())) { printf("%s: error %x\n", scene, e); failed = 1; }
		snprintf(name, sizeof name, "%s/%s.rgba", folder, scene); f = fopen(name, "wb"); if (!f) return perror(name), 1;
		fwrite(out, 1, sizeof out, f); fclose(f); fflush(stdout);
		eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroyContext(d, c);
	}
	eglTerminate(d);
	return failed;
}
