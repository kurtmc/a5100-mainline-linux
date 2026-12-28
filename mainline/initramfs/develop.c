/*
 * develop MEM PICTURE..: let Sony's live view turn raw pictures from files into colour pictures. For Sony's 3.0 system while live view runs, no C library.
 * After each picture an engine reads the raw data through one of two lists in memory, one for each raw buffer. Sony's software builds the lists again for every picture.
 * This puts a raw picture into the part of a buffer that live view does not use and changes the lists as fast as it can, so that they lead there by the time the engine reads them.
 * Then it copies the colour pictures that come out. When it stops, Sony's software puts the lists right with the next pictures.
 * MEM is /dev/mem. It only touches ordinary memory, no register and no flash. The results stay in the unused parts of the raw buffers, where mainline finds them (tools/live_takeover.py).
 */
#define RAW_A		0x94a28800u
#define RAW_B		0x94cd9000u
#define RAW_SIZE	(570 * 1152u)	/* what live view uses of a buffer of 0x2b0800 */
#define LIVE_A		0x93022000u
#define LIVE_B		0x930ed800u
#define LIVE_SIZE	(640 * 360 * 2u)
#define LISTS		0x96190000u
#define STRIPS		16	/* the engine works in strips of 64 pixels, each has its own source address */
#define ON_BUS(a)	((a) - 0x80000000u)
#define SPARE		0x100000u	/* a raw picture */
#define SETTLE		700	/* ms until both colour buffers hold the new picture. They change every 80 ms */
#define RESULT_1	0x1a8000u
#define RESULT_2	0x218800u
#define REPORT		(RAW_A + 0xa8000u)
#define MAGIC		0x4c564544u

static const struct { unsigned int first, raw; } lists[2] = { { 0x96191c04, RAW_B }, { 0x9619b404, RAW_A } };
#define MAX_PICTURES	2
static const unsigned int results[MAX_PICTURES][2] = { { RAW_A + RESULT_1, RAW_A + RESULT_2 }, { RAW_B + RESULT_1, RAW_B + RESULT_2 } };
static int mem;
static unsigned int picture[RAW_SIZE / 4];

static unsigned int now(void)	/* ms. The newer calls that nolibc would use are missing in Sony's 3.0 kernel */
{
	struct { long sec, usec; } t;
#ifdef __arm__
	register long r7 asm("r7") = 78;
	register long r0 asm("r0") = (long)&t;
	register long r1 asm("r1") = 0;

	asm volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1) : "memory");
#else
	gettimeofday((void *)&t, 0);
#endif
	return t.sec * 1000 + t.usec / 1000;
}

static volatile unsigned int *at(unsigned int address, unsigned int size)
{
	unsigned int skip = address & 4095;
	char *p = mmap(0, (skip + size + 4095) & ~4095u, PROT_READ | PROT_WRITE, MAP_SHARED, mem, address - skip);

	if (p == MAP_FAILED) {
		printf("cannot map %x\n", address);
		exit(3);
	}
	return (volatile unsigned int *)(p + skip);
}

static void copy(volatile unsigned int *to, const volatile unsigned int *from, unsigned int size)
{
	for (unsigned int i = 0; i < size / 4; i++)
		to[i] = from[i];
}

/* How many of the 32 addresses in the lists lead to the raw pictures at a (list 1) and b (list 0). With set, corrects the others. */
static unsigned int sources(volatile unsigned int *list, unsigned int a, unsigned int b, int set)
{
	unsigned int good = 0;

	for (int l = 0; l < 2; l++)
		for (unsigned int s = 0; s < STRIPS; s++) {
			volatile unsigned int *word = list + (lists[l].first - LISTS) / 4 + s * 0x70 / 4;
			unsigned int want = ON_BUS(lists[l].raw == RAW_A ? a : b) + 64 * s;

			if (*word == want)
				good++;
			else if (set)
				*word = want;
		}
	return good;
}

int main(int argc, char **argv)
{
	volatile unsigned int *list, *live[2], *spare, *report;
	unsigned int n;

	if (argc < 3 || argc > 2 + MAX_PICTURES)
		return 1;
	mem = open(argv[1], O_RDWR | O_SYNC, 0);
	if (mem < 0)
		return 2;
	list = at(LISTS, 0x10000);
	live[0] = at(LIVE_A, LIVE_SIZE);
	live[1] = at(LIVE_B, LIVE_SIZE);
	spare = at(RAW_A + SPARE, RAW_SIZE);
	report = at(REPORT, 64);
	for (int i = 0; i < 16; i++)
		report[i] = 0;
	report[0] = MAGIC;
	n = sources(list, RAW_A, RAW_B, 0);
	if (n != 2 * STRIPS) {
		printf("the lists are not as expected, %u of %u addresses fit: nothing changed\n", n, 2 * STRIPS);
		return 4;
	}
	for (int i = 0; i < argc - 2; i++) {
		int in = open(argv[2 + i], O_RDONLY, 0);
		unsigned int got = 0, end, looks = 0, rebuilt = 0;
		long part = 0;

		while (in >= 0 && got < RAW_SIZE && (part = read(in, (char *)picture + got, RAW_SIZE - got)) > 0)
			got += part;
		close(in);
		if (got != RAW_SIZE) {
			printf("%s: only %u bytes\n", argv[2 + i], got);
			break;
		}
		copy(spare, picture, RAW_SIZE);
		sources(list, RAW_A + SPARE, RAW_A + SPARE, 1);
		for (end = now() + SETTLE; (int)(end - now()) > 0; )
			for (int k = 0; k < 100; k++, looks++)
				rebuilt += sources(list, RAW_A + SPARE, RAW_A + SPARE, 1) != 2 * STRIPS;
		for (int b = 0; b < 2; b++) {	/* the lists must stay changed meanwhile, or Sony's next picture overwrites this one */
			volatile unsigned int *to = at(results[i][b], LIVE_SIZE);

			for (unsigned int w = 0; w < LIVE_SIZE / 4; w += 64, looks++) {
				rebuilt += sources(list, RAW_A + SPARE, RAW_A + SPARE, 1) != 2 * STRIPS;
				copy(to + w, live[b] + w, 256);
			}
		}
		printf("%s developed, looked %u times, found the lists rebuilt %u times\n", argv[2 + i], looks, rebuilt);
		report[1] = i + 1;
		report[2 + 2 * i] = looks;
		report[3 + 2 * i] = rebuilt;
	}
	sources(list, RAW_A, RAW_B, 1);
	n = sources(list, RAW_A, RAW_B, 0);
	report[8] = n;
	printf("lists restored, %u of %u\n", n, 2 * STRIPS);
	return n == 2 * STRIPS ? 0 : 5;
}
