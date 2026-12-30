/*
 * statelog DIR [MEMORY [SECONDS]]: keep what Sony's software and the power chip tell each other about the flash, from the moment when it pops up, and over three photos. For Sony's 3.0 system, no C library.
 * It only looks at the program's memory: the last state frames of both sides, and the program's list of its last messages. Every change of 16 bytes goes to DIR/states.log. DIR is a RAM disk.
 * A record: time in ms, offset from WATCHED, the 16 bytes. tools/live_states.py reads them.
 * Photos: 12 s after the flash came up, 3 s after that one, and 12 s later. Ends 12 s after the last, or after SECONDS without a flash.
 */
#define PAGE		4096u
#include "onsony.h"

#define WATCHED		0x83342000u
#define SIZE		(3 * PAGE)
#define ASKS_FLASH	(0x83344420u - WATCHED + 32 + 1)	/* our second frame, entry 0x08, byte 1: 0x80 while the flash is up */
#define AWAKE		40000		/* ms, after a minute without a press the camera goes to sleep */
#define ROOM		(10u << 20)

static unsigned int now_page[SIZE / 4], old_page[SIZE / 4];

int main(int argc, char **argv)
{
	static const unsigned int after[] = { 12000, 3000, 12000, 12000 };	/* the last one: the end */
	unsigned int end = argc > 3 ? strtoul(argv[3], 0, 10) * 1000 : 600000, up = 0, next = 0, photos = 0, pressed = 0, size = 0, t;
	int real = argc < 3, mem = open(real ? "/dev/mem" : argv[2], O_RDONLY, 0), to;
	const volatile unsigned int *memory;
	char path[128];

	if (argc < 2)
		return 1;
	out = 1;
	snprintf(path, sizeof(path), "%s/states.log", argv[1]);
	to = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	memory = mmap(0, SIZE, PROT_READ, MAP_SHARED, mem, WATCHED);
	if (to < 0 || memory == MAP_FAILED) {
		say("cannot start", to, mem);
		return 1;
	}
	now();
	say("waiting for the flash to pop up, seconds", end / 1000, 0);
	while ((t = now()) < end && size < ROOM) {
		for (unsigned int i = 0; i < SIZE / 4; i++)
			now_page[i] = memory[i];
		for (unsigned int i = 0; i < SIZE / 4; i += 4) {
			unsigned int head[2] = { t, i * 4 };

			if (!memcmp(now_page + i, old_page + i, 16))
				continue;
			memcpy(old_page + i, now_page + i, 16);
			write(to, head, sizeof(head));
			write(to, now_page + i, 16);
			size += 24;
		}
		if (!up && ((unsigned char *)now_page)[ASKS_FLASH] & 0x80) {
			up = t ? t : 1;
			next = t + after[0];
			end = t + 60000;
			say("the flash is up", 0, 0);
		}
		if (up && t >= next) {
			if (photos == 3)
				break;
			if (real) {
				if (!fork()) {	/* the press takes 2 s, and the frames go on meanwhile */
					press(1);
					exit(0);
				}
			} else {
				say("photo", 0, 0);
			}
			photos++;
			next = t + (photos < 3 ? 2000 : 0) + after[photos];
			pressed = t;
		}
		if (real && !up && t - pressed > AWAKE) {
			press(0);
			pressed = t;
		}
		ms(4);
	}
	say("state log, bytes and photos", size, photos);
	return photos != 3;
}
