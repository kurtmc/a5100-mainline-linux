/*
 * Parts of a full-size photo (still.h) one by one, for tests. photo.c does the whole thing.
 *
 * still load ADDRESS FILE               copy a file to memory
 * still dump ADDRESS SIZE               memory to standard output, both numbers in hex
 * still play FILE                       play a list, live view must rest
 * still capture LIST [LIGHT]            ask the front end for a picture and play a list, live view must rest. LIGHT: us at ISO 100 (light.h)
 * still jpeg FILE [QUALITY]             make a JPEG file of the developed picture
 * still small FILE                      the same at an eighth of the size
 */
#include "liveview.h"
#include "still.h"

static void write_all(const char *path, const unsigned char *from, unsigned int size)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_SYNC, 0644), n;
	unsigned int done = 0;

	while (fd >= 0 && done < size && (n = write(fd, from + done, size - done)) > 0)
		done += n;
	if (fd < 0 || done != size || close(fd))
		stop("the file is not saved", errno, done);
}

/* Every eighth pixel of every eighth line, 736x496. */
static void save_small(const char *path)
{
	enum { STEP = 8, W = 736, H = 496 };
	volatile unsigned int *p = picture_memory(PICTURE, (PICTURE_SIZE + 4095) & ~4095u);
	unsigned int *copy = room(W * H * 2), size;
	unsigned char *file = room(W * H * 2);

	for (unsigned int y = 0; y < H; y++)
		for (unsigned int x = 0; x < W / 2; x++) {
			unsigned int at = y * STEP * WIDTH / 2 + x * STEP, a = p[at], b = p[at + STEP / 2];

			copy[y * W / 2 + x] = (a & 0x00ffffff) | (b & 0xff00) << 16;
		}
	size = jpeg_write(file, W * H * 2, (unsigned char *)copy, W, H, 90, 0);
	write_all(path, file, size);
}

int main(int argc, char **argv)
{
	const char *what = argc > 2 ? argv[1] : "";

	play_talks = 1;
	if (!strcmp(what, "load") && argc == 4) {
		printf("%u bytes at %s\n", load_file(strtoul(argv[2], 0, 16), argv[3]), argv[2]);
		return 0;
	}
	if (!strcmp(what, "dump") && argc == 4) {
		unsigned int from = strtoul(argv[2], 0, 16), size = strtoul(argv[3], 0, 16), part[1024];
		volatile unsigned int *p = picture_memory(from, (size + 4095) & ~4095u);

		for (unsigned int done = 0; done < size; done += sizeof(part)) {
			unsigned int n = size - done < sizeof(part) ? size - done : sizeof(part);

			for (unsigned int i = 0; i < (n + 3) / 4; i++)
				part[i] = p[done / 4 + i];
			if (write(1, part, n) != (int)n)
				return 7;
		}
		return 0;
	}
	if (!strcmp(what, "play")) {
		struct list l = list_load(argv[2]);

		return play(&l) ? 4 : 0;
	}
	if (!strcmp(what, "capture")) {
		struct list l = list_load(argv[2]);

		if (argc > 3) {
			static const struct exposure any = { FREE, FREE, 0 };
			const struct limits most = { stops(PHOTO_LEAST), stops(2 * STEADY), stops(500000), GAIN_STOPS * STOP, 0, 0 };
			struct exposure e = expose(stops(strtoul(argv[3], 0, 10)), any, &most);
			struct light s = { amount(e.time), amount(e.gain + 8 * STOP) };

			photo_light(&l, s);
			printf("%u us at gain %u/256\n", s.time, s.gain);
		}
		request();
		printf("front end %x %x\n", rd(FE_REQUEST), rd(FE_STATUS));
		return play(&l) ? 5 : 0;
	}
	if (!strcmp(what, "jpeg")) {
		unsigned char *file = room(JPEG_ROOM);
		unsigned int begin = now_us(), size = picture_jpeg(file, JPEG_ROOM, argc > 3 ? strtoul(argv[3], 0, 10) : 90, 0, HEIGHT, argc > 4, 0);

		printf("JPEG made in %u ms, %u bytes\n", (now_us() - begin) / 1000, size);
		write_all(argv[2], file, size);
		return 0;
	}
	if (!strcmp(what, "small")) {
		save_small(argv[2]);
		return 0;
	}
	return 2;
}
