/*
 * lenslog DIR [MEMORY [SECONDS]]: keep what Sony's software and the lens say to each other while somebody moves the zoom lever. For Sony's 3.0 system, no C library.
 * Writes to DIR/lens.log each message of Sony's list (its last 119 rounds, about 2.4 seconds) once, and the table of lens drives whenever it changes. DIR is a RAM disk.
 * A record: time in ms, offset in the list or TABLE_CHANGED, number of bytes, the bytes.
 * Ends after the zoom went to the long end and back TWICE, or when it rests for QUIET after a move, or after SECONDS. Presses the button half way now and then: after a minute without it the camera goes to sleep.
 */
#define PAGE		4096u
#include "onsony.h"

#define LIST		0x83dd4000u
#define LIST_SIZE	(24 * PAGE)
#define TABLE		0x83fc0fd8u	/* seven drives, 12 bytes each */
#define TABLE_SIZE	84
#define TABLE_CHANGED	0xffffffffu
#define LONG_END	450		/* 1/10 mm */
#define WIDE_END	180
#define TWICE		4
#define QUIET		30000		/* ms */
#define AWAKE		40000
#define ROOM		(10u << 20)	/* most for the log */

static unsigned int now_list[LIST_SIZE / 4], old_list[LIST_SIZE / 4], table[TABLE_SIZE / 4], old_table[TABLE_SIZE / 4];

/* Length of the message at b, or 0: f0, length (2), class, number, type, payload, sum (2), 55 */
static unsigned int message(const unsigned char *b, unsigned int room)
{
	unsigned int n, sum = 0;

	if (room < 9 || b[0] != 0xf0)
		return 0;
	n = b[1] | b[2] << 8;
	if (n < 9 || n > 1024 || n > room || b[n - 1] != 0x55)
		return 0;
	for (unsigned int i = 1; i < n - 3; i++)
		sum += b[i];
	return (sum & 0xffff) == (b[n - 3] | (unsigned int)b[n - 2] << 8) ? n : 0;
}

int main(int argc, char **argv)
{
	unsigned int end = argc > 3 ? strtoul(argv[3], 0, 10) * 1000 : 600000, moved = 0, pressed = 0, turns = 0, focal = 0, done = 0, size = 0;
	const volatile unsigned int *list, *drives;
	int real = argc < 3, mem = open(real ? "/dev/mem" : argv[2], O_RDONLY, 0), to;
	char path[128];

	if (argc < 2)
		return 1;
	out = 1;
	snprintf(path, sizeof(path), "%s/lens.log", argv[1]);
	to = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	list = mmap(0, LIST_SIZE, PROT_READ, MAP_SHARED, mem, LIST);
	drives = mmap(0, 2 * PAGE, PROT_READ, MAP_SHARED, mem, TABLE & ~(PAGE - 1));
	if (to < 0 || list == MAP_FAILED || drives == MAP_FAILED) {
		say("cannot start", to, mem);
		return 1;
	}
	drives += TABLE % PAGE / 4;
	now();
	say("waiting for the zoom lever, seconds", end / 1000, 0);
	while (now() < end && size < ROOM && (!done || now() < done)) {
		const unsigned char *b = (const unsigned char *)now_list;
		unsigned int t = now(), n;

		for (unsigned int i = 0; i < LIST_SIZE / 4; i++)
			now_list[i] = list[i];
		for (unsigned int i = 0; i < TABLE_SIZE / 4; i++)
			table[i] = drives[i];
		if (memcmp(table, old_table, TABLE_SIZE)) {
			unsigned int head[3] = { t, TABLE_CHANGED, TABLE_SIZE };

			write(to, head, sizeof(head));
			write(to, table, TABLE_SIZE);
			memcpy(old_table, table, TABLE_SIZE);
			size += sizeof(head) + TABLE_SIZE;
		}
		for (unsigned int i = 0; i < LIST_SIZE; i += n) {
			unsigned char *old = (unsigned char *)old_list + i;
			unsigned int head[3], f;

			n = message(b + i, LIST_SIZE - i);
			if (!n) {
				n = 1;
				continue;
			}
			if (!memcmp(old, b + i, n))
				continue;
			memcpy(old, b + i, n);
			head[0] = t; head[1] = i; head[2] = n;
			write(to, head, sizeof(head));
			write(to, b + i, n);
			size += sizeof(head) + n;
			if (b[i + 3] != 1 || b[i + 5] != 5 || n < 9 + 28)
				continue;
			f = b[i + 30] | b[i + 31] << 8;
			if (f == focal || f < 100 || f > 1000)
				continue;
			if (focal)
				moved = t;
			focal = f;
			if (turns & 1 ? f <= WIDE_END : f >= LONG_END)
				say("end reached, times and 1/10 mm", ++turns, f);
		}
		if (!done && (turns >= TWICE || (moved && t - moved > QUIET))) {
			say("the lever is done, times and 1/10 mm", turns, focal);
			done = t + 3000;
		}
		if (real && !done && t - pressed > AWAKE && t - moved > AWAKE) {
			half_press();
			pressed = t;
		}
		ms(100);
	}
	say("lens log, bytes and 1/10 mm", size, focal);
	return !moved;
}
