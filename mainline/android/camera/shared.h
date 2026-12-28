/*
 * What the camera program (outside Android, it works the hardware) and the camera service (inside Android) share: a folder on a RAM disk with
 *   live       this structure, then three pictures of live view, from LIVE_START on
 *   photo.jpg  the last photo. The camera program writes another file and renames it.
 */
#pragma once
#define LIVE_MAGIC 0x4576694c
#define LIVE_START 4096
#define LIVE_PICTURES 3

struct live_shared {
	unsigned int magic, width, height;	/* pictures are U Y V Y, full range, without gaps */
	unsigned int shape_width, shape_height;	/* what they look like: the hardware squeezes 3:2 into 640x360 */
	volatile unsigned int newest;		/* counts pictures. The last complete one is number newest % LIVE_PICTURES. 0: none yet */
	volatile unsigned int exposure_us, iso;	/* of the last picture */
	/* The service writes these. */
	volatile unsigned int wanted;		/* counts up while somebody looks at live view */
	volatile unsigned int photo_wanted;	/* one more for each photo */
	/* The camera program answers here. */
	volatile unsigned int photo_done;	/* photo_wanted of the photo that is finished */
	volatile unsigned int photo_error;	/* the same, if it did not work */
	volatile unsigned int photo_width, photo_height;
};
