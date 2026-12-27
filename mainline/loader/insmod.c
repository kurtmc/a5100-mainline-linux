/* Runs as /init on Sony's kernel in the emulator, and loads each module in turn. No C library. */
static long sys(long n, long a, long b, long c, long d, long e)
{
	register long r7 asm("r7") = n;
	register long r0 asm("r0") = a;
	register long r1 asm("r1") = b;
	register long r2 asm("r2") = c;
	register long r3 asm("r3") = d;
	register long r4 asm("r4") = e;
	asm volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4) : "memory");
	return r0;
}

enum { SYS_read = 3, SYS_write = 4, SYS_open = 5, SYS_close = 6, SYS_init_module = 128, SYS_llseek = 140 };

static char image[4 << 20];

static void say(const char *s)
{
	long n = 0;
	while (s[n])
		n++;
	sys(SYS_write, 1, (long)s, n, 0, 0);
}

static void load(const char *path)
{
	long n, size = 0, fd = sys(SYS_open, (long)path, 0, 0, 0, 0);
	if (fd < 0)
		return;
	while ((n = sys(SYS_read, fd, (long)(image + size), sizeof image - size, 0, 0)) > 0)
		size += n;
	sys(SYS_close, fd, 0, 0, 0, 0);
	say("SONY-INIT: loading ");
	say(path);
	long err = -sys(SYS_init_module, (long)image, size, (long)"", 0, 0);
	char digits[] = "\nSONY-INIT: returned error 000\n";
	digits[27] += err / 100 % 10;
	digits[28] += err / 10 % 10;
	digits[29] += err % 10;
	say(digits);
}

/* Put the kernel where the loader expects it, as "dd of=/dev/mem" does on the camera. */
static void stage(void)
{
	long long pos;
	long n, in = sys(SYS_open, (long)"/payload.bin", 0, 0, 0, 0), mem = sys(SYS_open, (long)"/dev/mem", 1, 0, 0, 0);

	sys(SYS_llseek, mem, 0, 0x84000000, (long)&pos, 0);
	while ((n = sys(SYS_read, in, (long)image, 4096, 0, 0)) > 0)
		if (sys(SYS_write, mem, (long)image, n, 0, 0) != n)
			say("SONY-INIT: cannot write to RAM\n");
}

void _start(void)
{
	say("\nSONY-INIT: running on Sony's kernel\n");
	load("/check.ko");	/* must refuse: nothing is there yet */
	stage();
	load("/check.ko");
	load("/boot.ko");
	say("SONY-INIT: done\n");
	for (;;)
		;
}
