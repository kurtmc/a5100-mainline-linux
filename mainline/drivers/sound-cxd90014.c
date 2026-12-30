// SPDX-License-Identifier: GPL-2.0-only
/*
 * Sound of the Sony ILCE-5100: speaker and two microphones as an ALSA card, 48 kHz, 16 bit, stereo.
 *
 * The steps of the hardware and where they come from are in sound.h. The block has no interrupt that Sony's software uses, it only says where it is in a ring. So a timer reports the periods.
 * The amplifiers and the microphones are off while nobody uses them: when a stream is closed, which the kernel does for a program that dies, and SOUND_REST after a stream has stopped
 * even if its program keeps it open. So is the clock, but only if the driver found it off. If Sony's software left it on, it stays on, see sound_clock_found().
 *
 * A stream only says what it wants, sound_follow() then brings the hardware there, one step after another. Recording needs another way through the block than playing alone. If it begins while
 * something plays, that stops for about 0.1 s and goes on where it was.
 *
 * The codec chip is on the serial port of the screen's panel, which the display driver uses when it switches the screen on. That driver is in the kernel and knows nothing of this one, so this one
 * takes the display's own locks for the 0.2 ms of a transfer.
 *
 * It needs no node in the device tree: it is a module for kernels that run already.
 *
 * insmod sound-cxd90014.ko trial=N makes no sound card. It is for the first time on a camera, each step may only follow a good one:
 *   1	reads the three clock registers at 0xf3400140, 0xf3400148 and 0xf3400340 and touches nothing else
 *   4	reads the PLL's lock and, if the clock is on, the position of the ring that records and which rings are busy. Writes nothing. Its last line is "at rest" or "busy"
 *   2	reads the other shared registers. If the clock is on, it stays on and all rings get Sony's order to stop. If it is off: clock on, the block as after Sony's start, off again, clock off
 *   3	sends the codec chip the values that it has while nothing sounds, with everything switched off
 * It says what it is about to do 0.1 s before it does it, so that the last line on the console tells what stopped the camera.
 */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/hrtimer.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include <drm/drm_atomic.h>
#include <drm/drm_crtc.h>
#include <drm/drm_drv.h>
#include <drm/drm_modeset_lock.h>
#include <sound/control.h>
#include <sound/core.h>
#include <sound/initval.h>
#include <sound/pcm.h>

#define RATE	48000
#define FRAME	4	/* bytes of one moment, left and right */
#define RING	SZ_64K
#define UNIT	64	/* the block counts in these */
#define SOUND_REST (3 * HZ)

static struct sound {
	struct mutex lock;		/* the steps of the hardware, one after another */
	struct work_struct follow;
	struct delayed_work rest;
	bool clocked, found;		/* found: the clock was on before this driver came, so it is not switched off */
	enum { NO_WAY, PLAYS, RECORDS } way;
	bool silent;
	unsigned int volume;
	spinlock_t ring_lock;		/* at and runs: a ring's registers may only be read while it runs */
	struct stream {
		struct snd_pcm_substream *substream;
		struct hrtimer timer;
		bool open, wanted, runs, lapped;
		ktime_t seen;			/* when at was read */
		unsigned int at, period;	/* bytes from the start of the ring, and the period they are in */
	} stream[2];
} sound;

#ifdef SOUND_PRETEND
#define SIM_BREAK(from, to) pr_info("sound: after %d comes %d\n", from, to)
#include "sound_sim.h"	/* for an emulated machine: tools/sound_test.sh */
#else
static struct {
	u32 start, size;
	void __iomem *regs;
} blocks[] = {
	{ 0xf3420000, 0x4000 }, { 0xf3400000, 0x1000 }, { 0xf3402000, 0x1000 }, { 0xf2405000, 0x1000 }, { 0xf2910000, 0x1000 }, { 0xf2a30000, 0x1000 }, { 0xf2a20000, 0x2000 }, { 0xf2804000, 0x1000 },
};

static void __iomem *sound_at(u32 addr)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(blocks) - 1; i++)
		if (addr - blocks[i].start < blocks[i].size)
			break;
	return blocks[i].regs + (addr - blocks[i].start);
}

static u32 rd(u32 addr) { return readl(sound_at(addr)); }
static void wr(u32 addr, u32 value) { writel(value, sound_at(addr)); }
#endif
static void sound_wait(unsigned int us) { fsleep(us); }

#include "sound.h"

#ifndef SOUND_PRETEND
/* The display driver's data begin with its DRM device. It uses the port when it switches the screen on, which a commit does that took these locks, and that may go on after they are free. */
static struct drm_device *screen;

static int port_find(void)
{
	struct device *dev = bus_find_device_by_name(&platform_bus_type, NULL, "f3441300.display");

	screen = dev ? dev_get_drvdata(dev) : NULL;
	if (screen)
		drm_dev_get(screen);
	put_device(dev);
	return screen ? 0 : -ENODEV;
}

static void port_drop(void) { drm_dev_put(screen); }

static void port_lock(void)
{
	struct drm_crtc *crtc;

	drm_modeset_lock_all(screen);
	drm_for_each_crtc(crtc, screen)
		if (crtc->state->commit)
			wait_for_completion_timeout(&crtc->state->commit->hw_done, HZ);
}

static void port_unlock(void) { drm_modeset_unlock_all(screen); }
#endif

static int codec_step(void)
{
	int bad;

	port_lock();
	bad = codec_send();
	port_unlock();
	if (bad)
		pr_err_ratelimited("sound: no answer from the codec chip's port\n");
	sound_wait(SOUND_FRAME);
	return bad;
}

/*
 * Where a ring is, in bytes from its start. The caller has ring_lock.
 * After more than a whole ring without a look at it, the position doesn't tell that the hardware went past the program. ALSA would count no gap.
 */
static unsigned int ring_at(struct stream *t)
{
	unsigned int play = t == &sound.stream[SNDRV_PCM_STREAM_PLAYBACK], at;
	ktime_t now = ktime_get();

	if (t->runs) {
		if (ktime_to_ns(ktime_sub(now, t->seen)) > div_u64((u64)t->substream->runtime->buffer_size * NSEC_PER_SEC, RATE))
			t->lapped = true;
		at = rd(SOUND_RING(play ? SOUND_PLAY : SOUND_RECORD) + 0x14) - lower_32_bits(t->substream->runtime->dma_addr);
		if (at < frames_to_bytes(t->substream->runtime, t->substream->runtime->buffer_size))
			t->at = at;
	}
	t->seen = now;
	return t->at;
}

static void ring_runs(struct stream *t, bool runs)
{
	guard(spinlock_irqsave)(&sound.ring_lock);
	ring_at(t);	/* the last position, or the time of the start */
	t->runs = runs;
}

/* All stops, the clock stays. */
static int way_off(void)
{
	ring_runs(&sound.stream[0], false);
	ring_runs(&sound.stream[1], false);
	if (sound.way != NO_WAY && sound_off()) {
		pr_err("sound: the block does not stop\n");
		return -EIO;
	}
	sound.way = NO_WAY;
	return 0;
}

static struct stream *const play = &sound.stream[SNDRV_PCM_STREAM_PLAYBACK], *const record = &sound.stream[SNDRV_PCM_STREAM_CAPTURE];

/* Clock and amplifier for a stream. The caller has the mutex, here and in the next four. */
static int stream_on(struct stream *t)
{
	if (t->open)
		return 0;
	if (!sound.clocked) {
		int found = sound_clock_found();

		if (found < 0) {
			pr_err("sound: its PLL does not run\n");
			return -EIO;
		}
		if (!found) {
			sound_clock_on();
			sound_start();
		}
		sound.found = found;
		sound.clocked = true;
	}
	t->open = true;		/* also after an error, so that stream_off() takes back what was done */
	if (t == record)
		return codec_mic_on() ? -EIO : 0;
	if (sound.way == NO_WAY) {
		sound_play_way();
		sound.way = PLAYS;
	}
	if (codec_speaker_on(sound.silent))
		return -EIO;
	sound_wait(CODEC_SETTLE * SOUND_FRAME);
	return 0;
}

static void stream_off(struct stream *t)
{
	if (t->open)
		t == play ? codec_speaker_off() : codec_mic_off();
	t->open = false;
	if (sound.clocked && !play->open && !record->open && !way_off() && !sound.found) {
		sound_clock_off();
		sound.clocked = false;
	}
}

static void sound_rest(struct work_struct *work)
{
	guard(mutex)(&sound.lock);
	for (int i = 0; i < 2; i++)
		if (!sound.stream[i].wanted)
			stream_off(&sound.stream[i]);
}

static void sound_follow(struct work_struct *work)
{
	unsigned int ring, size;

	guard(mutex)(&sound.lock);
	if (play->runs && !play->wanted) {
		ring_runs(play, false);
		sound_stop(SOUND_PLAY);
	}
	if (record->runs && !record->wanted) {
		ring_runs(record, false);
		sound_stop(SOUND_RECORD);
	}
	if (record->wanted && !record->runs) {
		if (stream_on(record) || way_off())
			return;
		sound_record(lower_32_bits(record->substream->runtime->dma_addr), snd_pcm_lib_buffer_bytes(record->substream));
		sound.way = RECORDS;
		ring_runs(record, true);
		sound_wait(2 * SOUND_FRAME);
	}
	if (play->wanted && !play->runs) {
		if (stream_on(play))
			return;
		if (sound.way == NO_WAY) {
			sound_play_way();
			sound.way = PLAYS;
			sound_wait(SOUND_FRAME);
		}
		ring = lower_32_bits(play->substream->runtime->dma_addr);
		size = snd_pcm_lib_buffer_bytes(play->substream);
		if (sound_ended(SOUND_PLAY)) {
			pr_err("sound: the last sound does not end\n");
			return;
		}
		sound_play(ring, size, ring + round_down(play->at, UNIT));
		ring_runs(play, true);
		sound_wait(SOUND_FRAME);
		sound_play_on();
	}
}

/* At the end of each period, or a little later. A ring that has not begun yet is asked again after a whole one. */
static enum hrtimer_restart sound_timer(struct hrtimer *timer)
{
	struct stream *t = container_of(timer, struct stream, timer);
	struct snd_pcm_runtime *runtime = t->substream->runtime;
	unsigned int size = frames_to_bytes(runtime, runtime->period_size), at, period;

	if (!READ_ONCE(t->wanted))
		return HRTIMER_NORESTART;
	scoped_guard(spinlock_irqsave, &sound.ring_lock)
		at = ring_at(t);
	period = at / size;
	if (period != t->period || t->lapped) {
		t->period = period;
		snd_pcm_period_elapsed(t->substream);
	}
	hrtimer_forward_now(timer, ns_to_ktime(div_u64((u64)(size - at % size + UNIT) * NSEC_PER_SEC, RATE * FRAME)));
	return HRTIMER_RESTART;
}

static const struct snd_pcm_hardware sound_hardware = {
	.info = SNDRV_PCM_INFO_MMAP | SNDRV_PCM_INFO_MMAP_VALID | SNDRV_PCM_INFO_INTERLEAVED | SNDRV_PCM_INFO_BLOCK_TRANSFER,
	.formats = SNDRV_PCM_FMTBIT_S16_LE,
	.rates = SNDRV_PCM_RATE_48000,
	.rate_min = RATE,
	.rate_max = RATE,
	.channels_min = 2,
	.channels_max = 2,
	.buffer_bytes_max = RING,
	.period_bytes_min = 1024,
	.period_bytes_max = RING / 2,
	.periods_min = 2,
	.periods_max = RING / 1024,
};

static struct stream *stream_of(struct snd_pcm_substream *substream) { return &sound.stream[substream->stream]; }

static int sound_open(struct snd_pcm_substream *substream)
{
	stream_of(substream)->substream = substream;
	substream->runtime->hw = sound_hardware;
	substream->wait_time = 1000;	/* ms. ALSA gives up after 100 with a short ring, and playing pauses about that long when a recording begins */
	snd_pcm_hw_constraint_step(substream->runtime, 0, SNDRV_PCM_HW_PARAM_PERIOD_BYTES, UNIT);
	return snd_pcm_hw_constraint_integer(substream->runtime, SNDRV_PCM_HW_PARAM_PERIODS);
}

static int sound_close(struct snd_pcm_substream *substream)
{
	guard(mutex)(&sound.lock);
	stream_off(stream_of(substream));
	return 0;
}

static int sound_prepare(struct snd_pcm_substream *substream)
{
	struct stream *t = stream_of(substream);

	guard(mutex)(&sound.lock);
	t->at = t->period = 0;
	t->lapped = false;
	mod_delayed_work(system_wq, &sound.rest, SOUND_REST);
	return stream_on(t);
}

/* Not allowed to sleep, so the work is done by sound_follow(). */
static int sound_trigger(struct snd_pcm_substream *substream, int cmd)
{
	struct stream *t = stream_of(substream);

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
		WRITE_ONCE(t->wanted, true);
		hrtimer_start(&t->timer, ns_to_ktime(div_u64((u64)substream->runtime->period_size * NSEC_PER_SEC, RATE)), HRTIMER_MODE_REL);
		break;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
		WRITE_ONCE(t->wanted, false);
		mod_delayed_work(system_wq, &sound.rest, SOUND_REST);
		break;
	default:
		return -EINVAL;
	}
	queue_work(system_highpri_wq, &sound.follow);
	return 0;
}

/* Before the ring's memory goes away or is used again */
static int sound_sync_stop(struct snd_pcm_substream *substream)
{
	hrtimer_cancel(&stream_of(substream)->timer);
	flush_work(&sound.follow);
	return 0;
}

static snd_pcm_uframes_t sound_pointer(struct snd_pcm_substream *substream)
{
	struct stream *t = stream_of(substream);
	unsigned int at;

	guard(spinlock_irqsave)(&sound.ring_lock);
	at = ring_at(t);
	return t->lapped ? SNDRV_PCM_POS_XRUN : bytes_to_frames(substream->runtime, at);
}

static const struct snd_pcm_ops sound_ops = {
	.open = sound_open,
	.close = sound_close,
	.prepare = sound_prepare,
	.trigger = sound_trigger,
	.sync_stop = sound_sync_stop,
	.pointer = sound_pointer,
};

/* Volume and mute are the codec chip's, because the block's own volume counts for only one of the two ways. While the speaker is off they wait for the next time. */
static int volume_info(struct snd_kcontrol *control, struct snd_ctl_elem_info *info)
{
	info->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	info->count = 1;
	info->value.integer.max = CODEC_VOLUMES - 1;
	return 0;
}

static int volume_get(struct snd_kcontrol *control, struct snd_ctl_elem_value *value)
{
	guard(mutex)(&sound.lock);
	value->value.integer.value[0] = sound.volume;
	return 0;
}

static int volume_put(struct snd_kcontrol *control, struct snd_ctl_elem_value *value)
{
	long volume = value->value.integer.value[0];

	if (volume < 0 || volume >= CODEC_VOLUMES)
		return -EINVAL;
	guard(mutex)(&sound.lock);
	if (volume == sound.volume)
		return 0;
	sound.volume = volume;
	codec_now[0x0f] = codec_volumes[volume];
	return codec_speaker_runs() && codec_step() ? -EIO : 1;
}

static int switch_get(struct snd_kcontrol *control, struct snd_ctl_elem_value *value)
{
	guard(mutex)(&sound.lock);
	value->value.integer.value[0] = !sound.silent;
	return 0;
}

static int switch_put(struct snd_kcontrol *control, struct snd_ctl_elem_value *value)
{
	bool silent = !value->value.integer.value[0];

	guard(mutex)(&sound.lock);
	if (silent == sound.silent)
		return 0;
	sound.silent = silent;
	if (!codec_speaker_runs())
		return 1;
	codec_silent(silent);
	return codec_step() ? -EIO : 1;
}

static const struct snd_kcontrol_new sound_controls[] = {
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "Speaker Playback Volume", .info = volume_info, .get = volume_get, .put = volume_put },
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "Speaker Playback Switch", .info = snd_ctl_boolean_mono_info, .get = switch_get, .put = switch_put },
};

static int trial;
module_param(trial, int, 0444);

/* See the start of this file */
static void trial_says(const char *what)
{
	pr_emerg("sound: %s\n", what);
	msleep(100);
}

static u32 trial_reads(u32 addr)
{
	u32 v;

	pr_emerg("sound: reading %08x\n", addr);
	msleep(100);
	v = rd(addr);
	pr_emerg("sound: %08x = %08x\n", addr, v);
	return v;
}

static int sound_trial(void)
{
	static const u32 clocks[] = { 0xf3400140, 0xf3400148, 0xf3400340 }, others[] = { 0xf28040c8, 0xf28041ac, 0xf340214c, 0xf2a21004 };
	u32 busy = 0;
	int i, found;

	switch (trial) {
	case 1:
		for (i = 0; i < ARRAY_SIZE(clocks); i++)
			trial_reads(clocks[i]);
		break;
	case 2:
		for (i = 0; i < ARRAY_SIZE(others); i++)
			trial_reads(others[i]);
		found = sound_clock_found();
		if (found < 0) {
			trial_says("its PLL does not run");
			return -EIO;
		}
		trial_says(found ? "the clock is on and stays on" : "the clock is off, now on");
		if (!found)
			sound_clock_on();
		for (i = 0; i < ARRAY_SIZE(clocks); i++)
			trial_reads(clocks[i]);
		if (!found) {
			trial_says("the block's first settings");
			sound_start();
		}
		for (i = 0; i < 3; i++) {
			trial_reads(SOUND_RING(i) + 0x14);
			trial_reads(SOUND_RING(i) + 0x1c);
		}
		trial_says("the block off");
		if (sound_off()) {
			trial_says("it does not stop, so its clock stays on");
			return -EIO;
		}
		if (!found) {
			trial_says("clock off");
			sound_clock_off();
		}
		trial_says("good");
		break;
	case 3:
		trial_says("the codec chip gets its values");
		trial_says(codec_step() ? "no, its port does not answer" : "good");
		break;
	case 4:
		if (!(trial_reads(SOUND_PLL + 0x1004) & 1) || trial_reads(SOUND_GATES + 0x40) != SOUND_GATES_ON || trial_reads(SOUND_GATES + 0x240) != SOUND_GATES_ON) {
			trial_says("the clock is not on, so the block was not looked at");
			break;
		}
		trial_reads(SOUND_RING(SOUND_RECORD) + 0x14);
		for (i = 0; i < 3; i++)
			busy |= trial_reads(SOUND_RING(i) + 0x1c) & 3;
		trial_says(busy ? "busy" : "at rest");
		break;
	default:
		return -EINVAL;
	}
	return 0;
}

static void sound_end(void *unused)
{
	cancel_delayed_work_sync(&sound.rest);
	port_drop();
}

static int sound_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct snd_card *card;
	struct snd_pcm *pcm;
	int ret, i;

	ret = dma_coerce_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
#ifndef SOUND_PRETEND
	for (i = 0; i < ARRAY_SIZE(blocks); i++) {
		blocks[i].regs = devm_ioremap(dev, blocks[i].start, blocks[i].size);	/* most are shared with other drivers */
		if (!blocks[i].regs)
			return -ENOMEM;
	}
#endif
	ret = port_find();
	if (ret)
		return dev_err_probe(dev, ret, "no display\n");
	mutex_init(&sound.lock);
	spin_lock_init(&sound.ring_lock);
	INIT_WORK(&sound.follow, sound_follow);
	INIT_DELAYED_WORK(&sound.rest, sound_rest);
	ret = devm_add_action_or_reset(dev, sound_end, NULL);
	if (ret)
		return ret;
	if (trial)
		return sound_trial();

	sound.volume = CODEC_VOLUME_FIRST;
	for (i = 0; i < 2; i++)
		hrtimer_setup(&sound.stream[i].timer, sound_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);

	ret = snd_devm_card_new(dev, SNDRV_DEFAULT_IDX1, "a5100", THIS_MODULE, 0, &card);
	if (ret)
		return ret;
	strscpy(card->driver, "cxd90014");
	strscpy(card->shortname, "Sony ILCE-5100");
	strscpy(card->longname, "Speaker and microphones of the Sony ILCE-5100");
	ret = snd_pcm_new(card, "a5100", 0, 1, 1, &pcm);
	if (ret)
		return ret;
	strscpy(pcm->name, "a5100");
	snd_pcm_set_ops(pcm, SNDRV_PCM_STREAM_PLAYBACK, &sound_ops);
	snd_pcm_set_ops(pcm, SNDRV_PCM_STREAM_CAPTURE, &sound_ops);
	ret = snd_pcm_set_managed_buffer_all(pcm, SNDRV_DMA_TYPE_DEV, dev, RING, RING);
	if (ret)
		return ret;
	for (i = 0; i < ARRAY_SIZE(sound_controls); i++) {
		ret = snd_ctl_add(card, snd_ctl_new1(&sound_controls[i], NULL));
		if (ret)
			return ret;
	}
	return snd_card_register(card);
}

static struct platform_driver sound_driver = {
	.probe = sound_probe,
	.driver = { .name = "sound-cxd90014" },
};
static struct platform_device *sound_device;

static int __init sound_init(void)
{
	int ret = platform_driver_register(&sound_driver);

	if (ret)
		return ret;
	sound_device = platform_device_register_simple("sound-cxd90014", PLATFORM_DEVID_NONE, NULL, 0);
	if (IS_ERR(sound_device)) {
		platform_driver_unregister(&sound_driver);
		return PTR_ERR(sound_device);
	}
	return 0;
}
module_init(sound_init);

static void __exit sound_exit(void)
{
	platform_device_unregister(sound_device);
	platform_driver_unregister(&sound_driver);
}
module_exit(sound_exit);

MODULE_DESCRIPTION("Speaker and microphones of the Sony ILCE-5100");
MODULE_LICENSE("GPL");
