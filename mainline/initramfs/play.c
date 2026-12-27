/*
 * play FILE: run a hardware script through /dev/mem. It stops at the first check that fails, before touching anything else.
 *
 * say TEXT | ms N | r ADDR | w ADDR KEEP VALUE (new = old & KEEP | VALUE, KEEP 0 does not read)
 * poll ADDR MASK VALUE MS | frame (wait for the display's next frame) | bars ADDR WIDTH HEIGHT | solid ADDR WIDTH HEIGHT PIXEL
 * block NAME ... end | run NAME TIMES | go NAME SECONDS | watch ADDR MASK (prints changes)
 * pins ADDR MS (which bits of a level register move, and how often)
 * rate MS (speed of the display's line and frame counters)
 * crc ADDR (check a 128-byte reply of the front controller: checksum in bytes 126-127, type 10 in byte 0)
 */
#define FRAMES 0xf3402098
#define MAX_OPS 24000

enum { SAY, MS, READ, WRITE, POLL, FRAME, BARS, SOLID, BLOCK, END, RUN, GO, WATCH, CRC, RATE, PINS };
static const char *const names[] = { "say", "ms", "r", "w", "poll", "frame", "bars", "solid", "block", "end", "run", "go", "watch", "crc", "rate", "pins" };
static struct op { unsigned char what; char *text; unsigned int a[4]; } ops[MAX_OPS];
static int count;
static unsigned int frames;
static char *pages[64];
static unsigned int page_at[64];

static volatile unsigned int *at(unsigned int addr)
{
	static int fd = -1;
	int i;

	for (i = 0; i < 64 && pages[i]; i++)
		if (page_at[i] == (addr & ~4095u))
			return (volatile unsigned int *)(pages[i] + (addr & 4092));
	if (fd < 0)
		fd = open("/dev/mem", O_RDWR | O_SYNC, 0);
	if (i == 64 || (pages[i] = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, addr & ~4095u)) == MAP_FAILED) {
		printf("cannot map %08x\n", addr);
		exit(1);
	}
	page_at[i] = addr & ~4095u;
	return (volatile unsigned int *)(pages[i] + (addr & 4092));
}

static long long now_us(void)
{
	struct timeval t;

	gettimeofday(&t, 0);
	return t.tv_sec * 1000000ll + t.tv_usec;
}

static void wait_for(unsigned int addr, unsigned int mask, unsigned int value, int differ, unsigned int ms, const char *what)
{
	long long end = now_us() + 1000ll * ms;
	unsigned int v;

	while (((v = *at(addr)) & mask) == value ? differ : !differ)
		if (now_us() > end) {
			printf("STOP: %s, %08x reads %08x\n", what, addr, v);
			exit(1);
		}
}

static void pins(unsigned int addr, unsigned int ms)
{
	unsigned int count[32] = { 0 }, v = *at(addr), was = v, high = v, low = ~v, n = 0, moved;
	long long end = now_us() + 1000ll * ms;
	int i;

	while ((n & 1023) || now_us() < end) {
		v = *at(addr);
		moved = v ^ was;
		was = v;
		high |= v;
		low |= ~v;
		n++;
		for (i = 0; moved; i++, moved >>= 1)
			count[i] += moved & 1;
	}
	printf("  %08x: %u looks in %u ms, moving %08x, always high %08x\n   ", addr, n, ms, high & low, high & ~low);
	for (i = 0; i < 32; i++)
		if (count[i])
			printf(" %d:%u", i, count[i]);
	printf("\n");
	fflush(stdout);
}

/* per frame: how long it took and the highest line count seen, plus the time the first 1000 counts took */
static void rate(unsigned int ms)
{
	long long now = now_us(), end = now + 1000ll * ms, begin = now, thousand = 0;
	unsigned int f = *at(FRAMES), f2, line, top = 0, seen = 0;

	for (; now < end && seen < 12; now = now_us()) {
		line = *at(FRAMES - 4) & 0xffff;
		f2 = *at(FRAMES);
		if (f2 == f) {
			if (line > top)
				top = line;
			if (!thousand && line >= 1000)
				thousand = now;
			continue;
		}
		printf("  frame %u: %u us, top count %u, count 1000 at %u us\n", f, (unsigned int)(now - begin), top, thousand ? (unsigned int)(thousand - begin) : 0);
		f = f2; begin = now; top = 0; thousand = 0; seen++;
	}
	printf("  %u frames, now %u us into frame %u at count %u\n", seen, (unsigned int)(now - begin), f, top);
}

static void paint(unsigned int addr, unsigned int w, unsigned int h, int solid, unsigned int pixel)
{
	static const unsigned int bar[8] = { 0xffffffff, 0xffffff00, 0xff00ffff, 0xff00ff00, 0xffff00ff, 0xffff0000, 0xff0000ff, 0xff000000 };
	unsigned int *p = mmap(0, w * h * 4, PROT_READ | PROT_WRITE, MAP_SHARED, open("/dev/mem", O_RDWR | O_SYNC, 0), addr), bad = 0;

	if (p == MAP_FAILED) {
		printf("cannot map the picture at %08x\n", addr);
		exit(1);
	}
	for (int pass = 0; pass < 2; pass++)
		for (unsigned int y = 0; y < h; y++)
			for (unsigned int x = 0, b = 0; x < w; x++) {
				if (b < 7 && x == (b + 1) * (w >> 3))
					b++;
				unsigned int v = solid ? pixel : x < 8 || y < 8 || x >= w - 8 || y >= h - 8 ? 0xffff8000 : bar[b];
				if (!pass)
					((volatile unsigned int *)p)[y * w + x] = v;
				else
					bad += ((volatile unsigned int *)p)[y * w + x] != v;
			}
	printf("picture at %08x, %u pixels read back wrong\n", addr, bad);
	if (bad)
		exit(1);
}

static void check_reply(unsigned int addr)
{
	unsigned int crc = 0xffff, word[32];

	for (int i = 0; i < 32; i++)
		word[i] = at(addr)[i];
	for (int i = 0; i < 126; i++) {
		crc ^= ((unsigned char *)word)[i] << 8;
		for (int k = 0; k < 8; k++)
			crc = (crc << 1 ^ (crc & 0x8000 ? 0x1021 : 0)) & 0xffff;
	}
	if (crc != word[31] >> 16 || (word[0] & 0xff) != 0x10) {
		printf("STOP: not a reply: type %02x, checksum %04x, expected %04x\n", word[0] & 0xff, word[31] >> 16, crc);
		exit(1);
	}
	printf("good reply, checksum %04x\n", crc);
}

static int find(const char *name)
{
	for (int i = 0; i < count; i++)
		if (ops[i].what == BLOCK && !strcmp(ops[i].text, name))
			return i + 1;
	printf("no block %s\n", name);
	exit(1);
}

static int play(int i, int inside)
{
	for (; i < count; i++) {
		struct op *o = &ops[i];
		unsigned int *a = o->a;

		switch (o->what) {
		case SAY: printf("%s\n", o->text); fflush(stdout); usleep(30000); break;
		case MS: usleep(a[0] * 1000); break;
		case READ: printf("  %08x: %08x\n", a[0], *at(a[0])); break;
		case WRITE: *at(a[0]) = a[1] ? (*at(a[0]) & a[1]) | a[2] : a[2]; break;
		case POLL: wait_for(a[0], a[1], a[2], 0, a[3], "it never became ready"); break;
		case FRAME: wait_for(FRAMES, ~0u, *at(FRAMES), 1, 200, "no new frame"); frames++; break;
		case BARS: paint(a[0], a[1], a[2], 0, 0); break;
		case SOLID: paint(a[0], a[1], a[2], 1, a[3]); break;
		case BLOCK: while (ops[i].what != END) i++; break;
		case END: if (inside) return 0; break;
		case RUN: for (unsigned int n = 0, b = find(o->text); n < a[0]; n++) play(b, 1); break;
		case WATCH: {
			static long long begin;
			unsigned int v = *at(a[0]) & a[1];
			if (!begin)
				begin = now_us();
			if (!a[3] || v != a[2])
				printf("%u ms %08x: %08x changed %08x\n", (unsigned int)(now_us() - begin) / 1000, a[0], v, a[3] ? v ^ a[2] : 0);
			fflush(stdout);
			a[2] = v;
			a[3] = 1;
			break;
		}
		case CRC: check_reply(a[0]); break;
		case RATE: rate(a[0]); break;
		case PINS: pins(a[0], a[1]); break;
		case GO: {
			long long end = now_us() + 1000000ll * a[0];
			unsigned int first = frames, n = 0;
			for (int b = find(o->text); now_us() < end; n++) play(b, 1);
			printf("%s ran %u times in %u s, %u display frames\n", o->text, n, a[0], frames - first);
			fflush(stdout);
		}
		}
	}
	return 0;
}

int main(int argc, char **argv)
{
	char *text, *line, *next;
	int fd = argc == 2 ? open(argv[1], O_RDONLY, 0) : -1, size, got = 0, n;

	if (fd < 0 || (size = lseek(fd, 0, SEEK_END)) <= 0 || !(text = malloc(size + 1))) {
		printf("play FILE\n");
		return 2;
	}
	lseek(fd, 0, SEEK_SET);
	while (got < size && (n = read(fd, text + got, size - got)) > 0)
		got += n;
	text[got] = 0;
	for (line = text; line && *line; line = next) {
		struct op *o = &ops[count];
		char *arg;
		unsigned int k;

		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		if (!*line || *line == '#')
			continue;
		arg = strchr(line, ' ');
		if (arg)
			*arg++ = 0;
		for (k = 0; k < sizeof(names) / sizeof(*names) && strcmp(line, names[k]); k++)
			;
		if (k == sizeof(names) / sizeof(*names) || count == MAX_OPS) {
			printf("line not understood: %s\n", line);
			return 2;
		}
		o->what = k;
		o->text = arg;
		if (k == RUN || k == GO) {
			arg = strchr(arg, ' ');
			*arg++ = 0;
		}
		if (k != SAY && k != BLOCK)
			for (n = 0; arg && *arg && n < 4; n++) {
				o->a[n] = strtoul(arg, &arg, k == MS || k == RATE || (k == PINS && n == 1) || k == RUN || k == GO || ((k == BARS || k == SOLID) && (n == 1 || n == 2)) || (k == POLL && n == 3) ? 10 : 16);
				while (*arg == ' ')
					arg++;
			}
		count++;
	}
	printf("%d steps\n", count);
	return play(0, 0);
}
