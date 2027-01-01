/*
 * What the camera program (outside Android, it works the hardware) and the camera service (inside Android) share: a folder on a RAM disk with
 *   live       this structure, then three pictures of live view, from LIVE_START on
 *   photo-K.jpg  finished photos. Number n has K = n % LIVE_PHOTOS. The camera program writes another file and renames it, the reader deletes it.
 *   review       the last photo, REVIEW_WIDTH points of red, green, blue and 255 in each of REVIEW_HEIGHT lines. It is there before the photo's file is made, and replaced like that one
 *   raw/K.dng    the raw picture of a photo, if that was wanted. It is complete before the photo counts as done. The reader deletes it: everybody may, in that folder
 */
#pragma once
#define LINES_16_9 3376	/* as Sony's software does it */
#define LIVE_MAGIC 0x4a76694f	/* another one whenever this file changes, so that two programs that do not fit do not talk */
#define LIVE_START 4096
#define LIVE_PICTURES 3
#define LIVE_BARS 64
#define LIVE_PHOTOS 6	/* so many can be on their way at once, from the wish to the finished file */
#define REVIEW_WIDTH 540	/* as wide as our app shows live view */
#define REVIEW_HEIGHT 360
#define LIVE_FACES 8	/* as many as Sony's software shows */
#define FOCUS_ON_ONE 0x8000	/* in focus_windows: on a face, or on what is followed */
struct live_face { unsigned int x, y, size; };	/* the middle, and the width: thousandths of the picture's width, and of its height for y */

enum { METER_ALL, METER_CENTRE, METER_SPOT };
enum { HOLD_EXPOSURE = 1, HOLD_WHITE = 2 };
enum { FOCUS_ONCE, FOCUS_FOLLOW, FOCUS_BY_HAND };
enum { FOCUS_RESTS, FOCUS_SEARCHES, FOCUS_SHARP, FOCUS_NOT_FOUND };
enum { NOISE_OFF, NOISE_LOW, NOISE_NORMAL };
enum { RANGE_OFF, RANGE_AUTO = 6, RANGE_HDR = 10 };	/* D-Range Optimizer, and between them its levels 1 to 5. Three photos put together: HDR, or HDR + 1 to 6 stops between the first and the last */
enum { RAW_NONE, RAW_ALONE, RAW_AND_JPEG };	/* ALONE: then photo.jpg is only to look at, with half of the width and height */
enum { FLASH_NEVER, FLASH_IF_DARK, FLASH_ALWAYS, FLASH_SLOW };	/* SLOW: always, and in the dark the time gets as long as without the flash, so that the background is seen, too */
enum { FLASH_IS_DOWN, FLASH_IS_EMPTY, FLASH_IS_READY };	/* flash_ready. EMPTY: it is up, but it was not charged since then or since the last photo. The camera charges it when the focus is asked for or a photo */
enum { ARM_FOCUS = 1, ARM_PHOTO = 2, ARM_REVIEW = 4, ARM_ROW = 8 };	/* what the camera program may do by itself when the shutter button is pressed. REVIEW: somebody wants to see each photo at once. ROW: one photo after the other as long as it is down */
enum { ABLE_APERTURE = 1, ABLE_FOCUS = 2, ABLE_ZOOM = 4, ABLE_FLASH = 8, ABLE_SHUTTER = 16 };	/* what this camera program can do. SHUTTER: times below 1/70 s */

/* What the photographer set. */
struct live_wish {
	unsigned int time_us, iso, aperture;	/* 0: the camera decides. The aperture is 100 times the f-number */
	int brighter;				/* thirds of a stop, for what the camera decides */
	unsigned int kelvin;			/* white balance, 0: the camera decides */
	unsigned int style;			/* Creative Style, a row of "looks" in initramfs/style.h. 0: Standard */
	int contrast, saturation, sharpness;	/* of the style, -3 to 3 */
	unsigned int effect;			/* Picture Effect, the rows after the styles. 0: none. With one, the style does not count */
	unsigned int hold;			/* HOLD_: stays as it is now */
	unsigned int metering, spot_x, spot_y;	/* METER_SPOT: where, in thousandths of the picture */
	/* White balance, finer than kelvin */
	unsigned int white_red, white_blue;	/* gains (initramfs/white.h), instead of kelvin. 0: none */
	int white_amber, white_green;		/* fine tuning, in steps, on top of any white balance. Below 0: to blue and to magenta */
	unsigned int white_measure;		/* another number: measure the middle of the picture. The answer is in the state, and nothing else changes */
	unsigned int bend_follows;		/* 1: the hardware's tables against bent lines follow the zoom (initramfs/bend.h). Not proved, so Android never asks for it */
	unsigned int iso_least, iso_most;	/* what the camera may choose. 0: ISO 100 and 3200 */
	unsigned int noise;			/* what is done against it from ISO 1000 on */
	unsigned int range;			/* RANGE_ */
	unsigned int focus, distance;		/* FOCUS_BY_HAND: distance in thousandths of a dioptre, 0 is far away */
	unsigned int focus_x, focus_y, focus_size;	/* what to look at, in thousandths. Size 0: the camera decides */
	unsigned int focus_start, focus_stop;	/* one more each time */
	unsigned int focus_high;		/* the height of that place, in thousandths of the picture's height. 0: the same number as focus_size */
	unsigned int focus_on;			/* 1: after focus_start it goes on following the subject, until focus_stop. 0: it stays where it was sharp */
	unsigned int focus_early;		/* 1: focus before focus_start too, whenever the picture has changed and is calm again. The lens moves for it */
	unsigned int faces;			/* 1: look for faces. The focus is on one if focus_size is 0 or a large place, and the exposure is for it with METER_ALL */
	unsigned int lock, lock_x, lock_y;	/* another number each time: follow what is at this place, in thousandths, and focus on it. 0: nothing */
	int focus_by;				/* FOCUS_ONCE, after a search: the photographer corrects what was found, thousandths of a dioptre. 0 when a search begins */
	unsigned int flash;			/* FLASH_NEVER .. */
	int flash_more;				/* thirds of a stop, for the light of the flash only */
	int zoom;				/* 1: closer, 2: closer and fast, -1 and -2: wider, 0: rests */
	unsigned int quality;			/* of the photo's JPEG file */
	unsigned int raw;			/* RAW_: also a DNG file */
	unsigned int lines;			/* of the photo, from its middle: LINES_16_9. Anything else: all */
	unsigned int half;			/* 1: the photo gets half of the width and height. 2: 4240x2832, the size M */
	int warmer;				/* the photo's white balance: so many mired away from the one above, below 0 for colder */
	unsigned int time_first, time_most;	/* for what the camera decides. In the dark it raises the ISO before it makes the time longer than time_first. 0: its own choice */
	unsigned int closer, closer_x, closer_y;	/* 2 to 8: live view shows a part, so many times larger, around this place in thousandths. The exposure is not measured meanwhile */
};

/* What the service says about the shutter button. A press is known by the time when the button went down, in ms, by the clock that nobody sets: the input driver gives each reader the same one. 0: no press */
struct live_ready {
	unsigned int armed;			/* ARM_ */
	unsigned int hold;			/* HOLD_, as long as the button is half pressed, besides those of the wish */
	unsigned int seen;			/* the wish knows about all buttons, clicks of the wheel and touches up to this time */
	unsigned int start_press, stop_press;	/* the press that the last focus_start and the last focus_stop belong to */
};

/* A photo that Android asks for */
struct live_order {
	struct live_wish wish;
	unsigned int press;
};

/* What the camera does. */
struct live_state {
	unsigned int exposure_us, iso, aperture;		/* of the last picture of live view */
	unsigned int photo_us, photo_iso, photo_aperture;	/* what a photo would get now */
	int off, settled;					/* how much brighter than metered it would become, thirds of a stop. settled: it stays like this */
	unsigned int focus, focus_number, distance;		/* FOCUS_RESTS and so on, and the last focus_start that this is about */
	unsigned int focus_windows;				/* a bit for each part of the picture that the focus was found with, the places of subject.h in their order, or FOCUS_ON_ONE */
	unsigned int lock;					/* live_wish.lock while it is followed. 0: nothing, or it is lost */
	struct live_face locked;				/* where it is */
	unsigned int faces, face_main, faces_looked;		/* how many, 1 + the number of the one that counts or 0, and one more each time that this may have changed */
	struct live_face face[LIVE_FACES];
	unsigned int focal, flash_ready;			/* focal: tenths of a millimetre */
	unsigned int moving;					/* thousandths of the picture that changed since the last measurement */
	int backlit;						/* the middle is so many thirds of a stop darker than a bright rest */
	unsigned int white_measured, white_red, white_blue;	/* the last white_measure that is done, and the gains that make the middle grey. 0: it was too dark, too bright or too colourful */
	unsigned int bars[LIVE_BARS];				/* how many points of the picture are how bright */
};

struct live_shared {
	unsigned int magic, width, height;	/* pictures are U Y V Y, full range, without gaps */
	unsigned int shape_width, shape_height;	/* what they look like, any two numbers. They show the middle of the photo, all of its width */
	unsigned int photo_width, photo_height;
	unsigned int able, time_least, time_most;	/* us */
	unsigned int widest, narrowest;			/* the lens, as above */
	unsigned int focal_least, focal_most, closest;	/* closest: thousandths of a dioptre */
	volatile unsigned int newest;		/* counts pictures. The last complete one is number newest % LIVE_PICTURES. 0: none yet */
	volatile unsigned int picture_us[LIVE_PICTURES];	/* when each of them was complete, by a clock that nobody sets */
	volatile struct live_state state;
	volatile unsigned int wanted;		/* the service counts up while somebody looks at live view */
	/* Only initramfs/trigger.h writes these four. The service has its own place below. */
	volatile unsigned int wishes;		/* one more before and after each change of "wish": odd while it is not complete */
	volatile struct live_wish wish, photo[LIVE_PHOTOS];	/* for live view, and for the photos: number n has [n % LIVE_PHOTOS] */
	volatile unsigned int photo_wanted;	/* one more for each photo, after its wish was filled in. Never more than LIVE_PHOTOS above photo_done */
	/* The camera program answers here. Photos are taken and finished in the order of their numbers. */
	volatile unsigned int photo_began;	/* the last one that the sensor takes or has taken. Until then it waits, for the focus or for the memory */
	volatile unsigned int photo_taken;	/* the last one that needs the sensor no more, whether it worked or not */
	volatile unsigned int photo_done;	/* the last one that is finished, whether it worked or not */
	volatile unsigned int photo_error[LIVE_PHOTOS];	/* [n % LIVE_PHOTOS] is n if number n did not work. Then there is no file */
	/* The service writes these. How they become the ones above, together with the shutter button: initramfs/trigger.h */
	volatile unsigned int asks;		/* one more before and after each change of the next two: odd while they are not complete */
	volatile struct live_wish asked;
	volatile struct live_ready ready;
	volatile struct live_order order[LIVE_PHOTOS];	/* number k has [k % LIVE_PHOTOS] */
	volatile unsigned int orders;		/* one more for each, after it was filled in. Never more than LIVE_PHOTOS above orders_heard */
	volatile unsigned int fetched[LIVE_PHOTOS];	/* [n % LIVE_PHOTOS] is n when nobody needs the file of number n any more. The camera program deletes it: the service may not */
	/* The camera program answers. */
	volatile unsigned int orders_heard;	/* the last one that has become a photo .. */
	volatile unsigned int order_photo[LIVE_PHOTOS];	/* .. with this number */
	volatile unsigned int start_heard;	/* the last asked.focus_start that has become one of "wish", or was the button's */
	volatile unsigned int ahead;		/* the press that the camera already focuses for, and Android has not said so yet */
	volatile unsigned int press[LIVE_PHOTOS];	/* [n % LIVE_PHOTOS]: the press that photo n was taken for, while Android has not asked for it yet */
	volatile unsigned int shown;		/* counts the small pictures of photos, for a look at once: the last one is the file "review" */
	volatile unsigned int by_android;	/* 1: the button always goes the long way, and Auto Review waits for the file. For comparisons (wish.c) */
};
