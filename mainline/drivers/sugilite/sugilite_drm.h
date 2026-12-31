/* SPDX-License-Identifier: MIT */
/*
 * Programs' side of the driver for SUGILITE, the graphics chip in Sony CXD90014 cameras.
 *
 * The chip has no memory protection: jobs name physical addresses, and nothing checks them. Whoever may open the device
 * can read and write all memory.
 */
#ifndef _UAPI_SUGILITE_DRM_H_
#define _UAPI_SUGILITE_DRM_H_

#include "drm.h"

#if defined(__cplusplus)
extern "C" {
#endif

/* Memory in one piece, filled with zeros. The processor's view of it is uncached unless SUGILITE_BO_CACHED is given. */
struct drm_sugilite_gem_new {
	__u32 size;
#define SUGILITE_BO_CACHED	(1 << 0)	/* needs DRM_IOCTL_SUGILITE_GEM_SYNC */
	__u32 flags;
	__u32 handle;		/* out */
	__u32 address;		/* out, for jobs */
	__u64 offset;		/* out, for mmap() */
};

struct drm_sugilite_gem_info {
	__u32 handle;
	__u32 address;		/* out */
	__u32 size;		/* out */
	__u32 tiles;		/* out: height << 16 | width if it holds tiles, 0 if lines, SUGILITE_BLANK if nothing has been written yet. Always 0 in version 1.0 */
	__u64 offset;		/* out */
};

/*
 * A shared picture is lines of points for the processor. The chip only draws tiles of 8x8 points and only reads those. So that a picture that goes from one drawing program to the next need not
 * be copied twice, a cached buffer can hold the tiles themselves. Whoever draws them says so with this, before anybody else gets the picture. When a program wants to read or write it with the
 * processor (DMA_BUF_IOCTL_SYNC, or DRM_IOCTL_SUGILITE_GEM_SYNC to the processor), the kernel makes lines of it.
 */
#define SUGILITE_BLANK	0xffffffff
struct drm_sugilite_gem_tiles {
	__u32 handle;
	__u32 tiles;		/* height << 16 | width, multiples of 8 */
	__u32 bytes;		/* for a point */
	__u32 pad;
};

/* Hands a part of a cached buffer over. It has to be done before the processor reads what the chip wrote, and before the chip uses what the processor wrote. */
struct drm_sugilite_gem_sync {
	__u32 handle;
#define SUGILITE_SYNC_FOR_CPU	0
#define SUGILITE_SYNC_FOR_CHIP	1
#define SUGILITE_SYNC_AS_IT_IS	2	/* with one of the others: tiles stay tiles */
	__u32 to;
	__u32 offset;
	__u32 size;
};

/* Memory from start to end gets one value. Both are multiples of 8. */
struct drm_sugilite_fill {
	__u32 start;
	__u32 end;
	__u32 value;
#define SUGILITE_FILL_16	(0 << 8)
#define SUGILITE_FILL_24	(1 << 8)
#define SUGILITE_FILL_32	(2 << 8)
#define SUGILITE_FILL_BYTES(m)	((m) << 24)	/* which bytes of the value are written, a bit for each */
	__u32 control;
};

/* A picture is copied and changed on the way, or with SUGILITE_COPY_PLAIN just bytes. */
struct drm_sugilite_copy {
	__u32 from;
	__u32 to;
	__u32 size_to;		/* height << 16 | width */
	__u32 size_from;
#define SUGILITE_COPY_FLIP	(1 << 0)	/* upside down */
#define SUGILITE_COPY_TO_TILES	(1 << 1)	/* lines to tiles, otherwise tiles to lines */
#define SUGILITE_COPY_PLAIN	(1 << 3)
#define SUGILITE_COPY_FROM(f)	((f) << 8)
#define SUGILITE_COPY_TO(f)	((f) << 12)
#define SUGILITE_RGBA8		0
#define SUGILITE_RGB8		1
#define SUGILITE_RGB565		2
#define SUGILITE_RGB5A1		3
#define SUGILITE_RGBA4		4
	__u32 config;
	__u32 length;		/* for SUGILITE_COPY_PLAIN, as are the next two */
	__u32 gap_from;
	__u32 gap_to;
};

/* A list of register numbers and values for the 3D part. */
struct drm_sugilite_draw {
	__u32 address;		/* multiple of 16 */
	__u32 count;		/* pairs */
};

struct drm_sugilite_submit {
#define SUGILITE_FILL		0
#define SUGILITE_COPY		1
#define SUGILITE_DRAW		2
	__u32 kind;
#define SUGILITE_FENCE_IN	(1 << 0)	/* start after fence_fd */
#define SUGILITE_FENCE_OUT	(1 << 1)	/* fence_fd becomes a sync file for this job */
	__u32 flags;
	__s32 fence_fd;
	__u32 pad;
	union {
		struct drm_sugilite_fill fill;
		struct drm_sugilite_copy copy;
		struct drm_sugilite_draw draw;
	};
};

/* Several jobs that run one after the other, with one fence for all of them. From version 1.1 on. */
struct drm_sugilite_step {
	__u32 kind;
	__u32 pad;
	union {
		struct drm_sugilite_fill fill;
		struct drm_sugilite_copy copy;
		struct drm_sugilite_draw draw;
	};
};

struct drm_sugilite_submit_steps {
	__u64 steps;		/* address of struct drm_sugilite_step[count] */
#define SUGILITE_STEPS		64	/* at most */
	__u32 count;
	__u32 flags;		/* as in drm_sugilite_submit */
	__s32 fence_fd;
	__u32 pad;
};

#define DRM_SUGILITE_GEM_NEW	0x00
#define DRM_SUGILITE_GEM_INFO	0x01
#define DRM_SUGILITE_GEM_SYNC	0x02
#define DRM_SUGILITE_SUBMIT	0x03
#define DRM_SUGILITE_GEM_TILES	0x04
#define DRM_SUGILITE_SUBMIT_STEPS	0x05

#define DRM_IOCTL_SUGILITE_GEM_NEW	DRM_IOWR(DRM_COMMAND_BASE + DRM_SUGILITE_GEM_NEW, struct drm_sugilite_gem_new)
#define DRM_IOCTL_SUGILITE_GEM_INFO	DRM_IOWR(DRM_COMMAND_BASE + DRM_SUGILITE_GEM_INFO, struct drm_sugilite_gem_info)
#define DRM_IOCTL_SUGILITE_GEM_SYNC	DRM_IOW(DRM_COMMAND_BASE + DRM_SUGILITE_GEM_SYNC, struct drm_sugilite_gem_sync)
#define DRM_IOCTL_SUGILITE_SUBMIT	DRM_IOWR(DRM_COMMAND_BASE + DRM_SUGILITE_SUBMIT, struct drm_sugilite_submit)
#define DRM_IOCTL_SUGILITE_GEM_TILES	DRM_IOW(DRM_COMMAND_BASE + DRM_SUGILITE_GEM_TILES, struct drm_sugilite_gem_tiles)
#define DRM_IOCTL_SUGILITE_SUBMIT_STEPS	DRM_IOWR(DRM_COMMAND_BASE + DRM_SUGILITE_SUBMIT_STEPS, struct drm_sugilite_submit_steps)

#if defined(__cplusplus)
}
#endif

#endif
