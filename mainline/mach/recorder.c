// SPDX-License-Identifier: GPL-2.0-only
/*
 * What the camera was doing when it stopped, in memory that a restart by the watchdog leaves alone: the kernel's log, and for each processor the last interrupts, switches of
 * threads and traps, and what was begun with the graphics chip, the memory card, the power chip and the touch panel. tools/recorder.py reads it afterwards.
 *
 * The memory is mapped as a device, so each word leaves the processor and both caches at once. A cached one would be lost with the caches. That memory is a node of the
 * device tree with compatible = "sony,cxd90014-recorder". It has two halves. Each start of a kernel takes the one that was not used last, so the record of a stop
 * outlives the next start as well.
 *
 * recorder.on=0 on the command line: nothing of this. recorder.traps=0: not the traps, which are the most frequent.
 * /sys/module/recorder/parameters/fed: init.sh writes to it whenever it feeds the watchdog. After 45 s without that the memory, the threads that wait and all processors go into
 * the log, because at 90 s the camera restarts.
 * recorder_asked() is for a camera whose threads do not go on any more, but whose USB still takes requests: tools/usb_restart.py asks for it (drivers/usb/gadget/udc). Writing to
 * /sys/module/recorder/parameters/ask does the same.
 */
#include <linux/atomic.h>
#include <linux/hrtimer.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/mm.h>
#include <linux/mmc/core.h>
#include <linux/mmc/host.h>
#include <linux/moduleparam.h>
#include <linux/nmi.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/reboot.h>
#include <linux/recorder.h>
#include <linux/sched/clock.h>
#include <linux/sched/debug.h>
#include <linux/sched/loadavg.h>
#include <linux/sched/stat.h>
#include <linux/swap.h>
#include <linux/timer.h>
#include <linux/unaligned.h>
#include <linux/utsname.h>
#include <linux/vmstat.h>
#include <asm/irq_regs.h>
#include <trace/events/irq.h>
#include <trace/events/mmc.h>
#include <trace/events/printk.h>
#include <trace/events/sched.h>

#undef MODULE_PARAM_PREFIX
#define MODULE_PARAM_PREFIX "recorder."

#define MAGIC		0x35524543	/* "CER5" */
#define CPU_EVENTS	1024
#define EVENTS		4096
#define LATE		(45 * HZ)

/* One half of the memory. The log takes the rest. */
struct record {
	u32 magic, start, log_size;	/* start: number of this start, the higher one is the newer record */
	u32 log_end;			/* bytes written so far, the place is this modulo log_size */
	u32 traps[NR_CPUS];
	char kernel[96];
	u32 pad[4096 / 4 - 4 - NR_CPUS - 24];
	struct recorder_event cpu[NR_CPUS][CPU_EVENTS], events[EVENTS];
	char log[];
};

static struct record __iomem *record;
static u32 log_size;
static atomic_t log_end, events_end;
static DEFINE_PER_CPU(u32, cpu_end);
u32 __iomem *recorder_traps;
EXPORT_SYMBOL_GPL(recorder_traps);

static bool on = true, traps = true;
module_param(on, bool, 0444);
module_param(traps, bool, 0444);

static void note(struct recorder_event __iomem *e, u32 number, unsigned int kind, u32 a, u32 b)
{
	writel_relaxed((u32)(local_clock() >> 10), &e->when);
	writel_relaxed(a, &e->a);
	writel_relaxed(b, &e->b);
	writel_relaxed(number << 16 | kind << 8 | raw_smp_processor_id(), &e->what);
}

/* Drivers call this right before they give the hardware something to do, and when it has done it. */
void recorder_note(unsigned int kind, u32 a, u32 b)
{
	struct record __iomem *r = READ_ONCE(record);
	u32 number;

	if (!r)
		return;
	number = atomic_inc_return(&events_end);
	note(&r->events[number % EVENTS], number, kind, a, b);
}
EXPORT_SYMBOL_GPL(recorder_note);

/* The same for what belongs to one processor. Interrupts are off. */
static void cpu_note(unsigned int kind, u32 a, u32 b)
{
	u32 number = __this_cpu_inc_return(cpu_end);

	note(&record->cpu[raw_smp_processor_id()][number % CPU_EVENTS], number, kind, a, b);
}

static void see_irq(void *unused, int irq, struct irqaction *action)
{
	struct pt_regs *regs = get_irq_regs();

	cpu_note(RECORDER_IRQ, irq, regs ? regs->ARM_pc : 0);
}

static void see_irq_end(void *unused, int irq, struct irqaction *action, int ret)
{
	cpu_note(RECORDER_IRQ | RECORDER_END, irq, ret);
}

static void see_switch(void *unused, bool preempt, struct task_struct *prev, struct task_struct *next, unsigned int state)
{
	cpu_note(RECORDER_SWITCH, next->pid, get_unaligned_le32(next->comm));
	recorder_trap(0);	/* it can be on another processor when it goes on */
}

static void see_card(void *unused, struct mmc_host *host, struct mmc_request *mrq)
{
	recorder_note(RECORDER_CARD, host->index << 16 | (mrq->cmd ? mrq->cmd->opcode : 0xffff), mrq->cmd ? mrq->cmd->arg : 0);
}

static void see_card_end(void *unused, struct mmc_host *host, struct mmc_request *mrq)
{
	recorder_note(RECORDER_CARD | RECORDER_END, host->index << 16 | (mrq->cmd ? mrq->cmd->opcode : 0xffff),
		      mrq->cmd && mrq->cmd->error ? mrq->cmd->error : mrq->data ? mrq->data->error : 0);
}

/* A line for the log. Lines of several processors can come at once: each one takes its place first. */
static void line(const char *text, size_t len)
{
	char head[32];
	u64 now = local_clock();
	u32 us = do_div(now, NSEC_PER_SEC) / 1000, n = scnprintf(head, sizeof(head), "\n[%5u.%06u %u] ", (u32)now, us, raw_smp_processor_id()), at;

	len = min(len, 1000);
	at = atomic_fetch_add(n + len, &log_end);
	for (u32 i = 0, part; i < n + len; i += part) {
		u32 to = (at + i) % log_size;

		part = min(i < n ? n - i : n + len - i, log_size - to);
		memcpy_toio(record->log + to, i < n ? head + i : text + i - n, part);
	}
	writel_relaxed(at + n + len, &record->log_end);
}

/* All of the kernel's messages, whatever the console shows of them. This is called where a message is stored, so nobody who holds the console's lock can keep it from here. */
static void see_message(void *unused, const char *text, size_t len)
{
	line(text, len);
}

/* Once a second: does the kernel still live, does it have memory, and how old is the last feeding? The processors take turns, so the lines go on without the one that hangs. */
static unsigned long fed;
static bool feeds, late;
static DEFINE_PER_CPU(struct timer_list, beat);

static unsigned long vm_events(enum vm_event_item item)	/* all_vm_events() may sleep */
{
	unsigned long sum = 0;
	int cpu;

	for_each_online_cpu(cpu)
		sum += per_cpu(vm_event_states, cpu).event[item];
	return sum;
}

static void processors(void)
{
	int cpu;

	for_each_online_cpu(cpu) {
		struct task_struct *t = cpu_curr_snapshot(cpu);

		pr_warn("recorder: processor %d has %s, %d\n", cpu, t->comm, t->pid);
	}
}

/* Can come in an interrupt, and when the clock stands still: nothing here waits for time to pass. That is why the other processors are not asked for their stacks. */
void recorder_asked(void)
{
	u64 then = local_clock();

	for (u32 i = 0; i < 1000000; i++)
		cpu_relax();
	pr_warn("recorder: asked. A million rounds take %llu ns, jiffies %lu\n", local_clock() - then, jiffies);
	processors();
	sysrq_timer_list_show();
	show_state_filter(nr_threads > 300 ? TASK_UNINTERRUPTIBLE : 0);	/* Android's 1500 would push everything else out of the log */
	do_kernel_restart(NULL);
}

static void beat_now(struct timer_list *timer)
{
	char text[160];

	mod_timer(timer, jiffies + num_possible_cpus() * HZ);
	line(text, scnprintf(text, sizeof(text), "beat: free %lu available %ld swap %ld MB, runs %u waits %u, in %lu out %lu MB, faults %lu, fed %lu s ago", global_zone_page_state(NR_FREE_PAGES) >> 8,
			     si_mem_available() >> 8, get_nr_swap_pages() >> 8, nr_running(), nr_iowait(), vm_events(PGPGIN) >> 10, vm_events(PGPGOUT) >> 10, vm_events(PGMAJFAULT), feeds ? (jiffies - fed) / HZ : 0));
	if (!feeds || time_before(jiffies, fed + LATE)) {
		late = false;
		return;
	}
	if (late)
		return;
	late = true;
	pr_warn("recorder: nobody has fed the watchdog for 45 s\n");
	processors();
	show_mem();
	trigger_all_cpu_backtrace();
	show_state_filter(TASK_UNINTERRUPTIBLE);
}

static int fed_set(const char *text, const struct kernel_param *kp)
{
	fed = jiffies;
	feeds = true;
	return 0;
}
static const struct kernel_param_ops fed_ops = { .flags = KERNEL_PARAM_OPS_FL_NOARG, .set = fed_set };
module_param_cb(fed, &fed_ops, NULL, 0200);

static int ask_set(const char *text, const struct kernel_param *kp)
{
	recorder_asked();
	return 0;
}
static const struct kernel_param_ops ask_ops = { .flags = KERNEL_PARAM_OPS_FL_NOARG, .set = ask_set };
module_param_cb(ask, &ask_ops, NULL, 0200);

static int __init recorder_begin(void)
{
	struct device_node *node = on ? of_find_compatible_node(NULL, NULL, "sony,cxd90014-recorder") : NULL;
	struct record __iomem *halves[2], *r;
	struct resource res;
	u32 half, was[2];
	u64 before, took;
	int ret;

	if (!node)
		return 0;
	ret = of_address_to_resource(node, 0, &res);
	of_node_put(node);
	half = resource_size(&res) / 2;
	if (ret || half < 2 * sizeof(struct record))
		return -EINVAL;
	halves[0] = ioremap(res.start, 2 * half);
	if (!halves[0])
		return -ENOMEM;
	halves[1] = (void __iomem *)halves[0] + half;
	for (int i = 0; i < 2; i++)
		was[i] = readl(&halves[i]->magic) == MAGIC ? readl(&halves[i]->start) : 0;
	r = halves[was[0] > was[1]];
	memset_io(r, 0, half);
	log_size = half - sizeof(*r);
	writel(log_size, &r->log_size);
	writel(max(was[0], was[1]) + 1, &r->start);
	memcpy_toio(r->kernel, init_utsname()->version, min(strlen(init_utsname()->version), sizeof(r->kernel) - 1));
	writel(MAGIC, &r->magic);

	before = local_clock();
	for (u32 i = 0; i < 1000; i++)
		note(&r->events[i], i, 0, 0, 0);
	took = local_clock() - before;
	memset_io(r->events, 0, sizeof(r->events));

	WRITE_ONCE(record, r);
	if (traps)
		WRITE_ONCE(recorder_traps, r->traps);
	ret = register_trace_console(see_message, NULL) ?: register_trace_irq_handler_entry(see_irq, NULL) ?: register_trace_irq_handler_exit(see_irq_end, NULL) ?:
		register_trace_sched_switch(see_switch, NULL) ?: register_trace_mmc_request_start(see_card, NULL) ?: register_trace_mmc_request_done(see_card_end, NULL);
	pr_info("recorder: %pa, start %u, a note takes %u ns%s\n", &res.start, max(was[0], was[1]) + 1, (u32)took / 1000, ret ? ", not everything is noted" : "");
	return 0;
}
arch_initcall(recorder_begin);

/* Now all processors run. */
static int __init recorder_beats(void)
{
	int cpu;

	if (!record)
		return 0;
	for_each_online_cpu(cpu) {
		struct timer_list *timer = per_cpu_ptr(&beat, cpu);

		timer_setup(timer, beat_now, TIMER_PINNED);
		timer->expires = jiffies + (cpu + 1) * HZ;
		add_timer_on(timer, cpu);
	}
	return 0;
}
late_initcall(recorder_beats);
