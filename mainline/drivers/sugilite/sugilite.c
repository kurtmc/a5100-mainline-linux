// SPDX-License-Identifier: GPL-2.0-only
/*
 * SUGILITE by Digital Media Professionals, the graphics chip in Sony CXD90014 cameras. It is a relative of their PICA200.
 *
 * It has three parts: one fills memory, one copies pictures and changes their format, and one draws from a list of register
 * numbers and values. They run one job at a time, as with Sony's software, which is also where the start-up values are from.
 */
#include <drm/drm_debugfs.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_gem.h>
#include <drm/drm_gem_dma_helper.h>
#include <drm/drm_ioctl.h>
#include <drm/drm_managed.h>
#include <drm/drm_mm.h>
#include <drm/drm_print.h>
#include <drm/gpu_scheduler.h>
#include <linux/delay.h>
#include <linux/dma-buf.h>
#include <linux/dma-mapping.h>
#include <linux/file.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/recorder.h>
#include <linux/sync_file.h>
#include <uapi/drm/sugilite_drm.h>

/* Fill */
#define FILL_START	0x0010	/* address / 8 */
#define FILL_END	0x0014
#define FILL_VALUE	0x0018
#define FILL_CONTROL	0x001c
#define FILL_RUN	0x00100001
#define FILL_SLOW	0x00080001
#define FILL_FAST	0x000f0001
#define FILL_ALLOWED	0x0f000300

#define STATUS		0x0034	/* a bit for each part that has finished */
#define STATUS_DRAW	BIT(31)
#define STATUS_COPY	BIT(30)
#define STATUS_FILL	BIT(26)
#define STATUS_OTHER	GENMASK(3, 0)

/* Copy */
#define COPY_FROM	0x0c00	/* address / 4 */
#define COPY_TO		0x0c04
#define COPY_SIZE_TO	0x0c08
#define COPY_SIZE_FROM	0x0c0c
#define COPY_CONFIG	0x0c10
#define COPY_RUN	0x0c18
#define COPY_LENGTH	0x0c20
#define COPY_GAP_FROM	0x0c24
#define COPY_GAP_TO	0x0c28

/* Draw. The registers a list can set begin at 0x1000. */
#define DRAW_ACK	0x1000
#define DRAW_COUNT	0x1800	/* starts the list */
#define DRAW_LIST	0x1804

/*
 * Sony's software keeps a slow fill going while the draw part works, and calls it the "async fix". The fill has no bytes
 * selected, so it writes nothing. The device tree names memory that Linux does not use for it.
 */
#define COMPANION_END	16	/* bytes, to end it */

#define TIMEOUT_MS	2000
#define IDLE_MS		100

struct sugilite_pool {
	void *vaddr;
	dma_addr_t dma_addr;
	size_t size;
	struct drm_mm mm;
};

struct sugilite {
	struct drm_device drm;
	void __iomem *core;
	void __iomem *ports[4];
	void __iomem *clock;
	void __iomem *reset;
	struct resource *companion;	/* memory, see above */
	int irq;
	struct drm_gpu_scheduler sched;
	spinlock_t fence_lock;
	u64 fence_context;
	u32 fence_seqno;
	wait_queue_head_t handed_in;	/* a job, see sugilite_file.looked */
	spinlock_t job_lock;		/* for the next two */
	struct sugilite_job *running, *between;	/* between two of its steps */
	struct workqueue_struct *queue;	/* starts jobs and steps */
	struct work_struct step;
	struct mutex pool_lock;
	struct sugilite_pool pools[2];	/* uncached, cached */
	unsigned int outside, refused;	/* buffers that had no room in the pools, and those that got no memory at all */
};

struct sugilite_bo {
	struct drm_gem_dma_object base;
	struct drm_mm_node place;	/* in the pool, if it is there */
	struct mutex lock;		/* the next two */
	u32 tiles, bytes;		/* see struct drm_sugilite_gem_tiles */
};

struct sugilite_file {
	unsigned long looked;		/* when this program saw tiles in a shared picture that its next job may read, or 0 */
	struct drm_sched_entity entity;
	struct mutex lock;		/* order of jobs, last */
	struct dma_fence *last;		/* of the newest job */
};

struct sugilite_job {
	struct drm_sched_job base;
	struct dma_fence *done;		/* the chip has finished */
	bool companion;			/* a fill runs next to this drawing */
	bool drawn;			/* only the companion has to end */
	u32 at, count;			/* the step that runs, and how many there are */
	struct drm_sugilite_step steps[] __counted_by(count);
};

#define to_sugilite(d) container_of(d, struct sugilite, drm)
#define to_job(j) container_of(j, struct sugilite_job, base)

/* Power */

static void ports_set(struct sugilite *s, u32 state)
{
	for (int i = 0; i < ARRAY_SIZE(s->ports); i++)
		writel((readl(s->ports[i]) & ~0xf) | state, s->ports[i]);
}

/* The first register of a clock or reset block sets bits, the second one clears them. */
static void clocks_on(struct sugilite *s)
{
	ports_set(s, 6);
	writel(0x15, s->clock);
	udelay(1);
	writel(0x10, s->reset);
	readl(s->clock);
}

static void clocks_off(struct sugilite *s)
{
	writel(0x15, s->clock + 4);
	writel(0x10, s->reset + 4);
	ports_set(s, 7);
}

static void core_setup(struct sugilite *s)
{
	static const struct { u16 reg; u32 value; } setup[] = {
		{ 0x10c0, 0xffffffff },
		{ 0x10c4, 0xffffffff },
		{ 0x1000, 0 },
		{ 0x1080, 0x12345678 },		/* the last command of a list, which asks for the interrupt */
		{ 0x10c0, 0xfffffff0 },
		{ 0x10d0, 0 },
		{ 0x1100, 1 },
		{ 0x1128, 0 },
		{ 0x1110, 0 },
		{ 0x1114, 0x76543210 },
		{ 0x1118, 0xfedcba98 },
		{ 0x1410, 0 },
		{ 0x0050, 0x22222113 },
		{ 0x0054, 0x80 },
		{ 0x00c0, 4 },
		{ 0x0c1c, 0 },
		{ 0x0004, 0x70100 },
		{ 0x1000, 0 },
		{ 0x0c18, 0 },
		{ 0x001c, 0x10000 },
		{ 0x00c0, 0x20000000 },
	};

	for (int i = 0; i < ARRAY_SIZE(setup); i++)
		writel(setup[i].value, s->core + setup[i].reg);
}

static int sugilite_suspend(struct device *dev)
{
	struct sugilite *s = dev_get_drvdata(dev);

	disable_irq(s->irq);
	recorder_note(RECORDER_CHIP_CLOCK, 0, 0);
	clocks_off(s);
	return 0;
}

static int sugilite_resume(struct device *dev)
{
	struct sugilite *s = dev_get_drvdata(dev);

	recorder_note(RECORDER_CHIP_CLOCK, 1, 0);
	clocks_on(s);
	core_setup(s);
	enable_irq(s->irq);
	return 0;
}

static DEFINE_RUNTIME_DEV_PM_OPS(sugilite_pm, sugilite_suspend, sugilite_resume, NULL);

/* Jobs */

static const char *done_driver_name(struct dma_fence *f)
{
	return "sugilite";
}

static const struct dma_fence_ops done_ops = {
	.get_driver_name = done_driver_name,
	.get_timeline_name = done_driver_name,
};

static void fill_start(struct sugilite *s, u32 start, u32 end, u32 value, u32 control)
{
	writel(start >> 3, s->core + FILL_START);
	writel(end >> 3, s->core + FILL_END);
	writel(value, s->core + FILL_VALUE);
	writel(control, s->core + FILL_CONTROL);
}

static void job_start(struct sugilite *s, struct sugilite_job *job)
{
	const struct drm_sugilite_step *a = &job->steps[job->at];
	void __iomem *core = s->core;

	job->drawn = false;
	job->companion = false;
	recorder_note(RECORDER_CHIP, job->at << 16 | job->count << 8 | a->kind, a->fill.start);	/* the first address of any kind */
	switch (a->kind) {
	case SUGILITE_FILL:
		fill_start(s, a->fill.start, a->fill.end, a->fill.value, a->fill.control | FILL_RUN);
		break;
	case SUGILITE_COPY:
		writel(a->copy.from >> 2, core + COPY_FROM);
		writel(a->copy.to >> 2, core + COPY_TO);
		if (a->copy.config & SUGILITE_COPY_PLAIN) {
			writel(a->copy.config, core + COPY_CONFIG);
			writel(a->copy.length, core + COPY_LENGTH);
			writel(a->copy.gap_from, core + COPY_GAP_FROM);
			writel(a->copy.gap_to, core + COPY_GAP_TO);
		} else {
			writel(a->copy.size_to, core + COPY_SIZE_TO);
			writel(a->copy.size_from, core + COPY_SIZE_FROM);
			writel(a->copy.config, core + COPY_CONFIG);
		}
		writel(1, core + COPY_RUN);
		break;
	case SUGILITE_DRAW:
		job->companion = a->draw.count > 4;
		if (job->companion)
			fill_start(s, s->companion->start, s->companion->end + 1, 0, FILL_SLOW);
		writel(a->draw.address, core + DRAW_LIST);
		writel(a->draw.count, core + DRAW_COUNT);
		break;
	}
}

static void job_end(struct sugilite *s, struct sugilite_job *job, int error)
{
	if (error)
		dma_fence_set_error(job->done, error);
	dma_fence_signal(job->done);
	pm_runtime_put_autosuspend(s->drm.dev);
}

static bool hurry = true;
module_param(hurry, bool, 0444);
MODULE_PARM_DESC(hurry, "the program that puts the windows together goes before the others, and the thread that starts jobs before all programs");

/* The next step begins here and not in the interrupt, as a job does: whether the chip can take one so soon has never been tried. */
static void step_next(struct work_struct *work)
{
	struct sugilite *s = container_of(work, struct sugilite, step);

	spin_lock_irq(&s->job_lock);
	if (s->between) {
		s->running = s->between;
		s->between = NULL;
		job_start(s, s->running);
	}
	spin_unlock_irq(&s->job_lock);
}

/* One part has finished. Returns the job if it was its last step. */
static struct sugilite_job *step_end(struct sugilite *s, u32 status)
{
	static const u32 bit[] = { [SUGILITE_FILL] = STATUS_FILL, [SUGILITE_COPY] = STATUS_COPY, [SUGILITE_DRAW] = STATUS_DRAW };
	struct sugilite_job *job = s->running;

	if (!job || !(status & (job->drawn ? STATUS_FILL : bit[job->steps[job->at].kind])))
		return NULL;	/* the companion has reached its end before the drawing */
	if (job->companion && !job->drawn) {
		job->drawn = true;
		fill_start(s, s->companion->start, s->companion->start + COMPANION_END, 0, FILL_FAST);	/* instead of the slow one */
		return NULL;
	}
	s->running = NULL;
	if (++job->at == job->count)
		return job;
	s->between = job;
	queue_work(s->queue, &s->step);
	return NULL;
}

static irqreturn_t sugilite_irq(int irq, void *data)
{
	struct sugilite *s = data;
	u32 status = readl(s->core + STATUS);
	struct sugilite_job *job;

	if (!status)
		return IRQ_NONE;
	recorder_note(RECORDER_CHIP | RECORDER_END, status, 0);
	spin_lock(&s->job_lock);
	if (status & STATUS_DRAW)
		writel(0, s->core + DRAW_ACK);
	if (status & STATUS_COPY)
		writel(0, s->core + COPY_RUN);
	if (status & STATUS_FILL)
		writel(0, s->core + FILL_CONTROL);
	if (status & STATUS_OTHER) {
		writel(1, s->core + 0x3c);
		writel(1, s->core + 0x44);
	}
	job = step_end(s, status);
	spin_unlock(&s->job_lock);
	if (job)
		job_end(s, job, 0);
	return IRQ_HANDLED;
}

static struct dma_fence *sched_run(struct drm_sched_job *base)
{
	struct sugilite_job *job = to_job(base);
	struct sugilite *s = container_of(base->sched, struct sugilite, sched);
	struct dma_fence *done;
	unsigned long flags;
	int ret;

	if (base->s_fence->finished.error)
		return NULL;
	done = kzalloc(sizeof(*done), GFP_KERNEL);
	if (!done)
		return ERR_PTR(-ENOMEM);
	ret = pm_runtime_resume_and_get(s->drm.dev);
	if (ret) {
		kfree(done);
		return ERR_PTR(ret);
	}
	dma_fence_init(done, &done_ops, &s->fence_lock, s->fence_context, ++s->fence_seqno);
	job->done = dma_fence_get(done);
	spin_lock_irqsave(&s->job_lock, flags);
	s->running = job;
	job_start(s, job);
	spin_unlock_irqrestore(&s->job_lock, flags);
	return done;
}

static enum drm_gpu_sched_stat sched_timedout(struct drm_sched_job *base)
{
	struct sugilite_job *job = to_job(base);
	struct sugilite *s = container_of(base->sched, struct sugilite, sched);
	const struct drm_sugilite_step *step;
	const u32 *arg;

	spin_lock_irq(&s->job_lock);
	if (s->running != job) {
		spin_unlock_irq(&s->job_lock);
		return DRM_GPU_SCHED_STAT_NO_HANG;
	}
	s->running = NULL;
	spin_unlock_irq(&s->job_lock);
	step = &job->steps[job->at];
	arg = (const u32 *)&step->fill;
	drm_err(&s->drm, "job of kind %u did not finish, step %u of %u, status %08x, job %08x %08x %08x %08x %08x\n", step->kind, job->at + 1, job->count,
		readl(s->core + STATUS), arg[0], arg[1], arg[2], arg[3], arg[4]);
	drm_sched_stop(&s->sched, base);
	disable_irq(s->irq);
	clocks_off(s);
	clocks_on(s);
	core_setup(s);
	enable_irq(s->irq);
	job_end(s, job, -ETIMEDOUT);
	drm_sched_start(&s->sched, -ETIMEDOUT);
	return DRM_GPU_SCHED_STAT_RESET;
}

static void sched_free(struct drm_sched_job *base)
{
	struct sugilite_job *job = to_job(base);

	drm_sched_job_cleanup(base);
	dma_fence_put(job->done);
	kfree(job);
}

static const struct drm_sched_backend_ops sched_ops = {
	.run_job = sched_run,
	.timedout_job = sched_timedout,
	.free_job = sched_free,
};

/* The chip has no memory protection: a wrong address would go to whatever hardware is there. Addresses inside of lists are not checked. */
static bool in_ram(u32 start, u64 size)
{
	return start >= PHYS_OFFSET && start + size <= (u64)PHYS_OFFSET + SZ_1G;
}

/* The bytes that a plain copy reaches over. gap: gap << 16 | piece, in units of 16 bytes. 0: a gap without a piece */
static u64 copy_reach(u32 length, u32 gap)
{
	u32 piece = (gap & 0xffff) * 16;

	if (!(gap >> 16))
		return length;
	return piece ? length + (u64)(length / piece) * (gap >> 16) * 16 : 0;
}

static bool copy_valid(const struct drm_sugilite_copy *c)
{
	u64 from = 4ull * (c->size_from >> 16) * (c->size_from & 0xffff), to = 4ull * (c->size_to >> 16) * (c->size_to & 0xffff);

	if (c->config & SUGILITE_COPY_PLAIN)
		from = copy_reach(c->length, c->gap_from), to = copy_reach(c->length, c->gap_to);
	else if ((c->size_from | c->size_to) & 15)
		return false;	/* scrambles the picture, and a width of 8 also the copies after it */
	return from && to && !((c->from | c->to) & 7) && in_ram(c->from, from) && in_ram(c->to, to);
}

static bool step_valid(const struct drm_sugilite_step *a)
{
	if (a->pad)
		return false;
	switch (a->kind) {
	case SUGILITE_FILL:
		return a->fill.start < a->fill.end && in_ram(a->fill.start, a->fill.end - a->fill.start) && !((a->fill.start | a->fill.end) & 7) && !(a->fill.control & ~FILL_ALLOWED);
	case SUGILITE_COPY:
		return copy_valid(&a->copy);
	case SUGILITE_DRAW:
		return a->draw.count && !(a->draw.address & 15) && in_ram(a->draw.address, 8ull * a->draw.count);
	}
	return false;
}

static struct sugilite_job *job_new(u32 count)
{
	struct sugilite_job *job = kzalloc_flex(*job, steps, count);

	return job;
}

/* Takes the job, also if it fails. fence_fd: the one to wait for, and then the one of this job */
static int submit(struct drm_file *file, struct sugilite_job *job, u32 flags, s32 *fence_fd)
{
	struct sugilite_file *f = file->driver_priv;
	struct sync_file *out = NULL;
	struct dma_fence *in;
	int ret, fd = -1;

	for (u32 i = 0; i < job->count; i++)
		if (!step_valid(&job->steps[i]) || flags & ~(SUGILITE_FENCE_IN | SUGILITE_FENCE_OUT)) {
			kfree(job);
			return -EINVAL;
		}
	ret = drm_sched_job_init(&job->base, &f->entity, 1, f, file->client_id);
	if (ret) {
		kfree(job);
		return ret;
	}
	if (flags & SUGILITE_FENCE_IN) {
		in = sync_file_get_fence(*fence_fd);
		ret = in ? drm_sched_job_add_dependency(&job->base, in) : -EINVAL;
		if (ret)
			goto fail;
	}
	if (flags & SUGILITE_FENCE_OUT) {
		fd = get_unused_fd_flags(O_CLOEXEC);
		if (fd < 0) {
			ret = fd;
			goto fail;
		}
	}

	mutex_lock(&f->lock);
	if (fd >= 0) {
		/* arming cannot be undone, so the sync file comes first and gets its fence below */
		struct dma_fence *finished = &job->base.s_fence->finished;

		drm_sched_job_arm(&job->base);
		out = sync_file_create(finished);
	} else {
		drm_sched_job_arm(&job->base);
	}
	dma_fence_put(f->last);
	f->last = dma_fence_get(&job->base.s_fence->finished);
	drm_sched_entity_push_job(&job->base);
	mutex_unlock(&f->lock);
	WRITE_ONCE(f->looked, 0);
	wake_up_all(&to_sugilite(file->minor->dev)->handed_in);

	if (fd < 0)
		return 0;
	if (!out) {	/* the job runs, but nobody can wait for it */
		put_unused_fd(fd);
		return -ENOMEM;
	}
	fd_install(fd, out->file);
	*fence_fd = fd;
	return 0;
fail:
	drm_sched_job_cleanup(&job->base);
	kfree(job);
	return ret;
}

static int submit_ioctl(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct drm_sugilite_submit *a = data;
	struct sugilite_job *job = job_new(1);

	if (!job)
		return -ENOMEM;
	job->steps[0].kind = a->kind;
	job->steps[0].pad = a->pad;
	job->steps[0].copy = a->copy;	/* the largest one */
	return submit(file, job, a->flags, &a->fence_fd);
}

static int submit_steps_ioctl(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct drm_sugilite_submit_steps *a = data;
	struct sugilite_job *job;

	if (!a->count || a->count > SUGILITE_STEPS || a->pad)
		return -EINVAL;
	job = job_new(a->count);
	if (!job)
		return -ENOMEM;
	if (copy_from_user(job->steps, u64_to_user_ptr(a->steps), array_size(a->count, sizeof(job->steps[0])))) {
		kfree(job);
		return -EFAULT;
	}
	return submit(file, job, a->flags, &a->fence_fd);
}

/* Memory */

/* To compare: programs then use one job for each step, and all shared pictures are lines. */
static bool version_1_0;
module_param(version_1_0, bool, 0444);
MODULE_PARM_DESC(version_1_0, "behave like the first version of this driver");

/* Jobs name addresses, not buffers. So whoever changes or gives back a buffer waits for all jobs that the program has started until now. */
static void file_wait(struct sugilite_file *f)
{
	struct dma_fence *last;

	mutex_lock(&f->lock);
	last = dma_fence_get(f->last);
	mutex_unlock(&f->lock);
	if (last)
		dma_fence_wait(last, false);
	dma_fence_put(last);
}

/* If another program uses the buffer too, then that one has its own handle. */
static void bo_close(struct drm_gem_object *obj, struct drm_file *file)
{
	file_wait(file->driver_priv);
}

static void bo_sync(struct drm_gem_dma_object *bo, u32 to, size_t offset, size_t size)
{
	struct device *dev = bo->base.dev->dev;

	if (!bo->map_noncoherent || !size)
		return;	/* uncached: nothing to do */
	if (to == SUGILITE_SYNC_FOR_CHIP)
		dma_sync_single_range_for_device(dev, bo->dma_addr, offset, size, DMA_TO_DEVICE);
	else
		dma_sync_single_range_for_cpu(dev, bo->dma_addr, offset, size, DMA_FROM_DEVICE);
}

#define to_bo(obj) container_of(to_drm_gem_dma_obj(obj), struct sugilite_bo, base)

/* Eight lines are 8x8 points after 8x8 points in the tiles, and a point's place among its 64 has the bits of x and y in turns: yxyxyx. */
#define LINES_OF_TILES(type) \
	for (u32 x = 0; x < width; x++) { \
		const type *from = (const type *)row + (x & ~7) * 8 + ((x & 1) | (x & 2) << 1 | (x & 4) << 2); \
		type *to = (type *)at + x; \
		to[0] = from[0]; to[width] = from[2]; to[2 * width] = from[8]; to[3 * width] = from[10]; \
		to[4 * width] = from[32]; to[5 * width] = from[34]; to[6 * width] = from[40]; to[7 * width] = from[42]; \
	}

/* Makes lines of tiles, in the same place. It is not often needed: for a picture of the screen in a file, for instance. A job of any program may still have to read the tiles. */
static int bo_untile(struct sugilite_bo *bo)
{
	u32 width = bo->tiles & 0xffff, height = bo->tiles >> 16;
	size_t size = width * 8 * bo->bytes;
	void *row = kvmalloc(size, GFP_KERNEL), *at = bo->base.vaddr;
	struct drm_device *drm = bo->base.base.dev;
	struct drm_file *file;

	if (!row)
		return -ENOMEM;
	mutex_lock(&drm->filelist_mutex);
	list_for_each_entry(file, &drm->filelist, lhead) {
		struct sugilite_file *f = file->driver_priv;

		/* It looks and draws within milliseconds. But perhaps it does not draw at all: 100 ms after its look nobody waits for it any more. */
		unsigned long looked = READ_ONCE(f->looked);
		long left = looked + HZ / 10 - jiffies;

		if (looked && left > 0)
			wait_event_timeout(to_sugilite(drm)->handed_in, !READ_ONCE(f->looked), left);
		file_wait(f);
	}
	mutex_unlock(&drm->filelist_mutex);
	bo_sync(&bo->base, SUGILITE_SYNC_FOR_CPU, 0, height / 8 * size);
	for (u32 y = 0; y < height; y += 8, at += size) {
		memcpy(row, at, size);
		if (bo->bytes == 4)
			LINES_OF_TILES(u32)
		else
			LINES_OF_TILES(u16)
		cond_resched();
	}
	bo_sync(&bo->base, SUGILITE_SYNC_FOR_CHIP, 0, height / 8 * size);
	kvfree(row);
	return 0;
}

/* The processor is about to use the buffer, or has written it. After that it holds lines. */
static int bo_lines(struct sugilite_bo *bo, bool begin, bool write)
{
	int ret = 0;

	mutex_lock(&bo->lock);
	if (bo->tiles && bo->tiles != SUGILITE_BLANK && begin)
		ret = bo_untile(bo);
	if (!ret && (write || bo->tiles != SUGILITE_BLANK))
		bo->tiles = 0;
	mutex_unlock(&bo->lock);
	return ret;
}

/* Shared buffers are the usual ones of DRM, and DMA_BUF_IOCTL_SYNC works on them. Programs without this device need it. */
static int share_begin(struct dma_buf *buf, enum dma_data_direction dir)
{
	struct drm_gem_object *obj = buf->priv;
	int ret = bo_lines(to_bo(obj), true, dir != DMA_FROM_DEVICE);

	if (!ret && dir != DMA_TO_DEVICE)
		bo_sync(to_drm_gem_dma_obj(obj), SUGILITE_SYNC_FOR_CPU, 0, obj->size);
	return ret;
}

static int share_end(struct dma_buf *buf, enum dma_data_direction dir)
{
	struct drm_gem_object *obj = buf->priv;

	if (dir != DMA_FROM_DEVICE) {
		bo_lines(to_bo(obj), false, true);
		bo_sync(to_drm_gem_dma_obj(obj), SUGILITE_SYNC_FOR_CHIP, 0, obj->size);
	}
	return 0;
}

static const struct dma_buf_ops share_ops = {
	.attach = drm_gem_map_attach,
	.detach = drm_gem_map_detach,
	.map_dma_buf = drm_gem_map_dma_buf,
	.unmap_dma_buf = drm_gem_unmap_dma_buf,
	.release = drm_gem_dmabuf_release,
	.mmap = drm_gem_dmabuf_mmap,
	.vmap = drm_gem_dmabuf_vmap,
	.vunmap = drm_gem_dmabuf_vunmap,
	.begin_cpu_access = share_begin,
	.end_cpu_access = share_end,
};

static struct dma_buf *bo_export(struct drm_gem_object *obj, int flags)
{
	struct dma_buf_export_info info = {
		.exp_name = KBUILD_MODNAME,
		.owner = THIS_MODULE,
		.ops = &share_ops,
		.size = obj->size,
		.flags = flags,
		.priv = obj,
		.resv = obj->resv,
	};

	return drm_gem_dmabuf_export(obj->dev, &info);
}

static struct drm_gem_object *bo_import(struct drm_device *drm, struct dma_buf *buf)
{
	struct drm_gem_object *obj = buf->priv;

	if (buf->ops != &share_ops || obj->dev != drm)
		return drm_gem_prime_import(drm, buf);
	drm_gem_object_get(obj);
	return obj;
}

/*
 * The chip needs memory in one piece. The area for that (CMA) holds the contents of files in the meantime. To get them out
 * takes time, they have to be read from the slow memory card again, and with little free memory it fails, which ends Android.
 * So the driver takes what the chip usually needs when it starts, and only the rest comes out of the area.
 */
static unsigned int pool_mb[2] = { 16, 24 };
module_param_array(pool_mb, uint, NULL, 0444);
MODULE_PARM_DESC(pool_mb, "MB for uncached and for cached buffers");

static void *memory_new(struct drm_device *drm, dma_addr_t *dma_addr, size_t size, bool cached)
{
	if (cached)	/* the direction has to be the one that drm_gem_dma_free() gives */
		return dma_alloc_noncoherent(drm->dev, size, dma_addr, DMA_TO_DEVICE, GFP_KERNEL | __GFP_NOWARN);
	return dma_alloc_wc(drm->dev, size, dma_addr, GFP_KERNEL | __GFP_NOWARN);
}

static void pools_end(struct drm_device *drm, void *unused)
{
	struct sugilite *s = to_sugilite(drm);

	for (int i = 0; i < 2; i++) {
		struct sugilite_pool *p = &s->pools[i];

		if (!p->vaddr)
			continue;
		drm_mm_takedown(&p->mm);
		if (i)
			dma_free_noncoherent(drm->dev, p->size, p->vaddr, p->dma_addr, DMA_TO_DEVICE);
		else
			dma_free_wc(drm->dev, p->size, p->vaddr, p->dma_addr);
	}
}

static int pools_begin(struct sugilite *s)
{
	mutex_init(&s->pool_lock);
	for (int i = 0; i < 2; i++) {
		struct sugilite_pool *p = &s->pools[i];

		p->size = (size_t)pool_mb[i] << 20;
		p->vaddr = p->size ? memory_new(&s->drm, &p->dma_addr, p->size, i) : NULL;
		if (p->vaddr)
			drm_mm_init(&p->mm, 0, p->size);
		else if (p->size)
			drm_warn(&s->drm, "no pool of %zu bytes\n", p->size);
	}
	return drmm_add_action_or_reset(&s->drm, pools_end, NULL);
}

static bool pool_take(struct sugilite *s, struct sugilite_bo *bo, size_t size, bool cached)
{
	struct sugilite_pool *p = &s->pools[cached];
	int ret = -ENOSPC;

	mutex_lock(&s->pool_lock);
	if (p->vaddr)
		ret = drm_mm_insert_node_generic(&p->mm, &bo->place, size, PAGE_SIZE, 0, DRM_MM_INSERT_BEST);	/* a program maps whole pages */
	if (ret)
		s->outside++;
	mutex_unlock(&s->pool_lock);
	if (ret)
		return false;
	bo->base.vaddr = p->vaddr + bo->place.start;
	bo->base.dma_addr = p->dma_addr + bo->place.start;
	memset(bo->base.vaddr, 0, size);	/* another program's pictures */
	return true;
}

static void bo_free(struct drm_gem_object *obj)
{
	struct sugilite_bo *bo = to_bo(obj);
	struct sugilite *s = to_sugilite(obj->dev);

	if (drm_mm_node_allocated(&bo->place)) {
		mutex_lock(&s->pool_lock);
		drm_mm_remove_node(&bo->place);
		mutex_unlock(&s->pool_lock);
		bo->base.vaddr = NULL;	/* nothing for drm_gem_dma_free() to give back */
	}
	drm_gem_dma_free(&bo->base);
}

static int pools_show(struct seq_file *m, void *unused)
{
	struct drm_debugfs_entry *e = m->private;
	struct sugilite *s = to_sugilite(e->dev);
	struct drm_printer out = drm_seq_file_printer(m);

	mutex_lock(&s->pool_lock);
	for (int i = 0; i < 2; i++) {
		seq_printf(m, "%s\n", i ? "cached" : "uncached");
		if (s->pools[i].vaddr)
			drm_mm_print(&s->pools[i].mm, &out);
	}
	seq_printf(m, "outside %u refused %u\n", s->outside, s->refused);
	mutex_unlock(&s->pool_lock);
	return 0;
}

static const struct drm_debugfs_info debug_files[] = { { "memory", pools_show, 0 } };

static const struct drm_gem_object_funcs bo_funcs = {
	.export = bo_export,
	.free = bo_free,
	.close = bo_close,
	.print_info = drm_gem_dma_object_print_info,
	.get_sg_table = drm_gem_dma_object_get_sg_table,
	.vmap = drm_gem_dma_object_vmap,
	.mmap = drm_gem_dma_object_mmap,
	.vm_ops = &drm_gem_dma_vm_ops,
};

static struct drm_gem_object *bo_object(struct drm_device *drm, size_t size)
{
	struct sugilite_bo *bo = kzalloc(sizeof(*bo), GFP_KERNEL);

	if (!bo)
		return ERR_PTR(-ENOMEM);
	bo->base.base.funcs = &bo_funcs;
	mutex_init(&bo->lock);
	bo->tiles = SUGILITE_BLANK;
	return &bo->base.base;
}

/* drm_gem_dma_create() has the choice between cached and uncached only for a whole driver. */
static struct drm_gem_dma_object *bo_create(struct drm_device *drm, size_t size, bool cached)
{
	struct drm_gem_object *obj = bo_object(drm, size);
	struct sugilite *s = to_sugilite(drm);
	struct drm_gem_dma_object *bo;
	int ret;

	if (IS_ERR(obj))
		return ERR_CAST(obj);
	bo = to_drm_gem_dma_obj(obj);
	bo->map_noncoherent = cached;
	ret = drm_gem_object_init(drm, obj, size);
	if (ret) {
		kfree(bo);
		return ERR_PTR(ret);
	}
	ret = drm_gem_create_mmap_offset(obj);
	if (!ret) {
		if (!pool_take(s, to_bo(obj), size, cached))
			for (int i = 0; i < 20 && !(bo->vaddr = memory_new(drm, &bo->dma_addr, size, cached)); i++)
				msleep(20);	/* until Linux has some free memory again */
		if (!bo->vaddr) {
			s->refused++;
			ret = -ENOMEM;
		}
		if (!ret && cached)	/* the zeros are still in the cache, and would get into the memory after the chip's results */
			dma_sync_single_for_device(drm->dev, bo->dma_addr, size, DMA_TO_DEVICE);
	}
	if (ret) {
		drm_gem_object_put(obj);
		return ERR_PTR(ret);
	}
	return bo;
}

static int gem_new_ioctl(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct drm_sugilite_gem_new *a = data;
	struct drm_gem_dma_object *bo;
	int ret;

	if (!a->size || a->size > SZ_64M || a->flags & ~SUGILITE_BO_CACHED)
		return -EINVAL;
	bo = bo_create(drm, PAGE_ALIGN(a->size), a->flags & SUGILITE_BO_CACHED);
	if (IS_ERR(bo))
		return PTR_ERR(bo);
	a->address = bo->dma_addr;
	a->offset = drm_vma_node_offset_addr(&bo->base.vma_node);
	ret = drm_gem_handle_create(file, &bo->base, &a->handle);
	drm_gem_object_put(&bo->base);
	return ret;
}

static int gem_info_ioctl(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct drm_sugilite_gem_info *a = data;
	struct drm_gem_object *obj = drm_gem_object_lookup(file, a->handle);

	if (!obj)
		return -ENOENT;
	a->address = to_drm_gem_dma_obj(obj)->dma_addr;
	a->size = obj->size;
	if (to_drm_gem_dma_obj(obj)->map_noncoherent && !version_1_0) {
		struct sugilite_file *f = file->driver_priv;
		struct sugilite_bo *bo = to_bo(obj);

		mutex_lock(&bo->lock);
		a->tiles = bo->tiles;
		if (bo->tiles && bo->tiles != SUGILITE_BLANK)
			WRITE_ONCE(f->looked, jiffies | 1);
		mutex_unlock(&bo->lock);
	} else {
		a->tiles = 0;
	}
	a->offset = drm_vma_node_offset_addr(&obj->vma_node);
	drm_gem_object_put(obj);
	return 0;
}

static int gem_tiles_ioctl(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct drm_sugilite_gem_tiles *a = data;
	struct drm_gem_object *obj = drm_gem_object_lookup(file, a->handle);
	u32 width = a->tiles & 0xffff, height = a->tiles >> 16;
	int ret = 0;

	if (!obj)
		return -ENOENT;
	/* An uncached one can be read without asking the kernel, and the display does it. */
	if (!to_drm_gem_dma_obj(obj)->map_noncoherent || version_1_0 || !width || !height || (width | height) & 7 || (a->bytes != 2 && a->bytes != 4) || a->pad ||
	    (u64)width * height * a->bytes > obj->size) {
		ret = -EINVAL;
	} else {
		struct sugilite_bo *bo = to_bo(obj);

		mutex_lock(&bo->lock);
		bo->tiles = a->tiles;
		bo->bytes = a->bytes;
		mutex_unlock(&bo->lock);
	}
	drm_gem_object_put(obj);
	return ret;
}

static int gem_sync_ioctl(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct drm_sugilite_gem_sync *a = data;
	struct drm_gem_object *obj = drm_gem_object_lookup(file, a->handle);
	struct sugilite_file *f = file->driver_priv;
	u32 to = a->to & ~SUGILITE_SYNC_AS_IT_IS;
	int ret = 0;

	if (!obj)
		return -ENOENT;
	if (to > SUGILITE_SYNC_FOR_CHIP || a->offset > obj->size || a->size > obj->size - a->offset) {
		ret = -EINVAL;
	} else if (to == a->to) {
		WRITE_ONCE(f->looked, 0);	/* who asks for lines does not wait for itself */
		ret = bo_lines(to_bo(obj), to == SUGILITE_SYNC_FOR_CPU, to == SUGILITE_SYNC_FOR_CHIP);
	}
	if (!ret)
		bo_sync(to_drm_gem_dma_obj(obj), to, a->offset, a->size);
	drm_gem_object_put(obj);
	return ret;
}

/* Device */

static int file_open(struct drm_device *drm, struct drm_file *file)
{
	struct sugilite *s = to_sugilite(drm);
	struct drm_gpu_scheduler *sched = &s->sched;
	struct sugilite_file *f = kzalloc(sizeof(*f), GFP_KERNEL);
	int ret;

	if (!f)
		return -ENOMEM;
	mutex_init(&f->lock);
	/* Its picture has to be ready for the next round of the screen, those of the apps can wait for one job. Only fences say what has to come first. */
	ret = drm_sched_entity_init(&f->entity, hurry && capable_noaudit(CAP_SYS_NICE) ? DRM_SCHED_PRIORITY_HIGH : DRM_SCHED_PRIORITY_NORMAL, &sched, 1, NULL);
	if (ret) {
		kfree(f);
		return ret;
	}
	file->driver_priv = f;
	return 0;
}

static void file_close(struct drm_device *drm, struct drm_file *file)
{
	struct sugilite_file *f = file->driver_priv;

	drm_sched_entity_destroy(&f->entity);
	dma_fence_put(f->last);
	mutex_destroy(&f->lock);
	kfree(f);
}

static const struct drm_ioctl_desc ioctls[] = {
	DRM_IOCTL_DEF_DRV(SUGILITE_GEM_NEW, gem_new_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(SUGILITE_GEM_INFO, gem_info_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(SUGILITE_GEM_SYNC, gem_sync_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(SUGILITE_SUBMIT, submit_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(SUGILITE_GEM_TILES, gem_tiles_ioctl, DRM_RENDER_ALLOW),
	DRM_IOCTL_DEF_DRV(SUGILITE_SUBMIT_STEPS, submit_steps_ioctl, DRM_RENDER_ALLOW),
};

/* /proc/PID/fdinfo says how much memory a program has */
static void show_memory(struct drm_printer *p, struct drm_file *file) { drm_show_memory_stats(p, file); }

static const struct file_operations fops = {
	.owner = THIS_MODULE,
	.open = drm_open,
	.release = drm_release,
	.unlocked_ioctl = drm_ioctl,
	.compat_ioctl = drm_compat_ioctl,
	.poll = drm_poll,
	.read = drm_read,
	.llseek = noop_llseek,
	.mmap = drm_gem_mmap,
	.show_fdinfo = drm_show_fdinfo,
	.fop_flags = FOP_UNSIGNED_OFFSET,
	DRM_GEM_DMA_UNMAPPED_AREA_FOPS
};

static struct drm_driver driver = {
	.driver_features = DRIVER_GEM | DRIVER_RENDER,
	.open = file_open,
	.postclose = file_close,
	.gem_create_object = bo_object,
	.gem_prime_import = bo_import,
	.gem_prime_import_sg_table = drm_gem_dma_prime_import_sg_table,
	.ioctls = ioctls,
	.num_ioctls = ARRAY_SIZE(ioctls),
	.fops = &fops,
	.show_fdinfo = show_memory,
	.name = "sugilite",
	.desc = "DMP SUGILITE graphics",
	.major = 1,
	.minor = 1,
};

static int sugilite_probe(struct platform_device *pdev)
{
	static const char * const ports[] = { "port0", "port1", "port2", "port3" };
	struct device *dev = &pdev->dev;
	struct drm_sched_init_args sched = {
		.ops = &sched_ops,
		.num_rqs = DRM_SCHED_PRIORITY_COUNT,
		.credit_limit = 1,
		.timeout = msecs_to_jiffies(TIMEOUT_MS),
		.name = "sugilite",
		.dev = dev,
	};
	struct sugilite *s;
	int ret;

	driver.minor = !version_1_0;
	s = devm_drm_dev_alloc(dev, &driver, struct sugilite, drm);
	if (IS_ERR(s))
		return PTR_ERR(s);
	platform_set_drvdata(pdev, s);
	spin_lock_init(&s->fence_lock);
	spin_lock_init(&s->job_lock);
	init_waitqueue_head(&s->handed_in);
	s->fence_context = dma_fence_context_alloc(1);

	s->core = devm_platform_ioremap_resource_byname(pdev, "core");
	if (IS_ERR(s->core))
		return PTR_ERR(s->core);
	for (int i = 0; i < ARRAY_SIZE(ports); i++) {
		s->ports[i] = devm_platform_ioremap_resource_byname(pdev, ports[i]);
		if (IS_ERR(s->ports[i]))
			return PTR_ERR(s->ports[i]);
	}
	s->clock = devm_platform_ioremap_resource_byname(pdev, "clock");
	if (IS_ERR(s->clock))
		return PTR_ERR(s->clock);
	s->reset = devm_platform_ioremap_resource_byname(pdev, "reset");
	if (IS_ERR(s->reset))
		return PTR_ERR(s->reset);
	s->companion = platform_get_resource_byname(pdev, IORESOURCE_MEM, "companion");
	if (!s->companion)
		return -EINVAL;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	ret = pools_begin(s);
	if (ret)
		return ret;
	INIT_WORK(&s->step, step_next);
	/*
	 * 0.1 ms of work for a job, but the chip stands still until it is done. No real-time priority: whoever follows the
	 * sensor goes first. /sys/bus/workqueue/devices/sugilite/cpumask keeps it off that program's core as well.
	 */
	s->queue = devm_alloc_ordered_workqueue(dev, "sugilite", WQ_MEM_RECLAIM | WQ_SYSFS | (hurry ? WQ_HIGHPRI : 0));
	if (!s->queue)
		return -ENOMEM;
	sched.submit_wq = s->queue;
	s->irq = platform_get_irq(pdev, 0);
	if (s->irq < 0)
		return s->irq;
	ret = devm_request_irq(dev, s->irq, sugilite_irq, IRQF_NO_AUTOEN, "sugilite", s);
	if (ret)
		return ret;
	ret = drm_sched_init(&s->sched, &sched);
	if (ret)
		return ret;
	pm_runtime_set_autosuspend_delay(dev, IDLE_MS);
	pm_runtime_use_autosuspend(dev);
	pm_runtime_enable(dev);
	drm_debugfs_add_files(&s->drm, debug_files, ARRAY_SIZE(debug_files));
	ret = drm_dev_register(&s->drm, 0);
	if (ret) {
		pm_runtime_dont_use_autosuspend(dev);
		pm_runtime_disable(dev);
		drm_sched_fini(&s->sched);
	}
	return ret;
}

static void sugilite_remove(struct platform_device *pdev)
{
	struct sugilite *s = platform_get_drvdata(pdev);

	drm_dev_unplug(&s->drm);
	drm_sched_fini(&s->sched);
	spin_lock_irq(&s->job_lock);
	s->running = NULL;
	s->between = NULL;	/* no further step: the clock goes off */
	spin_unlock_irq(&s->job_lock);
	cancel_work_sync(&s->step);
	pm_runtime_dont_use_autosuspend(&pdev->dev);
	pm_runtime_disable(&pdev->dev);
	if (!pm_runtime_status_suspended(&pdev->dev))
		sugilite_suspend(&pdev->dev);
}

static const struct of_device_id sugilite_of_match[] = {
	{ .compatible = "sony,cxd90014-sugilite" },
	{ }
};
MODULE_DEVICE_TABLE(of, sugilite_of_match);

static struct platform_driver sugilite_driver = {
	.probe = sugilite_probe,
	.remove = sugilite_remove,
	.driver = {
		.name = "sugilite",
		.of_match_table = sugilite_of_match,
		.pm = pm_ptr(&sugilite_pm),
	},
};
module_platform_driver(sugilite_driver);

MODULE_DESCRIPTION("DMP SUGILITE graphics in Sony CXD90014 cameras");
MODULE_LICENSE("GPL");
