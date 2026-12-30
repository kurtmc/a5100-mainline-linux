/*
 * A sound card by way of the kernel's own interface, without a library: 48000 times a second a number of 16 bits for each channel. For Android's sound module (sound.c) and tools/ear.c.
 */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <sound/asound.h>

enum { RATE = 48000, BLOCK = 960 };	/* 20 ms. With less Android would start a second thread for its mixer, with more a sound comes late */

struct pcm {
	int fd;	/* -1: closed */
	unsigned channels;
	unsigned block;	/* frames from one interrupt to the next */
	unsigned ring;	/* frames that the card has room for */
	unsigned gaps;	/* how often it ran empty, or full */
};

static struct snd_interval *interval(struct snd_pcm_hw_params *h, int what)
{
	return h->intervals + what - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL;
}

static void between(struct snd_pcm_hw_params *h, int what, unsigned least, unsigned most)
{
	*interval(h, what) = (struct snd_interval){ .min = least, .max = most, .integer = 1 };
}

static void only(struct snd_pcm_hw_params *h, int what, unsigned bit)
{
	struct snd_mask *m = h->masks + what - SNDRV_PCM_HW_PARAM_FIRST_MASK;

	memset(m, 0, sizeof *m);
	m->bits[bit / 32] = 1u << bit % 32;
}

static void pcm_close(struct pcm *p)
{
	if (p->fd >= 0) close(p->fd);
	p->fd = -1;
}

static int configure(struct pcm *p, int play, unsigned channels, unsigned blocks)
{
	struct snd_pcm_hw_params all, h;

	memset(&all, 0, sizeof all);
	memset(all.masks, 0xff, sizeof all.masks);
	all.rmask = all.info = ~0u;
	for (int i = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; i <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; i++) interval(&all, i)->max = ~0u;
	only(&all, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
	only(&all, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
	between(&all, SNDRV_PCM_HW_PARAM_RATE, RATE, RATE);
	h = all;
	if (ioctl(p->fd, SNDRV_PCM_IOCTL_HW_REFINE, &h)) return -1;
	const struct snd_interval *can = interval(&h, SNDRV_PCM_HW_PARAM_CHANNELS);
	p->channels = channels < can->min ? can->min : channels > can->max ? can->max : channels;
	between(&all, SNDRV_PCM_HW_PARAM_CHANNELS, p->channels, p->channels);

	h = all;
	between(&h, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, BLOCK, BLOCK);
	between(&h, SNDRV_PCM_HW_PARAM_PERIODS, blocks, blocks);
	if (ioctl(p->fd, SNDRV_PCM_IOCTL_HW_PARAMS, &h)) {	/* then what the card can do that is near */
		h = all;
		between(&h, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, BLOCK / 4, BLOCK * 2);
		between(&h, SNDRV_PCM_HW_PARAM_BUFFER_SIZE, BLOCK, BLOCK * (blocks + 1));
		if (ioctl(p->fd, SNDRV_PCM_IOCTL_HW_PARAMS, &h)) return -1;
	}
	p->block = interval(&h, SNDRV_PCM_HW_PARAM_PERIOD_SIZE)->min;
	p->ring = interval(&h, SNDRV_PCM_HW_PARAM_BUFFER_SIZE)->min;

	/* It plays once the ring is full. That is later only by the time that Android computes for the second block, and the ring does not run empty right away. It records with the first question. */
	struct snd_pcm_sw_params s = { .period_step = 1, .avail_min = p->block, .start_threshold = play ? p->ring / BLOCK * BLOCK : 1, .stop_threshold = p->ring };
	if (ioctl(p->fd, SNDRV_PCM_IOCTL_SW_PARAMS, &s)) return -1;
	/* What was played becomes silence. Otherwise the ring's old content is heard again for a moment when it stops. */
	if (play) s.silence_size = s.boundary;
	return ioctl(p->fd, SNDRV_PCM_IOCTL_SW_PARAMS, &s) || ioctl(p->fd, SNDRV_PCM_IOCTL_PREPARE) ? -1 : 0;
}

/* The ring gets so many blocks. p->channels says afterwards how many channels it is, if the card has not so many or not so few. Returns 0 if the card is ready. */
static int pcm_open(struct pcm *p, const char *file, int play, unsigned channels, unsigned blocks)
{
	int e;

	p->fd = open(file, O_RDWR | O_NONBLOCK | O_CLOEXEC);	/* without O_NONBLOCK this would wait for another user of the card */
	if (p->fd < 0) return -errno;
	fcntl(p->fd, F_SETFL, O_RDWR);
	if (!configure(p, play, channels, blocks)) return 0;
	e = -errno;
	pcm_close(p);
	return e;
}

/* Plays or records all of it, and waits for the card as long as that takes. After a gap it goes on. */
static int pcm_move(struct pcm *p, int play, short *data, unsigned frames)
{
	while (frames) {
		struct snd_xferi x = { .buf = data, .frames = frames };

		if (!ioctl(p->fd, play ? SNDRV_PCM_IOCTL_WRITEI_FRAMES : SNDRV_PCM_IOCTL_READI_FRAMES, &x)) {
			data += x.result * p->channels;
			frames -= x.result;
		} else if (errno == EPIPE) {
			p->gaps++;
			if (ioctl(p->fd, SNDRV_PCM_IOCTL_PREPARE)) return -errno;
		} else if (errno != EINTR) return -errno;
	}
	return 0;
}

static long long nanoseconds(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000LL + t.tv_nsec;
}
