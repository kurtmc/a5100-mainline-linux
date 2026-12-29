/* For small programs that run on Sony's 3.0 system: time, a log and the shutter button. PAGE has to be defined. */
#define GPIO		0xf2910000u	/* bank 0, see gpio-cxd90014.c */
#define HALF		(1u << 1)	/* low while the button is half pressed */
#define FULL		(1u << 13)	/* low while it is pressed all the way */

struct when { long sec, usec; };
static int out;		/* the log */

/* Calls that Sony's 3.0 kernel has. The newer ones nolibc would use for time are missing there. */
static long call3(long nr, void *a, void *b, void *c)
{
	register long r7 asm("r7") = nr;
	register long r0 asm("r0") = (long)a;
	register long r1 asm("r1") = (long)b;
	register long r2 asm("r2") = (long)c;

	asm volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2) : "memory");
	return r0;
}

static long call2(long nr, void *a, void *b)
{
	return call3(nr, a, b, 0);
}

static void ms(unsigned int n)
{
	struct { long sec, nsec; } t = { n / 1000, (n % 1000) * 1000000 };

	call2(162, &t, 0);
}

static unsigned int now(void)
{
	static struct when first;
	struct when t;

	call2(78, &t, 0);
	if (!first.sec)
		first = t;
	return (t.sec - first.sec) * 1000 + (t.usec - first.usec) / 1000;
}

static void say(const char *what, unsigned int a, unsigned int b)
{
	char line[128];
	int n = snprintf(line, sizeof(line), "%u ms: %s %u %u\n", now(), what, a, b);

	write(out, line, n);
}

/* Pull the lines low for a moment, as the button does: half way, and with "full" all the way for a photo. Pressing the real button meanwhile does no harm, it connects the same lines to ground. */
static void press(int full)
{
	int mem = open("/dev/mem", O_RDWR | O_SYNC, 0);
	volatile unsigned int *gpio = mmap(0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, mem, GPIO);
	unsigned int lines = full ? HALF | FULL : HALF, output, line;

	close(mem);
	if (gpio == MAP_FAILED) {
		say("cannot map the button", 0, 0);
		return;
	}
	output = gpio[0] & lines;
	line = gpio[0x10 / 4] & lines;
	if (output || line != lines) {	/* not inputs, or pressed already */
		say("no press, output and line", output, line);
	} else {
		gpio[0x48 / 4] = lines;	/* level low */
		gpio[0x04 / 4] = HALF;	/* output */
		ms(full ? 1500 : 400);	/* Sony's software focuses first */
		if (full) {
			gpio[0x04 / 4] = FULL;
			say("photo", 0, 0);
			ms(400);
			gpio[0x08 / 4] = FULL;	/* input again */
		}
		line = gpio[0x10 / 4] & HALF;
		gpio[0x08 / 4] = HALF;
		ms(1);
		say(full ? "full press, line during and after" : "half press, line during and after", line, gpio[0x10 / 4] & lines);
	}
	munmap((void *)gpio, PAGE);
}
