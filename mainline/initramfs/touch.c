/* The touch panel: I2C controller 0xf2401000, chip 0x1b. The order of the register accesses is the one of Sony's i2c.ko, with polling in place of the interrupt.
 * touch look             the clocks, pins and bus lines, nothing is written
 * touch read N MS        read the 32 bytes of finger data N times, every MS milliseconds. Prints them when they change.
 * touch start            the steps Sony takes after power on: reset pin up, two settings
 * touch regs FROM COUNT  read registers of the chip
 */
typedef unsigned int u32; typedef unsigned short u16; typedef unsigned char u8;
#define CLOCKS 0xf2a30000
#define I2C 0xf2401000
#define PINS 0xf2910000
enum { STATUS = 0, COMMAND = 4, COUNT = 8, FIFO = 0xc, CLOCK_HIGH = 0x10, CLOCK_LOW = 0x14, ENABLE = 0x1c, FINISH = 0x20, PREPARE = 0x24, FLAG = 0x28, FLAG_ENABLE = 0x2c, OWN = 0x34, LINES = 0x38 };
enum { GO = 0x80, START = 1, STOP = 2, SEND = 4, RECEIVE = 8 };
static volatile u8 *i2c, *clocks, *pins;

static volatile u8 *map(u32 at)
{
	static int fd = -1;
	if (fd < 0) fd = open("/dev/mem", O_RDWR | O_SYNC, 0);
	void *p = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, at);
	if (p == MAP_FAILED) { printf("cannot map %x\n", at); exit(1); }
	return p;
}
static u32 rd32(volatile u8 *b, u32 at) { return *(volatile u32 *)(b + at); }
static void wr32(volatile u8 *b, u32 at, u32 v) { *(volatile u32 *)(b + at) = v; }
static u16 rd(u32 at) { return *(volatile u16 *)(i2c + at); }
static void put(u32 at, u16 v) { *(volatile u16 *)(i2c + at) = v; }
static int us(void) { struct timeval t; gettimeofday(&t, 0); return t.tv_sec * 1000000 + t.tv_usec; }
static int ready(u32 at) { for (int t = us(); rd(at) & 0x8000;) if (us() - t > 2000) { printf("register %x stays busy\n", at); return -1; } return 0; }
static int wr(u32 at, u16 v) { if (ready(at)) return -1; put(at, v); return 0; }
static void end(void) { put(OWN, 0); put(FINISH, 1); put(FLAG_ENABLE, 0); wr(ENABLE, 0); }

/* One piece of at most 16 bytes, including the address. Returns 0, or a negative number that says what went wrong. */
static int piece(u16 what, const u8 *out, u8 *in, int n)
{
	put(PREPARE, 1);
	if (what & SEND) for (int i = 0; i < n; i++) put(FIFO, out[i]);
	if (wr(COUNT, n - 1 & 15)) return -1;
	if (rd(FLAG) && wr(FLAG, 1)) return -1;
	if (wr(COMMAND, what)) return -1;
	for (int t = us(); !(rd(FLAG) & 1);) if (us() - t > 20000) { printf("no end: status %x flag %x lines %x\n", rd(STATUS), rd(FLAG), rd(LINES)); return -2; }
	if (ready(FLAG)) return -1;
	put(FLAG, rd(FLAG) | 1);
	u16 status = rd(STATUS);
	if (status & 0x20) { put(STATUS, 0x20); return -3; }
	if ((rd(COUNT) >> 4 & 15) + 1 != n) { printf("moved %d of %d bytes\n", (rd(COUNT) >> 4 & 15) + 1, n); return -4; }
	if (what & RECEIVE) for (int i = 0; i < n; i++) in[i] = rd(FIFO);
	return 0;
}
static int begin(void)
{
	if (wr(ENABLE, 1) || ready(ENABLE)) return -1;
	if (!(rd(ENABLE) & 1)) { printf("does not switch on: %x\n", rd(ENABLE)); return -1; }
	put(FLAG_ENABLE, 1);
	if (wr(CLOCK_HIGH, 0x35) || wr(CLOCK_LOW, 0x35)) return -1;
	if (rd(LINES) != 3) { printf("bus lines are %x, not 3\n", rd(LINES)); return -1; }
	put(OWN, 1);
	return 0;
}
/* Write n bytes (at most 15), then read m. */
static int transfer(const u8 *w, int n, u8 *r, int m)
{
	u8 b[16] = { 0x1b << 1 };
	int e = begin();

	for (int i = 0; i < n; i++) b[i + 1] = w[i];
	if (!e) e = piece(GO | START | SEND | (m ? 0 : STOP), b, 0, n + 1);
	if (!e && m) {
		b[0] = 0x1b << 1 | 1;
		e = piece(GO | START | SEND, b, 0, 1);
		for (int at = 0; !e && at < m; at += 16) { int k = m - at > 16 ? 16 : m - at; e = piece(GO | RECEIVE | (at + k == m ? STOP : 0), 0, r + at, k); }
	}
	end();
	return e;
}
static int get(u8 reg, u8 *to, int n) { return transfer(&reg, 1, to, n); }
static int set_bits(u8 reg, u8 bits)
{
	u8 b[2] = { reg }; int e = get(reg, b + 1, 1);
	printf("register %02x: %d, %02x", reg, e, b[1]); if (e) return printf("\n"), e;
	b[1] |= bits; e = transfer(b, 2, 0, 0); if (!e) e = get(reg, b + 1, 1);
	printf(" -> %02x (%d)\n", b[1], e); return e;
}
static void look(void)
{
	printf("clocks: 40 %08x (bit 1), 60 %08x (bit 17), b0 %08x (bit 3)\n", rd32(clocks, 0x40), rd32(clocks, 0x60), rd32(clocks, 0xb0));
	for (int bank = 0; bank <= 5; bank += 5) { printf("pins %d:", bank); for (int i = 0; i < 0x60; i += 16) printf(" %02x=%08x", i, rd32(pins, bank * 0x100 + i)); printf("\n"); }
}
int main(int argc, char **argv)
{
	u8 b[32], was[32]; char what = argc > 1 ? argv[1][0] : 0;

	clocks = map(CLOCKS); pins = map(PINS); i2c = map(I2C);
	if (what == 'l') { look(); return 0; }
	if (!what) return 2;
	wr32(clocks, 0x44, 1 << 1); wr32(clocks, 0x64, 1 << 17); wr32(clocks, 0xb4, 1 << 3); usleep(1000);
	printf("bus lines %x, status %x, enable %x\n", rd(LINES), rd(STATUS), rd(ENABLE));
	if (argv[1][0] == 's') {
		wr32(pins, 0x544, 1 << 10); usleep(150000); if (set_bits(0x6c, 1)) return 1;
		usleep(100000); if (set_bits(0x37, 0x80)) return 1;
		usleep(20000); return 0;
	}
	if (argv[1][0] == 'r' && argv[1][2] == 'g' && argc == 4) {
		int from = strtoul(argv[2], 0, 0), n = strtoul(argv[3], 0, 0);
		for (int i = 0; i < n; i += 16) { int e = get(from + i, b, 16); printf("%02x: (%d)", from + i, e); for (int k = 0; k < 16; k++) printf(" %02x", b[k]); printf("\n"); }
		return 0;
	}
	if (argc != 4) return 2;
	for (int n = strtoul(argv[2], 0, 0), i = 0, t = us(); i < n; i++) {
		int e = get(0x12, b, 32), same = i && !e;
		for (int k = 0; k < 32; k++) same = same && b[k] == was[k];
		if (!same) { printf("%6d ms (%d) pin %d:", (us() - t) / 1000, e, rd32(pins, 0x10) >> 2 & 1); for (int k = 0; k < 32; k++) { printf(" %02x", b[k]); was[k] = b[k]; } printf("\n"); fflush(stdout); }
		if (e < -3 && i > 3) return 1;
		usleep(strtoul(argv[3], 0, 0) * 1000);
	}
	return 0;
}
