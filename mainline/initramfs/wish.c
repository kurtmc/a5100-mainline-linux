/*
 * Does what Android's camera service does, by hand: tells the camera program (serve) what the photographer wants, and takes photos. For tests, while serve runs.
 *
 * wish [NAME=VALUE ..] [photo ..]   NAME: a field of struct live_wish (android/camera/shared.h). They stay for the next call. photo: take one, it is /dev/a5100/photo.jpg then
 * It prints the state at the end. If no app looks at live view, it keeps it going while it runs: "wait=MS" lets it run for longer.
 */
#include "registers.h"
#include "../android/camera/shared.h"

static const struct { const char *name; unsigned int at; } fields[] = {
#define F(n) { #n, __builtin_offsetof(struct live_wish, n) / 4 }
	F(time_us), F(iso), F(aperture), F(brighter), F(kelvin), F(hold), F(metering), F(spot_x), F(spot_y),
	F(iso_least), F(iso_most),
	F(noise),
	F(range),
	F(focus), F(distance), F(focus_x), F(focus_y), F(focus_size), F(focus_start), F(focus_stop),
	F(focus_high), F(focus_on), F(focus_early), F(faces), F(lock), F(lock_x), F(lock_y), F(focus_by),
	F(flash), F(zoom), F(quality), F(lines), F(half), F(closer), F(closer_x), F(closer_y),
};

static volatile struct live_shared *s;

static void look(unsigned int ms)
{
	for (unsigned int begin = now_us(); now_us() - begin < ms * 1000; usleep(20000))
		s->wanted++;
}

static void tell(void)
{
	volatile struct live_state *t = &s->state;

	printf("able %x; live %u us ISO %u f/%u; photo %u us ISO %u f/%u, %d thirds off, settled %d; focus %u (%u) at %u; %u mm/10; pictures %u\n", s->able, t->exposure_us, t->iso, t->aperture, t->photo_us, t->photo_iso, t->photo_aperture, t->off, t->settled,
	       t->focus, t->focus_number, t->distance, t->focal, s->newest);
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
		unsigned int f, number;

		if (!strcmp(argv[i], "photo")) {
			for (unsigned int k = 0; k < sizeof(s->wish) / 4; k++)
				((volatile unsigned int *)&s->photo)[k] = ((volatile unsigned int *)&s->wish)[k];
			__sync_synchronize();
			number = ++s->photo_wanted;
			while (s->photo_done != number && s->photo_error != number)
				look(20);
			printf("photo %u: %s\n", number, s->photo_done == number ? "done" : "failed");
			if (s->photo_done != number)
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
		for (f = 0; f < sizeof(fields) / sizeof(*fields) && strcmp(fields[f].name, argv[i]); f++)
			;
		if (f == sizeof(fields) / sizeof(*fields)) {
			printf("there is no wish %s\n", argv[i]);
			return 2;
		}
		s->wishes++;
		__sync_synchronize();
		((volatile unsigned int *)&s->wish)[fields[f].at] = atoi(v);
		__sync_synchronize();
		s->wishes++;
	}
	tell();
	return 0;
}
