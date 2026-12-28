/* The buffers of mainline/android/gralloc.c. Whoever gets one can map its file, which holds the picture and nothing else. */
#pragma once
#include <stdint.h>
#include <cutils/native_handle.h>

#define PICTURE_MAGIC 0xa5100
struct buffer {
	native_handle_t handle;	/* one file, INTS numbers */
	int fd;
	int magic, size, width, height, stride, format;	/* stride in pixels */
	uintptr_t at;	/* only valid in the process that set it */
};
#define INTS ((int)((sizeof(struct buffer) - sizeof(native_handle_t)) / sizeof(int) - 1))
/* YUV 4:2:0 has the full Y plane first, then U, then V, each with half the stride and half the height. YV12 has V before U. */
