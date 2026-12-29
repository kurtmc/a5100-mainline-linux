/*
 * Presses the camera's buttons and turns its wheel in software. For tests.
 *
 * The events go into the real input devices, so everything after the drivers treats them like real ones. That does not work for keys-gpio: its driver
 * (gpio-keys-polled) reports the real buttons at every poll, so a press ends after some ms. For these this makes a device of its own with the same name, so that Android finds the same key layout.
 * It exists until the end of the program.
 *
 * press STEP ..   STEP: menu up left down right centre play help movie half full wide tele flash   a short press. NAME:MS holds it, and what follows goes on meanwhile
 *                       shoot      half way for 0.8 s, then all the way
 *                       wheel=N    clicks clockwise, below 0 for the other way
 *                       wait=MS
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

#define OWN_FILE "/dev/input/press"

/* A device of our own in place of keys-gpio */
static int own_device(void)
{
	char path[64], name[64];
	static struct { char name[80]; unsigned short id[4]; unsigned int effects; int axes[4 * 64]; } about = { "keys-gpio", { 0x19 /* BUS_HOST */ } };	/* struct uinput_user_dev */
	static int fd = -1;

	if (fd >= 0)
		return fd;
	fd = open("/dev/uinput", O_WRONLY);
	ioctl(fd, 0x40045564, 1);	/* UI_SET_EVBIT, EV_KEY */
	for (unsigned int i = 0; i < BUTTONS; i++)
		if (!strcmp(button[i].device, about.name))
			ioctl(fd, 0x40045565, button[i].code);	/* UI_SET_KEYBIT */
	if (write(fd, &about, sizeof(about)) != sizeof(about) || ioctl(fd, 0x5501, 0)) {	/* UI_DEV_CREATE */
		printf("no input device of our own\n");
		exit(1);
	}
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
		if (strcmp(name, about.name))
			continue;
		snprintf(path, 64, "/dev/input/event%d", i);
		unlink(OWN_FILE);
		if (chown(path, 0, 1004) || chmod(path, 0660) || link(path, OWN_FILE))
			printf("Android will not see the input device of our own\n");
		break;
	}
	rest(1500);	/* until Android has seen it */
	return fd;
}

static void event(const char *device, int type, int code, int value)
{
	struct { unsigned int time[2]; unsigned short type, code; int value; } e[2] = { { { 0 }, type, code, value }, { { 0 }, 0, 0, 0 } };
	char path[64], name[64];
	int fd = -1;

	if (!strcmp(device, "keys-gpio")) {
		if (write(own_device(), e, sizeof(e)) == sizeof(e))
			return;
		printf("the input device of our own does not take it\n");
		exit(1);
	}
	for (int i = 0; i < 16; i++) {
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
	printf("no input device %s\n", device);
	exit(1);
}

static void rest(int time)
{
	for (int end = ms() + time; ;) {
		int now = ms();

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

		if (!strncmp(argv[i], "wait=", 5)) {
			rest(atoi(argv[i] + 5));
		} else if (!strncmp(argv[i], "wheel=", 6)) {
			int n = atoi(argv[i] + 6);

			for (; n; n -= n > 0 ? 1 : -1) {
				event("ilce5100-wheel", 2, 8 /* REL_WHEEL */, n > 0 ? -1 : 1);	/* as the driver does it */
				rest(60);
			}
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
	unlink(OWN_FILE);
	return 0;
}
