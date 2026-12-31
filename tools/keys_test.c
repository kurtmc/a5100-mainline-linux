/*
 * How long the shutter button needs from its pin to a program, in the camera's own kernel on the emulated camera (tools/keys_test.sh). The emulator has a place for the state of each bank's pins, which the chip has not.
 * This is the only program of the machine. It prints for quiet and for busy processors: how long after the pin the event came, and which time the event says itself, and how often one press gave more or less than one.
 */
#include <linux/input.h>
#include <sys/mount.h>
#include <sys/mman.h>
#include <sys/reboot.h>

enum { REST = 0xed0a, HALF = 0xed08, FULL = 0xcd08, ROUNDS = 100 };
static volatile unsigned int *pins;
static int keys;

static unsigned int us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (unsigned int)t.tv_sec * 1000000u + (unsigned int)t.tv_nsec / 1000u;
}

static void rest(unsigned int time)
{
	struct timespec t = { 0, time * 1000 };

	nanosleep(&t, 0);
}

/* The next event of a key: its code, or 0 after some time. */
static int next(int *value, unsigned int *at, unsigned int *says, int patience)
{
	struct { unsigned long s, us; unsigned short type, code; int value; } e;
	struct pollfd p = { .fd = keys, .events = POLLIN };

	while (poll(&p, 1, patience) > 0 && read(keys, &e, sizeof(e)) == sizeof(e)) {
		*at = us();
		*says = (unsigned int)e.s * 1000000u + (unsigned int)e.us;
		*value = e.value;
		if (e.type == EV_KEY)
			return e.code;
	}
	return 0;
}

static void sort(unsigned int *a, int n)
{
	for (int i = 1; i < n; i++)
		for (int j = i; j && a[j - 1] > a[j]; j--) {
			unsigned int x = a[j];

			a[j] = a[j - 1];
			a[j - 1] = x;
		}
}

static void measure(const char *what)
{
	static unsigned int late[ROUNDS], off[ROUNDS];
	unsigned int began, at, says, wrong = 0;
	int value, n = 0;

	for (int i = 0; i < ROUNDS; i++) {
		int bounces = i & 1;	/* every second press has a bad contact: 0.4 ms at the beginning and 3 ms at the end */

		rest(20000 + i * 7919 % 10000);
		began = us();
		*pins = HALF;
		if (bounces) {
			rest(200);
			*pins = REST;
			rest(200);
			*pins = HALF;
		}
		if (next(&value, &at, &says, 500) == 0x210 && value == 1) {
			late[n] = at - began;
			off[n++] = says - began;
		} else {
			wrong++;
		}
		rest(30000);
		*pins = REST;
		if (bounces) {
			rest(1500);
			*pins = HALF;
			rest(1500);
			*pins = REST;
		}
		if (next(&value, &at, &says, 500) != 0x210 || value)
			wrong++;
		while (next(&value, &at, &says, 40))
			wrong++;
	}
	sort(late, n);
	sort(off, n);
	if (n)
		printf("KEYS %s: %d presses, the program hears it after %u us (median), %u (9 of 10), %u (most). The event says %u us, most %u. %u wrong\n", what, n, late[n / 2], late[n * 9 / 10], late[n - 1], off[n / 2], off[n - 1], wrong);
	else
		printf("KEYS %s: nothing\n", what);
}

/* Each button by itself, and all three at once */
static void each(void)
{
	static const struct { unsigned int at, down, up, code; } one[] = { { 0, HALF, REST, 0x210 }, { 0, 0xcd0a, REST, 212 }, { 0xa00 / 4, 0, 0x400, 167 } };
	unsigned int at, says, wrong = 0, seen = 0;
	int value;

	for (int i = 0; i < 3; i++) {
		pins[one[i].at] = one[i].down;
		wrong += next(&value, &at, &says, 500) != (int)one[i].code || value != 1;
		pins[one[i].at] = one[i].up;
		wrong += next(&value, &at, &says, 500) != (int)one[i].code || value;
	}
	pins[0] = FULL;
	pins[one[2].at] = 0;
	for (int i = 0; i < 3; i++)
		seen += next(&value, &at, &says, 500);
	pins[0] = REST;
	pins[one[2].at] = 0x400;
	for (int i = 0; i < 3; i++)
		seen -= next(&value, &at, &says, 500);
	printf("KEYS each: %u wrong\n", wrong + !!seen);
}

int main(void)
{
	struct { int sched_priority; } p = { 10 };	/* as serve.c */
	int clock = CLOCK_MONOTONIC, memory;
	char name[80], is[20];

	mount("dev", "/dev", "devtmpfs", 0, 0);
	memory = open("/dev/mem", O_RDWR | O_SYNC);
	pins = (volatile unsigned int *)((char *)mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0xf2910000) + 0x50);
	for (int i = 0; i < 16; i++) {
		snprintf(name, sizeof(name), "/dev/input/event%d", i);
		keys = open(name, O_RDONLY);
		if (keys >= 0 && ioctl(keys, 0x80004506u | (sizeof(is) - 1) << 16, is) >= 0 && !strcmp(is, "keys-gpio"))
			break;
	}
	ioctl(keys, EVIOCSCLOCKID, &clock);
	syscall(__NR_sched_setscheduler, 0, 1 /* SCHED_FIFO */, &p);
	each();
	measure("quiet");
	for (int i = 0; i < 8; i++)
		if (!fork()) {
			p.sched_priority = 0;
			syscall(__NR_sched_setscheduler, 0, 0, &p);
			for (volatile unsigned int n = 0;; n++)
				;
		}
	measure("busy");
	printf("KEYS end\n");
	reboot(RB_POWER_OFF);
	for (;;)
		rest(100000);
}
