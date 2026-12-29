/* The buffers of mainline/android/gralloc.c. Whoever gets one can map its file, which holds the picture and nothing else. */
#pragma once
#include <errno.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <linux/dma-buf.h>
#include <cutils/native_handle.h>

#define PICTURE_MAGIC 0xa5100
struct buffer {
	native_handle_t handle;	/* one file, INTS numbers */
	int fd;
	int magic, size, width, height, stride, format;	/* stride in pixels */
	int chip;	/* memory of the graphics chip, which does not see the processor's caches: see picture_sync() */
	int locked;	/* DMA_BUF_SYNC_READ and _WRITE between lock and unlock. Only valid in the process that set it, like the next one. */
	uintptr_t at;
};
#define INTS ((int)((sizeof(struct buffer) - sizeof(native_handle_t)) / sizeof(int) - 1))
/* YUV 4:2:0 has the full Y plane first, then U, then V, each with half the stride and half the height. YV12 has V before U. */

/* Before the processor uses a picture (DMA_BUF_SYNC_START) and afterwards (DMA_BUF_SYNC_END), with DMA_BUF_SYNC_READ and _WRITE */
static inline void picture_sync(const struct buffer *b, unsigned int how)
{
	struct dma_buf_sync sync = { how };

	if (b->chip)
		while (ioctl(b->fd, DMA_BUF_IOCTL_SYNC, &sync) && (errno == EINTR || errno == EAGAIN)) ;
}
