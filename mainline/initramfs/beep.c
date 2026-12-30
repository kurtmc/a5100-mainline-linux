/*
 * The speaker and the microphones through ALSA (mainline/drivers/sound-cxd90014.c), without any library.
 * beep [HZ [MS [LEVEL]]]	a tone, 1000 Hz for 200 ms at level 1000 of 32767 if nothing is said. Start quiet: the speaker is small
 * beep record FILE [SECONDS]	3 seconds from both microphones into a WAV file, and how loud they were
 * beep volume N | mute N	0 to 15, 0 or 1
 * beep count FRAMES [record]	numbers in place of sound, for the pretend hardware. With "record" it records meanwhile and looks for gaps
 */
#include <sound/asound.h>
#include "divide.h"

#define RATE	48000
#define PERIOD	1024
#define PERIODS	4
static short frames[PERIOD][2];

static int fail(const char *what)
{
	printf("%s: error %d\n", what, errno);
	exit(1);
}

static int node(const char *name, int how)
{
	char path[32];
	int fd;

	/* Android has the nodes in /dev/snd, too */
	snprintf(path, sizeof(path), "/dev/snd/%s", name);
	fd = open(path, how, 0);
	return fd < 0 ? fail(path) : fd;
}

static struct snd_interval *interval(struct snd_pcm_hw_params *p, int n) { return &p->intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL]; }

static int stream(int record)
{
	int fd = node(record ? "pcmC0D0c" : "pcmC0D0p", O_RDWR), i;
	struct snd_pcm_hw_params p = { .rmask = ~0u };
	struct snd_pcm_sw_params s = { .period_step = 1, .avail_min = PERIOD, .start_threshold = record ? 1 : PERIOD * (PERIODS - 1), .stop_threshold = PERIOD * PERIODS };
	static const int fixed[][2] = {
		{ SNDRV_PCM_HW_PARAM_CHANNELS, 2 }, { SNDRV_PCM_HW_PARAM_RATE, RATE }, { SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PERIOD }, { SNDRV_PCM_HW_PARAM_PERIODS, PERIODS },
	};

	for (i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_MASK; i++)
		memset(&p.masks[i], 0xff, sizeof(p.masks[i]));
	for (i = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; i <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; i++)
		interval(&p, i)->max = ~0u;
	memset(p.masks, 0, sizeof(p.masks[0]) * 2);
	p.masks[SNDRV_PCM_HW_PARAM_ACCESS].bits[0] = 1u << SNDRV_PCM_ACCESS_RW_INTERLEAVED;
	p.masks[SNDRV_PCM_HW_PARAM_FORMAT].bits[0] = 1u << SNDRV_PCM_FORMAT_S16_LE;
	for (i = 0; i < 4; i++) {
		interval(&p, fixed[i][0])->min = interval(&p, fixed[i][0])->max = fixed[i][1];
		interval(&p, fixed[i][0])->integer = 1;
	}
	if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &p) < 0)
		fail("settings");
	s.boundary = PERIOD * PERIODS;
	while (s.boundary * 2 <= 0x7fffffff - PERIOD * PERIODS)
		s.boundary *= 2;
	s.silence_size = s.boundary;	/* what was played becomes silence. Otherwise its start is heard again for a moment before the ring stops */
	if (ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &s) < 0 || ioctl(fd, SNDRV_PCM_IOCTL_PREPARE, 0) < 0)
		fail("start");
	return fd;
}

static void move(int fd, int record)
{
	struct snd_xferi x = { .buf = frames, .frames = PERIOD };

	if (ioctl(fd, record ? SNDRV_PCM_IOCTL_READI_FRAMES : SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0)
		fail(record ? "recording" : "playing");
	if (x.result != PERIOD)
		printf("only %ld frames of %d\n", (long)x.result, PERIOD);
}

/* A sine without a library, a tenth of a percent wrong. TURN is 65536 for a whole one. */
static int sine(unsigned int turn, int level)
{
	int x = turn & 0x7fff, y = (x >> 1) * (0x8000 - x) >> 13;	/* up to 0x8000: x (1 - x) * 4 */
	int s = divide((unsigned int)level * 4 * y, 5 * 0x8000 - y);

	return turn & 0x8000 ? -s : s;
}

static void tone(int hz, int ms, int level)
{
	int fd = stream(0), total = RATE / 1000 * ms, at = 0, fade = RATE / 100;	/* 10 ms, so that it doesn't click */
	unsigned int turn = 0;

	while (at < total) {
		for (int i = 0; i < PERIOD; i++, at++, turn += hz * 89478u) {	/* 2^32 / RATE */
			int left = total - at, loud = at < fade ? at : left < fade ? left : fade;

			frames[i][0] = frames[i][1] = loud > 0 ? sine(turn >> 16, level) * loud / fade : 0;
		}
		move(fd, 0);
	}
	if (ioctl(fd, SNDRV_PCM_IOCTL_DRAIN, 0) < 0)
		fail("the end");
	close(fd);
	printf("%d Hz for %d ms at level %d\n", hz, ms, level);
}

static void record(const char *path, int seconds)
{
	unsigned int bytes = (seconds * RATE + PERIOD - 1) / PERIOD * sizeof(frames), peak[2] = { 0 }, sum[2] = { 0 }, n = bytes / sizeof(frames);
	unsigned int head[11] = { 0x46464952, bytes + 36, 0x45564157, 0x20746d66, 16, 2 << 16 | 1, RATE, RATE * 4, 16 << 16 | 4, 0x61746164, bytes };
	int out = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644), fd;

	if (out < 0 || write(out, head, sizeof(head)) != sizeof(head))
		fail(path);
	fd = stream(1);
	for (unsigned int i = 0; i < n; i++) {
		unsigned int loud[2] = { 0 };

		move(fd, 1);
		for (int k = 0; k < PERIOD; k++)
			for (int side = 0; side < 2; side++) {
				unsigned int v = frames[k][side] < 0 ? -frames[k][side] : frames[k][side];

				loud[side] += v;
				if (v > peak[side])
					peak[side] = v;
			}
		sum[0] += loud[0] / PERIOD;
		sum[1] += loud[1] / PERIOD;
		if (write(out, frames, sizeof(frames)) != sizeof(frames))
			fail(path);
	}
	close(fd);
	close(out);
	printf("%d s in %s. Left: %u on average, %u at most. Right: %u and %u.\n", seconds, path, divide(sum[0], n), peak[0], divide(sum[1], n), peak[1]);
}

static void control(const char *name, int value)
{
	struct snd_ctl_elem_value v = { .id.iface = SNDRV_CTL_ELEM_IFACE_MIXER };

	strlcpy((char *)v.id.name, name, sizeof(v.id.name));
	v.value.integer.value[0] = value;
	if (ioctl(node("controlC0", O_RDWR), SNDRV_CTL_IOCTL_ELEM_WRITE, &v) < 0)
		fail(name);
	printf("%s %d\n", name, value);
}

static void count(int total, int both)
{
	int play = stream(0), rec = -1, gaps = 0, heard = 0;
	unsigned short last = 0;

	for (int at = 0; at < total;) {
		for (int i = 0; i < PERIOD; i++, at++)
			frames[i][0] = frames[i][1] = at % 65535 + 1;	/* 0 means nothing */
		move(play, 0);
		if (both && at > total / 3 && at < total * 2 / 3) {
			if (rec < 0)
				rec = stream(1);
			move(rec, 1);
			for (int i = 0; i < PERIOD; i++, last++, heard++)
				gaps += (heard && (unsigned short)frames[i][0] != last) || frames[i][1] != ~frames[i][0], last = frames[i][0];
		} else if (rec >= 0) {
			close(rec);
			rec = -2;
		}
	}
	if (ioctl(play, SNDRV_PCM_IOCTL_DRAIN, 0) < 0)
		fail("the end");
	close(play);
	printf("%d frames played, %d recorded with %d gaps\n", total, heard, gaps);
}

int main(int argc, char **argv)
{
	const char *what = argc > 1 ? argv[1] : "";
	int number = argc > 2 ? atoi(argv[2]) : 0;

	if (!strcmp(what, "record") && argc > 2)
		record(argv[2], argc > 3 ? atoi(argv[3]) : 3);
	else if (!strcmp(what, "volume") && argc > 2)
		control("Speaker Playback Volume", number);
	else if (!strcmp(what, "mute") && argc > 2)
		control("Speaker Playback Switch", !number);
	else if (!strcmp(what, "count") && argc > 2)
		count(number, argc > 3);
	else
		tone(argc > 1 ? atoi(what) : 1000, argc > 2 ? number : 200, argc > 3 ? atoi(argv[3]) : 1000);
	return 0;
}
