/*
 * Picture memory for Android. Every buffer is a file that each program maps: memory of the graphics chip for the formats it draws, if its driver is there, and a memfd for all others.
 * Takes the place of gralloc.default.so, which knows only RGB formats. Camera apps need two more: BLOB, the bytes of a JPEG file, and YUV 4:2:0.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <android/log.h>
#include <hardware/gralloc.h>
#include "../drivers/sugilite/sugilite_drm.h"
#include "picture_memory.h"

#define SAY(...) __android_log_print(ANDROID_LOG_ERROR, "gralloc", __VA_ARGS__)
#define EVEN(x, n) (((x) + (n) - 1) & ~((n) - 1))

static struct buffer *known(buffer_handle_t h)
{
	struct buffer *b = (struct buffer *)h;

	return h && h->version == sizeof(native_handle_t) && h->numFds == 1 && h->numInts == INTS && b->magic == PICTURE_MAGIC ? b : NULL;
}

/* Bytes for a pixel, or 0. YUV has 1 for each pixel of its first plane, and two planes with half the width and height behind it. */
static int bytes(int format)
{
	switch (format) {
	case HAL_PIXEL_FORMAT_RGBA_FP16: return 8;
	case HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED:	/* RGBA here, see mainline/android/camera */
	case HAL_PIXEL_FORMAT_RGBA_8888: case HAL_PIXEL_FORMAT_RGBX_8888: case HAL_PIXEL_FORMAT_BGRA_8888: case HAL_PIXEL_FORMAT_RGBA_1010102: return 4;
	case HAL_PIXEL_FORMAT_RGB_888: return 3;
	case HAL_PIXEL_FORMAT_RGB_565: case HAL_PIXEL_FORMAT_RAW16: return 2;
	case HAL_PIXEL_FORMAT_BLOB: case HAL_PIXEL_FORMAT_YCbCr_420_888: case HAL_PIXEL_FORMAT_YV12: return 1;
	}
	return 0;
}
/* The graphics chip, or -1 */
static int chip = -1;
static void find_chip(void)
{
	for (int i = 0; i < 4 && chip < 0; i++) {
		char name[16] = "", path[] = "/dev/dri/renderD128";
		struct drm_version v = { .name = name, .name_len = sizeof(name) - 1 };
		int fd;

		path[sizeof(path) - 2] += i;	/* the emulated machine has another one first */
		fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd >= 0 && !ioctl(fd, DRM_IOCTL_VERSION, &v) && !strcmp(name, "sugilite"))
			chip = fd;
		else if (fd >= 0)
			close(fd);
	}
}

/* Memory of the chip as a file, or -1. The file alone keeps the memory. */
static int chip_memory(int size)
{
	struct drm_sugilite_gem_new a = { .size = size, .flags = SUGILITE_BO_CACHED };
	struct drm_prime_handle p = { .flags = DRM_CLOEXEC | DRM_RDWR, .fd = -1 };

	if (ioctl(chip, DRM_IOCTL_SUGILITE_GEM_NEW, &a))
		return -1;
	p.handle = a.handle;
	if (ioctl(chip, DRM_IOCTL_PRIME_HANDLE_TO_FD, &p))
		p.fd = -1;
	ioctl(chip, DRM_IOCTL_GEM_CLOSE, &(struct drm_gem_close){ .handle = a.handle });
	return p.fd;
}

/* What the chip can draw, and what hwui and SurfaceFlinger can give it as a texture */
static int for_chip(int format)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;

	pthread_once(&once, find_chip);
	return chip >= 0 && (format == HAL_PIXEL_FORMAT_RGBA_8888 || format == HAL_PIXEL_FORMAT_RGBX_8888 || format == HAL_PIXEL_FORMAT_BGRA_8888 || format == HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED ||
		format == HAL_PIXEL_FORMAT_RGB_565);	/* the last one is from Android's old video player */
}

static int is_yuv(int format) { return format == HAL_PIXEL_FORMAT_YCbCr_420_888 || format == HAL_PIXEL_FORMAT_YV12; }

static int map(struct buffer *b)
{
	void *p = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, b->fd, 0);

	b->at = p == MAP_FAILED ? 0 : (uintptr_t)p;
	return b->at ? 0 : -errno;
}

static int allocate(alloc_device_t *device, int width, int height, int format, int usage, buffer_handle_t *handle, int *stride)
{
	int each = bytes(format), on_chip = for_chip(format), row = is_yuv(format) ? EVEN(width, 32) : on_chip ? EVEN(width, 16) : width, e;	/* the chip works in squares of 8x8 pixels, and copies them in pairs */
	int64_t size = (int64_t)row * (on_chip ? EVEN(height, 8) : height) * each;
	struct buffer *b;

	if (!each || width <= 0 || height <= 0)
		return -EINVAL;
	if (is_yuv(format))
		size += (int64_t)(row / 2) * ((height + 1) / 2) * 2;
	size = EVEN(size, 4096);
	if (size > 512 << 20)
		return -ENOMEM;
	b = calloc(1, sizeof(*b));
	if (!b)
		return -ENOMEM;
	b->handle = (native_handle_t){ sizeof(native_handle_t), 1, INTS };
	b->magic = PICTURE_MAGIC; b->size = size; b->width = width; b->height = height; b->stride = row; b->format = format;
	b->fd = on_chip ? chip_memory(size) : -1;
	b->chip = b->fd >= 0;
	if (!on_chip)	/* other memory instead of the chip's would end SurfaceFlinger, and then all of Android */
		b->fd = syscall(__NR_memfd_create, "picture", 1 /* MFD_CLOEXEC */);
	if (b->fd < 0 || (!b->chip && ftruncate(b->fd, size)) || (e = map(b))) {
		e = -errno;
		SAY("no memory for %dx%d, format %x: %s", width, height, format, strerror(errno));
		if (b->fd >= 0) close(b->fd);
		free(b);
		return e;
	}
	*handle = &b->handle;
	*stride = row;
	return 0;
}

static int unmap(gralloc_module_t const *module, buffer_handle_t h)
{
	struct buffer *b = known(h);

	if (!b)
		return -EINVAL;
	if (b->at)
		munmap((void *)b->at, b->size);
	b->at = 0;
	return 0;
}

static int release(alloc_device_t *device, buffer_handle_t h)
{
	struct buffer *b = known(h);

	if (!b)
		return -EINVAL;
	unmap(NULL, h);
	close(b->fd);
	free(b);
	return 0;
}

static int registered(gralloc_module_t const *module, buffer_handle_t h) { return known(h) ? map(known(h)) : -EINVAL; }

static int lock(gralloc_module_t const *module, buffer_handle_t h, int usage, int l, int t, int w, int height, void **at)
{
	struct buffer *b = known(h);

	if (!b || !b->at)
		return -EINVAL;
	b->locked = (usage & GRALLOC_USAGE_SW_READ_MASK ? DMA_BUF_SYNC_READ : 0) | (usage & GRALLOC_USAGE_SW_WRITE_MASK ? DMA_BUF_SYNC_WRITE : 0);
	if (b->locked)
		picture_sync(b, DMA_BUF_SYNC_START | b->locked);
	*at = (void *)b->at;
	return 0;
}

static int lock_yuv(gralloc_module_t const *module, buffer_handle_t h, int usage, int l, int t, int w, int height, struct android_ycbcr *out)
{
	struct buffer *b = known(h);
	uint8_t *y, *second, *third;

	if (!b || !b->at || !is_yuv(b->format))
		return -EINVAL;
	y = (uint8_t *)b->at;
	second = y + b->stride * b->height;
	third = second + b->stride / 2 * ((b->height + 1) / 2);
	memset(out, 0, sizeof(*out));
	out->y = y; out->ystride = b->stride; out->cstride = b->stride / 2; out->chroma_step = 1;
	out->cb = b->format == HAL_PIXEL_FORMAT_YV12 ? third : second;
	out->cr = b->format == HAL_PIXEL_FORMAT_YV12 ? second : third;
	return 0;
}

static int unlock(gralloc_module_t const *module, buffer_handle_t h)
{
	struct buffer *b = known(h);

	if (!b)
		return -EINVAL;
	if (b->locked)
		picture_sync(b, DMA_BUF_SYNC_END | b->locked);
	b->locked = 0;
	return 0;
}
static int close_device(struct hw_device_t *d) { free(d); return 0; }

static int open_device(const struct hw_module_t *module, const char *name, struct hw_device_t **out)
{
	alloc_device_t *d;

	if (strcmp(name, GRALLOC_HARDWARE_GPU0))
		return -EINVAL;
	d = calloc(1, sizeof(*d));
	if (!d)
		return -ENOMEM;
	d->common.tag = HARDWARE_DEVICE_TAG;
	d->common.module = (struct hw_module_t *)module;
	d->common.close = close_device;
	d->alloc = allocate;
	d->free = release;
	*out = &d->common;
	return 0;
}

static struct hw_module_methods_t methods = { .open = open_device };

__attribute__((visibility("default"))) struct gralloc_module_t HAL_MODULE_INFO_SYM = {
	.common = { .tag = HARDWARE_MODULE_TAG, .module_api_version = GRALLOC_MODULE_API_VERSION_0_2, .hal_api_version = 0, .id = GRALLOC_HARDWARE_MODULE_ID, .name = "Picture memory of the a5100", .author = "a5100-mainline-linux", .methods = &methods },
	.registerBuffer = registered, .unregisterBuffer = unmap, .lock = lock, .unlock = unlock, .lock_ycbcr = lock_yuv,
};
