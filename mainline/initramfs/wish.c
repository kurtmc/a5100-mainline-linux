/*
 * Does what Android's camera service does, by hand: tells the camera program (serve) what the photographer wants, and takes photos. For tests, while serve runs.
 *
 * wish [NAME=VALUE ..] [photo ..]   NAME: a field of struct live_wish (android/camera/shared.h). They stay for the next call. photo: take one, it is /dev/a5100/photo.jpg then
 * armed=N: what the shutter button may do without anybody's order, ARM_ in shared.h. 3: focus and take photos, while this program or Android looks at live view. by_android=1: the button only works through Android, and Auto Review waits for the file, until by_android=0. For comparisons, also while Android runs
 * series=N: take N photos as fast as the queue (queue.h) takes them, and say when each was taken and when its file was finished. The last one is photo.jpg.
 * apart=N: each photo of the next series is N thirds of a stop brighter than the one before, and they stay as /dev/a5100/row-0.jpg and so on. tools/row_check.py finds out from them whether each file has its own picture
 * It prints the state at the end. If no app looks at live view, it keeps it going while it runs: "wait=MS" lets it run for longer.
 */
#include "registers.h"
#include "../android/camera/shared.h"

static const struct { const char *name; unsigned int at; } fields[] = {
#define F(n) { #n, __builtin_offsetof(struct live_wish, n) / 4 }
	F(style), F(contrast), F(saturation), F(sharpness), F(effect),
	F(white_red), F(white_blue), F(white_amber), F(white_green), F(white_measure), F(bend_follows),
	F(time_us), F(iso), F(aperture), F(brighter), F(kelvin), F(hold), F(metering), F(spot_x), F(spot_y),
	F(iso_least), F(iso_most),
	F(noise),
	F(range),
	F(focus), F(distance), F(focus_x), F(focus_y), F(focus_size), F(focus_start), F(focus_stop),
	F(focus_high), F(focus_on), F(focus_early), F(faces), F(lock), F(lock_x), F(lock_y), F(focus_by),
	F(flash), F(zoom), F(quality),
	F(raw),
	F(lines), F(half), F(closer), F(closer_x), F(closer_y),
	F(warmer), F(time_first), F(time_most),
	F(flash_more),
};

static volatile struct live_shared *s;

/* Changes one word of what the service says */
static void ask(volatile unsigned int *at, unsigned int value)
{
	s->asks++;
	__sync_synchronize();
	*at = value;
	__sync_synchronize();
	s->asks++;
}

static void look(unsigned int ms)
{
	for (unsigned int begin = now_us(); now_us() - begin < ms * 1000; usleep(20000))
		s->wanted++;
}

static int apart;

/* Returns how many did not work. */
static unsigned int photos(unsigned int count)
{
	unsigned int first, wanted, taken, done, begin = now_us(), failed = 0;

	while (s->photo_done != s->photo_wanted)	/* somebody else's */
		look(20);
	first = wanted = taken = done = s->photo_done;
	while (done != first + count) {
		if (wanted != first + count && wanted - done < LIVE_PHOTOS && wanted - taken < 3) {	/* so many can wait for the sensor, as with the button (trigger.h) */
			unsigned int order = s->orders + 1;

			for (unsigned int k = 0; k < sizeof(s->asked) / 4; k++)
				((volatile unsigned int *)&s->order[order % LIVE_PHOTOS].wish)[k] = ((volatile unsigned int *)&s->asked)[k];
			s->order[order % LIVE_PHOTOS].wish.brighter += apart * ((int)(2 * (wanted - first)) - (int)count + 1) / 2;
			s->order[order % LIVE_PHOTOS].press = 0;
			__sync_synchronize();
			s->orders = order;
			while (s->orders_heard != order)
				usleep(1000);
			wanted++;
		}
		look(10);
		for (; taken != s->photo_taken; taken++)
			printf("photo %u: taken at %u ms\n", taken + 1, (now_us() - begin) / 1000);
		for (; done != s->photo_done; done++) {
			unsigned int at = (done + 1) % LIVE_PHOTOS;
			char name[40], to[40] = "/dev/a5100/photo.jpg";

			snprintf(name, sizeof(name), "/dev/a5100/photo-%u.jpg", at);
			if (apart)
				snprintf(to, sizeof(to), "/dev/a5100/row-%u.jpg", done - first);
			if (s->photo_error[at] == done + 1 || syscall(__NR_rename, name, to))
				failed++;
			s->fetched[at] = done + 1;
			printf("photo %u: %s at %u ms\n", done + 1, s->photo_error[at] == done + 1 ? "failed" : "done", (now_us() - begin) / 1000);
		}
	}
	return failed;
}

static void tell(void)
{
	volatile struct live_state *t = &s->state;

	printf("able %x; live %u us ISO %u f/%u; photo %u us ISO %u f/%u, %d thirds off, settled %d; focus %u (%u) at %u; %u mm/10; pictures %u\n", s->able, t->exposure_us, t->iso, t->aperture, t->photo_us, t->photo_iso, t->photo_aperture, t->off, t->settled,
	       t->focus, t->focus_number, t->distance, t->focal, s->newest);
	printf("%u thousandths of the picture move, the middle is %d thirds of a stop darker\n", t->moving, t->backlit);
	printf("flash: %s\n", !(s->able & ABLE_FLASH) ? "no photos with it" : t->flash_ready == FLASH_IS_READY ? "ready" : t->flash_ready == FLASH_IS_EMPTY ? "up, not charged" : "down");
	printf("white balance measurement %u: %u %u\n", t->white_measured, t->white_red, t->white_blue);
	printf("sharp in %x; %u faces, %u counts: %u %u size %u; follows %u: %u %u\n", t->focus_windows, t->faces, t->face_main, t->face[t->face_main ? t->face_main - 1 : 0].x, t->face[t->face_main ? t->face_main - 1 : 0].y, t->face[t->face_main ? t->face_main - 1 : 0].size, t->lock, t->locked.x, t->locked.y);
}

int main(int argc, char **argv)
{
	int fd = open("/dev/a5100/live", O_RDWR);

	s = fd < 0 ? MAP_FAILED : mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (s == MAP_FAILED || s->magic != LIVE_MAGIC) {
		printf("no camera program, or another version of it\n");
		return 1;
	}
	for (int i = 1; i < argc; i++) {
		char *v = strchr(argv[i], '=');
		unsigned int f;

		if (!strcmp(argv[i], "photo")) {
			if (photos(1))
				return 1;
			continue;
		}
		if (!v || !*v) {
			printf("NAME=VALUE or photo, not %s\n", argv[i]);
			return 2;
		}
		*v++ = 0;
		if (!strcmp(argv[i], "wait")) {
			look(atoi(v));
			continue;
		}
		if (!strcmp(argv[i], "armed") || !strcmp(argv[i], "by_android")) {
			if (argv[i][0] == 'a')
				ask(&s->ready.armed, atoi(v));
			else
				s->by_android = atoi(v);
			continue;
		}
		if (!strcmp(argv[i], "apart")) {
			apart = atoi(v);
			continue;
		}
		if (!strcmp(argv[i], "series")) {
			if (photos(atoi(v)))
				return 1;
			continue;
		}
		for (f = 0; f < sizeof(fields) / sizeof(*fields) && strcmp(fields[f].name, argv[i]); f++)
			;
		if (f == sizeof(fields) / sizeof(*fields)) {
			printf("there is no wish %s\n", argv[i]);
			return 2;
		}
		ask((volatile unsigned int *)&s->asked + fields[f].at, atoi(v));
	}
	tell();
	return 0;
}
