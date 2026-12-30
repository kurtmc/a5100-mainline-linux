/*
 * beat [seconds=6] [every=10] [look] [say=N at=MS]
 *
 * Says every 10 ms that the camera still runs, so that after a freeze the last line tells when it was. It has a processor core of its own, and the times are those of the kernel's log.
 * With each line comes the level of two lines from the power chip, 0.7 (high while it does not allow a photo, and that includes a raised flash) and 0.12 (it has a message). A change of 0.7 is told at once, it is looked for every millisecond.
 * This only reads one register, and Sony's program reads it for both lines while it runs [17470e, 175bc6].
 *
 * look: another process on another core reads the file "flash" of the driver of the buttons every 20 ms, which makes it exchange its two messages, and tells what changes. The driver may come later.
 * say=N at=MS: that process writes N into it, so long after the start. Read the head of drivers/front-cxd90014.c first.
 */
#include "registers.h"

#define LINES	0xf2910010	/* the pins of bank 0 */
#ifndef FLASH
#define FLASH	"/sys/bus/platform/devices/f2405600.front/flash"
#endif

static void tell(const char *what, unsigned int number, unsigned int lines)
{
	char text[100];
	unsigned int now = now_us(), n = snprintf(text, sizeof(text), "%s %u at %u.%u ms: 0.7 %u, 0.12 %u\n", what, number, now / 1000, now / 100 % 10, lines >> 7 & 1, lines >> 12 & 1);

	write(1, text, n);	/* in one piece, there are other processes */
}

static void one_core(unsigned int core)
{
	unsigned long mask = 1ul << core;
	int priority = 5;

	syscall(__NR_sched_setaffinity, 0, sizeof(mask), &mask);
	syscall(__NR_sched_setscheduler, 0, 1 /* SCHED_FIFO */, &priority);
}

static void look(const char *say, unsigned int at, unsigned int us)
{
	static char seen[120], text[120], line[180];
	unsigned int begin = now_us();

	for (; now_us() - begin < us; usleep(20000)) {
		int fd = open(FLASH, O_RDWR), n;

		if (fd < 0)
			continue;
		if (say && now_us() - begin >= at) {
			n = write(fd, say, strlen(say));
			n = snprintf(line, sizeof(line), "%s: said %s\n", n > 0 ? "flash" : "flash: it refuses", say);
			write(1, line, n);
			say = 0;
			lseek(fd, 0, SEEK_SET);
		}
		n = read(fd, text, sizeof(text) - 1);
		close(fd);
		text[n > 0 ? n : 0] = 0;
		if (!strcmp(text, seen))
			continue;
		memcpy(seen, text, sizeof(seen));
		n = snprintf(line, sizeof(line), "flash at %u ms: %s", now_us() / 1000, n > 0 ? text : "no answer\n");
		write(1, line, n);
	}
}

int main(int argc, char **argv)
{
	unsigned int seconds = 6, every = 10, at_ms = 1000, looks = 0, number = 0, begin, lines, before;
	const char *say = 0;
	int child = 0, status;

	for (int i = 1; i < argc; i++)
		if (!strncmp(argv[i], "seconds=", 8))
			seconds = strtoul(argv[i] + 8, 0, 10);
		else if (!strncmp(argv[i], "every=", 6))
			every = strtoul(argv[i] + 6, 0, 10);
		else if (!strcmp(argv[i], "look"))
			looks = 1;
		else if (!strncmp(argv[i], "say=", 4) && argv[i][4] >= '0' && argv[i][4] <= '2' && !argv[i][5])
			say = argv[i] + 4;
		else if (!strncmp(argv[i], "at=", 3))
			at_ms = strtoul(argv[i] + 3, 0, 10);
		else
			return 2;
	if (!seconds || seconds > 600 || !every || every > 1000 || (say && !looks))
		return 2;
	if (looks) {
		child = fork();
		if (!child) {
			one_core(0);
			look(say, at_ms * 1000, seconds * 1000000);
			_exit(0);
		}
	}
	one_core(1);
	begin = now_us();
	for (before = rd(LINES); now_us() - begin < seconds * 1000000; before = lines) {
		lines = rd(LINES);
		if ((lines ^ before) >> 7 & 1)
			tell("CHANGE", number, lines);
		if (now_us() - begin >= number * every * 1000)
			tell("beat", number++, lines);
		usleep(1000);
	}
	if (child > 0)
		waitpid(child, &status, 0);
	return 0;
}
