/* First program the kernel runs. No C library, so it works before anything else does. */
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

enum { SYS_read = 3, SYS_write = 4, SYS_open = 5, SYS_close = 6, SYS_mount = 21, SYS_reboot = 88, SYS_syslog = 103, SYS_nanosleep = 162 };

static void say(const char *s)
{
	long n = 0;
	while (s[n])
		n++;
	sys(SYS_write, 1, (long)s, n, 0, 0);
}

static void show(const char *path)
{
	char buf[512];
	long n, fd = sys(SYS_open, (long)path, 0, 0, 0, 0);
	if (fd < 0)
		return;
	while ((n = sys(SYS_read, fd, (long)buf, sizeof buf, 0, 0)) > 0)
		sys(SYS_write, 1, (long)buf, n, 0, 0);
	sys(SYS_close, fd, 0, 0, 0, 0);
}

/* The USB console only shows messages from after it came up, so print the whole kernel log. */
static void show_kernel_log(void)
{
	static char log[128 << 10];
	long n = sys(SYS_syslog, 3, (long)log, sizeof log, 0, 0);

	for (long done = 0; done < n;) {
		long k = sys(SYS_write, 1, (long)(log + done), n - done, 0, 0);
		if (k <= 0)
			break;
		done += k;
	}
}

void _start(void)
{
	say("\nA5100-INIT: mainline userspace is running\n");
	sys(SYS_mount, (long)"proc", (long)"/proc", (long)"proc", 0, 0);
	show("/proc/version");
	show("/proc/cpuinfo");
	show("/proc/iomem");
	show("/proc/interrupts");
	say("A5100-INIT: kernel log follows\n");
	show_kernel_log();
	/* Stay up until someone answers. The loader's watchdog restarts the camera if nobody does. */
	say("A5100-INIT: send me a line\n");
	char line[128];
	long n = sys(SYS_read, 0, (long)line, sizeof line, 0, 0);
	say("A5100-INIT: heard ");
	if (n > 0)
		sys(SYS_write, 1, (long)line, n, 0, 0);
	say("A5100-INIT: done\n");
	struct { long sec, nsec; } pause = { 1, 0 };
	sys(SYS_nanosleep, (long)&pause, 0, 0, 0, 0);
	sys(SYS_reboot, 0xfee1dead, 672274793, 0x01234567, 0, 0);
	for (;;)
		;
}
