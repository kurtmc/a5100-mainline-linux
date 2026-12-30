/*
 * Presses the camera's buttons and turns its wheel in software. For tests.
 *
 * The events go into the real input devices, so everything after the drivers treats them like real ones. That does not work for keys-gpio: its driver
 * (gpio-keys-polled) reports the real buttons at every poll, so a press ends after some ms. For these this makes a device of its own with the same name, so that Android finds the same key layout.
 * It exists until the end of the program. In an emulated machine, which has none of the devices, all are made like this.
 *
 * press STEP ..   STEP: menu up left down right centre play help movie half full wide tele flash   a short press. NAME:MS holds it, and what follows goes on meanwhile
 *                       shoot      half way for 0.8 s, then all the way
 *                       wheel=N    clicks clockwise, below 0 for the other way. wheel=N:MS takes so long for each (60). Says how long it really took from the first click on
 *                       wait=MS
 *                       watch=FILE prints with the time in ms what follows: each press, and each line that a program adds to FILE, such as the log of serve
 */
static const struct { const char *name, *device; unsigned int code; } button[] = {
	{ "centre", "keys-pad", 28 }, { "up", "keys-pad", 103 }, { "left", "keys-pad", 105 }, { "right", "keys-pad", 106 }, { "down", "keys-pad", 108 },
	{ "menu", "ilce5100-front", 139 }, { "play", "ilce5100-front", 207 }, { "flash", "ilce5100-front", 148 }, { "help", "keys-help", 138 },
	{ "wide", "keys-zoom", 0x1a3 }, { "tele", "keys-zoom", 0x1a2 }, { "tele-fast", "keys-zoom", 202 }, { "wide-fast", "keys-zoom", 203 }, { "movie", "keys-gpio", 167 }, { "half", "keys-gpio", 0x210 }, { "full", "keys-gpio", 212 },
};
#define BUTTONS (sizeof(button) / sizeof(*button))
static int ends[BUTTONS];	/* when a held button goes up, in ms. 0: it is up */

static int ms(void) { struct timeval t; gettimeofday(&t, 0); return (t.tv_sec & 0xfffff) * 1000 + t.tv_usec / 1000; }

static void rest(int time);

static int watched = -1;

static void watch(void)
{
	static char line[300];
	static unsigned int at;

	while (watched >= 0 && read(watched, line + at, 1) == 1)
		if (line[at] == '\n' || at == sizeof(line) - 2) {
			line[at] = 0;
			at = 0;
			printf("%d %s\n", ms(), line);
		} else {
			at++;
		}
}

#define OWN_FILE "/dev/input/press-"
#define WHEEL "ilce5100-wheel"
static struct { const char *name; int fd; } own[5];

/* A device of our own in place of this one */
static int own_device(const char *device)
{
	char path[64], name[64], new[96];
	static struct { char name[80]; unsigned short id[4]; unsigned int effects; int axes[4 * 64]; } about = { "", { 0x19 /* BUS_HOST */ } };	/* struct uinput_user_dev */
	unsigned int n = 0;
	int fd;

	for (; own[n].name; n++)
		if (!strcmp(own[n].name, device))
			return own[n].fd;
	snprintf(about.name, sizeof(about.name), "%s", device);
	fd = open("/dev/uinput", O_WRONLY);
	if (!strcmp(device, WHEEL)) {
		ioctl(fd, 0x40045564, 2);	/* UI_SET_EVBIT, EV_REL */
		ioctl(fd, 0x40045566, 8);	/* UI_SET_RELBIT, REL_WHEEL */
	} else {
		ioctl(fd, 0x40045564, 1);	/* EV_KEY */
	}
	for (unsigned int i = 0; i < BUTTONS; i++)
		if (!strcmp(button[i].device, device))
			ioctl(fd, 0x40045565, button[i].code);	/* UI_SET_KEYBIT */
	if (write(fd, &about, sizeof(about)) != sizeof(about) || ioctl(fd, 0x5501, 0)) {	/* UI_DEV_CREATE */
		printf("no input device of our own\n");
		exit(1);
	}
	own[n].name = device;
	own[n].fd = fd;
	/* Android may not open the new file, and it tries only when a file appears. So give it the rights of the others and let it appear again with another name. */
	for (int i = 15; i >= 0; i--) {
		int is, n;

		snprintf(path, 64, "/sys/class/input/event%d/device/name", i);
		is = open(path, O_RDONLY);
		if (is < 0)
			continue;
		n = read(is, name, 63);
		close(is);
		name[n > 0 ? n - 1 : 0] = 0;
		if (strcmp(name, device))
			continue;
		snprintf(path, 64, "/dev/input/event%d", i);
		snprintf(new, 96, OWN_FILE "%s", device);
		unlink(new);
		if (chown(path, 0, 1004) || chmod(path, 0660) || link(path, new))
			printf("Android will not see the input device of our own\n");
		unlink(path);	/* else an Android that could open it gets everything twice */
		break;
	}
	rest(1500);	/* until Android has seen it */
	return fd;
}

static void event(const char *device, int type, int code, int value)
{
	struct { unsigned int time[2]; unsigned short type, code; int value; } e[2] = { { { 0 }, type, code, value }, { { 0 }, 0, 0, 0 } };
	char path[64], name[64];
	int fd = -1, made = 0;

	for (unsigned int n = 0; own[n].name; n++)
		made |= !strcmp(own[n].name, device);	/* a busy computer needs longer to look through all files than for a quick turn of the wheel */
	for (int i = 0; i < 16 && !made && strcmp(device, "keys-gpio"); i++) {
		int n;

		snprintf(path, 64, "/sys/class/input/event%d/device/name", i);
		fd = open(path, O_RDONLY);
		if (fd < 0)
			continue;
		n = read(fd, name, 63);
		close(fd);
		name[n > 0 ? n - 1 : 0] = 0;
		if (strcmp(name, device))
			continue;
		snprintf(path, 64, "/dev/input/event%d", i);
		fd = open(path, O_WRONLY);
		if (fd >= 0) {
			n = write(fd, e, sizeof(e));
			close(fd);
			if (n == sizeof(e))
				return;
		}
	}
	fd = own_device(device);
	if (watched >= 0)
		printf("%d button %d %s\n", ms(), code, value ? "down" : "up");
	if (write(fd, e, sizeof(e)) == sizeof(e))
		return;
	printf("the input device of our own does not take it\n");
	exit(1);
}

static void rest(int time)
{
	for (int end = ms() + time; ;) {
		int now = ms();

		watch();
		for (unsigned int i = 0; i < BUTTONS; i++)
			if (ends[i] && now >= ends[i]) {
				event(button[i].device, 1, button[i].code, 0);
				ends[i] = 0;
			}
		if (now >= end)
			return;
		usleep(2000);
	}
}

static void hold(const char *name, int time)
{
	for (unsigned int i = 0; i < BUTTONS; i++)
		if (!strcmp(button[i].name, name)) {
			event(button[i].device, 1, button[i].code, 1);
			ends[i] = ms() + time;
			return;
		}
	printf("no button %s\n", name);
	exit(2);
}

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		char *v = strchr(argv[i], ':');

		if (!strncmp(argv[i], "watch=", 6)) {
			watched = open(argv[i] + 6, O_RDONLY);
			lseek(watched, 0, SEEK_END);
		} else if (!strncmp(argv[i], "wait=", 5)) {
			rest(atoi(argv[i] + 5));
		} else if (!strncmp(argv[i], "wheel=", 6)) {
			int n = atoi(argv[i] + 6), each = v ? atoi(v + 1) : 60, begin = 0;

			for (; n; n -= n > 0 ? 1 : -1) {
				event(WHEEL, 2, 8 /* REL_WHEEL */, n > 0 ? -1 : 1);	/* as the driver does it */
				if (!begin)
					begin = ms();
				rest(each);
			}
			printf("wheel: %d ms\n", ms() - begin);
		} else if (!strcmp(argv[i], "shoot")) {
			hold("half", 1000);
			rest(800);
			hold("full", 150);
			rest(300);
		} else if (v) {
			*v = 0;
			hold(argv[i], atoi(v + 1));
		} else {
			hold(argv[i], 80);
			rest(250);
		}
	}
	for (unsigned int i = 0; i < BUTTONS; i++)
		while (ends[i])
			rest(5);
	for (unsigned int n = 0; own[n].name; n++) {
		char path[96];

		snprintf(path, 96, OWN_FILE "%s", own[n].name);
		unlink(path);
	}
	return 0;
}
