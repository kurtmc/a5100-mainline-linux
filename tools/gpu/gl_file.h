/* What record_gl.c writes and play_gl.c reads. gl_ids.h (made by gl_calls.py) has the numbers of the functions of OpenGL ES, and these come after them. */
#pragma once
#include "gl_ids.h"
#define NONE 0xffffffffu	/* instead of a length: no data */
enum { ID_eglMakeCurrent = ID_GL, ID_eglSwapBuffers, ID_eglSwapBuffersWithDamageKHR, ID_eglQuerySurface, ID_eglCreateImageKHR, ID_eglDestroyImageKHR, ID_eglCreateSyncKHR, ID_eglDestroySyncKHR, ID_eglDupNativeFenceFDANDROID,
	ID_eglWaitSyncKHR, ID_eglClientWaitSyncKHR, ID_ALL };
static const char *const egl_names[] = { "eglMakeCurrent", "eglSwapBuffers", "eglSwapBuffersWithDamageKHR", "eglQuerySurface", "eglCreateImageKHR", "eglDestroyImageKHR", "eglCreateSyncKHR", "eglDestroySyncKHR", "eglDupNativeFenceFDANDROID",
	"eglWaitSyncKHR", "eglClientWaitSyncKHR" };
