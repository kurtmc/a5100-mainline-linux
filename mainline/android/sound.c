/*
 * Android's sound module (audio HAL): one stream to the speaker and one from the microphones, by way of a plain ALSA card, /dev/snd/pcmC0D0p and pcmC0D0c.
 * It knows one rate, 48000 Hz. This processor is too slow to compute others all the time, and Android does it for a program that asks for one.
 * The card is open only while something plays or records. Without a card the sounds go nowhere, at the right speed, a recording gets nothing, and the next one looks for a card again: its driver may be loaded later.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <android/log.h>
#include <sys/system_properties.h>
#include <hardware/audio.h>
#include "pcm.h"

#define SAY(...) __android_log_print(ANDROID_LOG_INFO, "a5100-sound", __VA_ARGS__)

enum {
	IN_BLOCKS = 8,	/* a photo may keep the processors busy for a while */
	MOST = 8	/* channels of a card */
};

struct stream {
	union {	/* first, so that Android's pointers are pointers to this, too */
		struct audio_stream common;
		struct audio_stream_out out;
		struct audio_stream_in in;
	};
	pthread_mutex_t lock;
	struct pcm card;
	int play, awake;
	int opened;	/* ms that the card needed for that, the last time */
	unsigned channels;	/* for Android */
	unsigned told;	/* gaps that Android knows about */
	uint64_t all, since;	/* frames since the stream exists, and how many those were when it woke */
	long long due;	/* without a card: when it would have room for the next block */
	int low[2][2];	/* of the wind filter */
	short data[BLOCK * MOST];
};

static int calm;	/* Wind Noise Reduct. */
static int out_blocks = 2;	/* while something plays, the next sound is heard after so many blocks. a.sound=N of boot.sh makes it longer, if there are gaps */

static struct stream *of(const void *s)
{
	return (struct stream *)s;
}

static void wake(struct stream *s)
{
	s->due = nanoseconds();
	int e = pcm_open(&s->card, s->play ? "/dev/snd/pcmC0D0p" : "/dev/snd/pcmC0D0c", s->play, s->channels, s->play ? out_blocks : IN_BLOCKS);

	if (!e && s->card.channels > MOST) {
		pcm_close(&s->card);
		e = -EINVAL;
	}
	if (e) SAY("no card that can %s: %s", s->play ? "play" : "record", strerror(-e));
	s->awake = 1;
	s->since = s->all;
	s->opened = (nanoseconds() - s->due) / 1000000;
	s->due = nanoseconds();
	memset(s->low, 0, sizeof s->low);
	if (e || !s->play) return;
	/* The camera's speaker opens 25 ms after its ring has begun to run. A short beep would not be heard at all. */
	memset(s->data, 0, sizeof s->data);
	for (int i = 0; i < 3; i++) pcm_move(&s->card, 1, s->data, BLOCK / 2);
}

/* One channel is the middle of two, and two are the same one twice. */
static void fit(const short *in, unsigned from, short *out, unsigned to, unsigned frames)
{
	for (; frames; frames--, in += from, out += to) {
		int left = in[0], right = from > 1 ? in[1] : left;

		out[0] = to > 1 ? left : (left + right) >> 1;
		if (to > 1) out[1] = right;
		for (unsigned i = 2; i < to; i++) out[i] = 0;
	}
}

/* Takes away what two slow averages follow: half of 119 Hz is left, a tenth of 40 Hz, and nearly all of a voice. */
static void filter(struct stream *s, short *data, unsigned frames)
{
	for (unsigned c = 0; c < s->channels; c++) {
		int a = s->low[c][0], b = s->low[c][1];

		for (short *p = data + c; p < data + frames * s->channels; p += s->channels) {
			int x = *p;

			x -= a >> 6;
			a += x;
			x -= b >> 6;
			b += x;
			*p = x > 32767 ? 32767 : x < -32768 ? -32768 : x;
		}
		s->low[c][0] = a;
		s->low[c][1] = b;
	}
}

/* One block. Returns 0 if there was a card for it. */
static int block(struct stream *s, short *data, unsigned frames)
{
	short *d = s->card.channels == s->channels ? data : s->data;
	int e;

	if (s->card.fd < 0) return -1;
	if (s->play && d != data) fit(data, s->channels, d, s->card.channels, frames);
	e = pcm_move(&s->card, s->play, d, frames);
	if (e) {
		SAY("the card fails: %s", strerror(-e));
		pcm_close(&s->card);
		s->due = nanoseconds();
		return e;
	}
	if (s->play) return 0;
	if (d != data) fit(d, s->card.channels, data, s->channels, frames);
	if (calm) filter(s, data, frames);
	return 0;
}

static ssize_t move(struct stream *s, short *data, size_t bytes)
{
	unsigned left = bytes / 2 / s->channels, n;
	ssize_t done = bytes;

	pthread_mutex_lock(&s->lock);
	if (!s->awake) wake(s);
	for (; left; left -= n, data += n * s->channels) {
		n = left < BLOCK ? left : BLOCK;
		s->all += n;
		if (!block(s, data, n)) continue;
		if (!s->play) done = -ENODEV;	/* no silence: a movie without a microphone gets no sound track */
		s->due += n * 1000000LL / (RATE / 1000);
		struct timespec t = { s->due / 1000000000, s->due % 1000000000 };
		clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, 0);
	}
	pthread_mutex_unlock(&s->lock);
	return done;
}

static ssize_t out_write(struct audio_stream_out *s, const void *data, size_t bytes) { return move(of(s), (short *)data, bytes); }
static ssize_t in_read(struct audio_stream_in *s, void *data, size_t bytes) { return move(of(s), data, bytes); }

static int standby(struct audio_stream *a)
{
	struct stream *s = of(a);

	pthread_mutex_lock(&s->lock);
	pcm_close(&s->card);
	s->awake = 0;
	pthread_mutex_unlock(&s->lock);
	return 0;
}

/* Playing: frames that are written and not heard yet. Recording: frames that are recorded and not read yet. */
static long waiting(struct pcm *p)
{
	snd_pcm_sframes_t n;

	return p->fd >= 0 && !ioctl(p->fd, SNDRV_PCM_IOCTL_DELAY, &n) && n > 0 ? n : 0;
}

/* How many frames were heard or recorded until now. Android shows the pictures of a movie by this. */
static uint64_t position(const void *a, int since_awake, long long *now)
{
	struct stream *s = of(a);
	uint64_t at;
	long n;

	pthread_mutex_lock(&s->lock);
	n = waiting(&s->card);
	*now = nanoseconds();
	at = !s->play ? s->all + n : s->all > s->since + n ? s->all - n : s->since;	/* not less than before: the silence in wake() waits, too */
	if (since_awake) at -= s->since;
	pthread_mutex_unlock(&s->lock);
	return at;
}

static int out_heard(const struct audio_stream_out *s, uint64_t *frames, struct timespec *t)
{
	long long now;

	*frames = position(s, 0, &now);
	*t = (struct timespec){ now / 1000000000, now % 1000000000 };
	return 0;
}

static int out_heard_since(const struct audio_stream_out *s, uint32_t *frames)
{
	long long now;

	*frames = position(s, 1, &now);
	return 0;
}

static int in_recorded(const struct audio_stream_in *s, int64_t *frames, int64_t *time)
{
	long long now;

	*frames = position(s, 0, &now);
	*time = now;
	return 0;
}

static uint32_t in_lost(struct audio_stream_in *a)
{
	struct stream *s = of(a);
	unsigned n = s->card.gaps - s->told;

	s->told = s->card.gaps;
	return n * BLOCK;	/* the card does not say how much it was */
}

static int dump(const struct audio_stream *a, int fd)
{
	struct stream *s = of(a);

	dprintf(fd, "a5100 %s: card %s, opens in %d ms, %u channels, %u frames from one interrupt to the next, ring of %u, %u gaps, %llu frames\n", s->play ? "speaker" : "microphones", s->card.fd >= 0 ? "open" : "closed", s->opened,
		s->card.channels, s->card.block, s->card.ring, s->card.gaps, (unsigned long long)s->all);
	return 0;
}

static audio_channel_mask_t channels(const struct audio_stream *s)
{
	return of(s)->play ? AUDIO_CHANNEL_OUT_STEREO : audio_channel_in_mask_from_count(of(s)->channels);
}

/* Questions with one answer */
static uint32_t rate(const struct audio_stream *s) { return RATE; }
static size_t size(const struct audio_stream *s) { return BLOCK * 2 * of(s)->channels; }
static audio_format_t format(const struct audio_stream *s) { return AUDIO_FORMAT_PCM_16_BIT; }
static audio_devices_t device(const struct audio_stream *s) { return of(s)->play ? AUDIO_DEVICE_OUT_SPEAKER : AUDIO_DEVICE_IN_BUILTIN_MIC; }
static uint32_t latency(const struct audio_stream_out *s) { return out_blocks * BLOCK / (RATE / 1000); }
static int set_rate(struct audio_stream *s, uint32_t r) { return -ENOSYS; }
static int set_format(struct audio_stream *s, audio_format_t f) { return -ENOSYS; }
static int set_device(struct audio_stream *s, audio_devices_t d) { return 0; }
static int set(struct audio_stream *s, const char *pairs) { return 0; }
static char *get(const struct audio_stream *s, const char *keys) { return strdup(""); }
static int effect(const struct audio_stream *s, effect_handle_t e) { return 0; }
static int volume(struct audio_stream_out *s, float left, float right) { return -ENOSYS; }	/* Android's mixer does it */
static int gain(struct audio_stream_in *s, float g) { return 0; }

static struct stream *stream(int play, unsigned channels_)
{
	struct stream *s = calloc(1, sizeof *s);

	if (!s) return NULL;
	s->play = play;
	s->channels = channels_;
	s->card.fd = -1;
	pthread_mutex_init(&s->lock, NULL);
	s->common = (struct audio_stream){
		.get_sample_rate = rate, .set_sample_rate = set_rate, .get_buffer_size = size, .get_channels = channels, .get_format = format, .set_format = set_format, .standby = standby, .dump = dump,
		.get_device = device, .set_device = set_device, .set_parameters = set, .get_parameters = get, .add_audio_effect = effect, .remove_audio_effect = effect,
	};
	return s;
}

static int open_out(struct audio_hw_device *d, audio_io_handle_t handle, audio_devices_t devices, audio_output_flags_t flags, struct audio_config *c, struct audio_stream_out **out, const char *address)
{
	struct stream *s;

	*out = NULL;
	if (c->sample_rate != RATE || c->format != AUDIO_FORMAT_PCM_16_BIT || c->channel_mask != AUDIO_CHANNEL_OUT_STEREO) {
		c->sample_rate = RATE;	/* Android asks again, with these */
		c->format = AUDIO_FORMAT_PCM_16_BIT;
		c->channel_mask = AUDIO_CHANNEL_OUT_STEREO;
		return -EINVAL;
	}
	char n[PROP_VALUE_MAX] = "";
	if (__system_property_get("ro.a5100.sound", n) > 0 && atoi(n) > 1) out_blocks = atoi(n);
	s = stream(1, 2);
	if (!s) return -ENOMEM;
	s->out.get_latency = latency;
	s->out.set_volume = volume;
	s->out.write = out_write;
	s->out.get_render_position = out_heard_since;
	s->out.get_presentation_position = out_heard;
	*out = &s->out;
	return 0;
}

static int open_in(struct audio_hw_device *d, audio_io_handle_t handle, audio_devices_t devices, struct audio_config *c, struct audio_stream_in **in, audio_input_flags_t flags, const char *address, audio_source_t source)
{
	unsigned n = audio_channel_count_from_in_mask(c->channel_mask);
	struct stream *s;

	*in = NULL;
	if (c->sample_rate != RATE || c->format != AUDIO_FORMAT_PCM_16_BIT || n < 1 || n > 2) {
		c->sample_rate = RATE;
		c->format = AUDIO_FORMAT_PCM_16_BIT;
		if (n < 1 || n > 2) c->channel_mask = AUDIO_CHANNEL_IN_STEREO;
		return -EINVAL;
	}
	s = stream(0, n);
	if (!s) return -ENOMEM;
	s->in.set_gain = gain;
	s->in.read = in_read;
	s->in.get_input_frames_lost = in_lost;
	s->in.get_capture_position = in_recorded;
	*in = &s->in;
	return 0;
}

static void close_out(struct audio_hw_device *d, struct audio_stream_out *s)
{
	standby(&s->common);
	free(s);
}

static void close_in(struct audio_hw_device *d, struct audio_stream_in *s)
{
	standby(&s->common);
	free(s);
}

/* AudioManager.setParameters("a5100.wind=1") */
static int dev_set(struct audio_hw_device *d, const char *pairs)
{
	const char *w = strstr(pairs, "a5100.wind=");

	if (w) calm = w[11] == '1';
	return 0;
}

static size_t dev_in_size(const struct audio_hw_device *d, const struct audio_config *c) { return BLOCK * 2 * audio_channel_count_from_in_mask(c->channel_mask); }
static uint32_t dev_devices(const struct audio_hw_device *d) { return AUDIO_DEVICE_OUT_SPEAKER | AUDIO_DEVICE_IN_BUILTIN_MIC; }
static int dev_ready(const struct audio_hw_device *d) { return 0; }
static int dev_volume(struct audio_hw_device *d, float v) { return -ENOSYS; }
static int dev_get_volume(struct audio_hw_device *d, float *v) { return -ENOSYS; }
static int dev_mode(struct audio_hw_device *d, audio_mode_t m) { return 0; }
static int dev_mute(struct audio_hw_device *d, bool yes) { return -ENOSYS; }
static int dev_get_mute(const struct audio_hw_device *d, bool *yes) { *yes = false; return 0; }
static char *dev_get(const struct audio_hw_device *d, const char *keys) { return strdup(""); }
static int dev_dump(const struct audio_hw_device *d, int fd) { return 0; }

static int dev_close(struct hw_device_t *d)
{
	free(d);
	return 0;
}

static int open_device(const struct hw_module_t *m, const char *name, struct hw_device_t **out)
{
	struct audio_hw_device *d;

	if (strcmp(name, AUDIO_HARDWARE_INTERFACE)) return -EINVAL;
	d = calloc(1, sizeof *d);
	if (!d) return -ENOMEM;
	*d = (struct audio_hw_device){
		.common = { .tag = HARDWARE_DEVICE_TAG, .version = AUDIO_DEVICE_API_VERSION_2_0, .module = (struct hw_module_t *)m, .close = dev_close },
		.get_supported_devices = dev_devices, .init_check = dev_ready, .set_voice_volume = dev_volume, .set_master_volume = dev_volume, .get_master_volume = dev_get_volume, .set_mode = dev_mode,
		.set_mic_mute = dev_mute, .get_mic_mute = dev_get_mute, .set_parameters = dev_set, .get_parameters = dev_get, .get_input_buffer_size = dev_in_size, .open_output_stream = open_out,
		.close_output_stream = close_out, .open_input_stream = open_in, .close_input_stream = close_in, .dump = dev_dump,
	};
	*out = &d->common;
	return 0;
}

static struct hw_module_methods_t methods = { .open = open_device };

__attribute__((visibility("default"))) struct audio_module HAL_MODULE_INFO_SYM = {
	.common = { .tag = HARDWARE_MODULE_TAG, .module_api_version = AUDIO_MODULE_API_VERSION_0_1, .hal_api_version = HARDWARE_HAL_API_VERSION, .id = AUDIO_HARDWARE_MODULE_ID, .name = "Sound of the a5100", .author = "a5100-mainline-linux", .methods = &methods },
};
