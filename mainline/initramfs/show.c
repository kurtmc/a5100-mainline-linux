/*
 * show FILE SECONDS: put a raw 640x480 picture (16 bits a pixel, red green blue opacity, 4 bits each) on the camera's screen.
 * The reader of the screen's picture (0xf3441300) works through one picture and stops, so it is started again for every frame, as Sony's software does.
 * The display must already be set up, as Sony leaves it after a normal start, and the panel awake.
 */
#define PICTURE_REG	0x1320
#define READER		0x1300
#define SIZE		(640 * 480 * 2)

int main(int argc, char **argv)
{
	int mem = open("/dev/mem", O_RDWR | O_SYNC, 0), in = argc == 3 ? open(argv[1], O_RDONLY, 0) : -1;
	volatile unsigned int *reader, *timing, *to;
	static unsigned int line[SIZE / 4];
	unsigned int address, got = 0, last;
	long n;

	if (mem < 0 || in < 0) {
		printf("usage: show FILE SECONDS\n");
		return 1;
	}
	while (got < SIZE && (n = read(in, (char *)line + got, SIZE - got)) > 0)
		got += n;
	reader = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, mem, 0xf3441000);
	timing = mmap(0, 4096, PROT_READ, MAP_SHARED, mem, 0xf3402000);
	if (got != SIZE || reader == MAP_FAILED || timing == MAP_FAILED) {
		printf("picture is %u bytes, need %u\n", got, SIZE);
		return 1;
	}
	address = reader[(PICTURE_REG & 4095) / 4];
	if (address < 0x90000000 || address >= 0x9c000000) {	/* memory mainline does not use */
		printf("unexpected picture address %08x\n", address);
		return 1;
	}
	to = mmap(0, SIZE + 4096, PROT_READ | PROT_WRITE, MAP_SHARED, mem, address & ~4095u);
	if (to == MAP_FAILED)
		return 1;
	for (unsigned int i = 0; i < SIZE / 4; i++)
		to[(address & 4095) / 4 + i] = line[i];
	last = timing[0x98 / 4];
	for (unsigned int frames = 50 * strtoul(argv[2], 0, 10); frames--;) {
		while (timing[0x98 / 4] == last)
			usleep(500);
		last = timing[0x98 / 4];
		reader[(READER & 4095) / 4] = 3;
	}
	return 0;
}
