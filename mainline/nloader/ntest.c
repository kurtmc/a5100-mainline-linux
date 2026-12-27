/* Emulator test for the normal-boot loader: stage the payload at 0x91000000 and insmod the dry-run module. No C library. */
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
	if (fd < 0) {
		say("NTEST: cannot open the module\n");
		return;
	}
	while ((n = sys(SYS_read, fd, (long)(image + size), sizeof image - size, 0, 0)) > 0)
		size += n;
	sys(SYS_close, fd, 0, 0, 0, 0);
	say("NTEST: loading ");
	say(path);
	long err = -sys(SYS_init_module, (long)image, size, (long)"", 0, 0);
	char digits[] = "\nNTEST: returned error 000\n";
	digits[24] += err / 100 % 10;
	digits[25] += err / 10 % 10;
	digits[26] += err % 10;
	say(digits);
}

/* Put the payload where the module expects it (physical 0x91000000). */
static void stage(void)
{
	long long pos;
	long n, in = sys(SYS_open, (long)"/payload.bin", 0, 0, 0, 0), mem = sys(SYS_open, (long)"/dev/mem", 1, 0, 0, 0);

	if (in < 0 || mem < 0) {
		say("NTEST: cannot open payload or /dev/mem\n");
		return;
	}
	sys(SYS_llseek, mem, 0, 0x91000000, (long)&pos, 0);
	while ((n = sys(SYS_read, in, (long)image, 4096, 0, 0)) > 0)
		if (sys(SYS_write, mem, (long)image, n, 0, 0) != n)
			say("NTEST: cannot write to RAM\n");
	sys(SYS_close, in, 0, 0, 0, 0);
	sys(SYS_close, mem, 0, 0, 0, 0);
}

void _start(void)
{
	say("\nNTEST: running on Sony's kernel\n");
	stage();
	load("/ncheck.ko");	/* dry run: validates and returns error 125, never jumps */
	say("NTEST: done\n");
	for (;;)
		;
}
