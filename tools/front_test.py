"""Check mainline/initramfs/front.h on the PC (the driver includes the same file), against what Sony's camera program really did. front_test.py [RECORDING]

A small program with a pretended port plays the controller. Its register writes must be the recorded ones, in the recorded order, and the replies come from the memory of the recordings.
The frames stay in build/: they hold the camera's clock and battery data.
The messages for a flash that is up are compared with build/live/still2, what the controller says about the flash with build/live/states1. Then the driver runs in a kernel that only exists here: does the permission to charge
the flash always end, also when nobody polls the driver any more, in the middle of a photo, and when the driver is unloaded?
"""
import binascii, os, struct, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import still_log
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); OUT = HERE + '/build/live/front'; RECORDING = sys.argv[1] if len(sys.argv) > 1 else HERE + '/build/live/still1'
PROGRAM, REPLY = 0x82d90000, 0x83383038 + 0x80  # where the memory copy starts, and where Sony's program keeps reply 20 (checked below by its checksum)

def reply(name):
    memory = open('%s/build/live/%s/program.mem' % (HERE, name), 'rb').read()
    found = []
    for at in range(0x83383000 - PROGRAM, 0x83384000 - PROGRAM, 4):
        frame = memory[at:at + 128]
        if frame[0] == 0x20 and binascii.crc_hqx(frame[:126], 0xffff) == struct.unpack('<H', frame[126:])[0]: found.append(frame)
    assert found, 'no good reply in ' + name
    return found[0]

def recorded(folder=RECORDING, last=0xad7b0000):
    """The writes of every whole cycle that carries the two quiet messages. last: the word with the sum of the second one"""
    log = still_log.load(folder)[0]; cycles, now = [], None
    for r in log[log['size'] == 4]:
        at, value = int(r['at']), int(r['value'])
        if not (0xf2405600 <= at < 0xf2405780 or (at >> 8 in (0xf29105, 0xf29125) and value == 0x4000) or (at, value) in ((0xf2a300b4, 0x4000), (0xf2a30034, 0x8000000), (0xf2a30038, 0x8000000))): continue
        if at == 0xf2910534:
            if now is None or now.count((0xf2910534, 0x4000)) == 2: now = []; cycles.append(now)
        if now is not None: now.append((at, value))
    return [c for c in cycles if (0xf2405700, 0x21) in c and (0xf240577c, 0x05d90000) in c and (0xf240577c, last) in c]

C = r'''
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static unsigned int port[128], sent[32], ready[32], answers[2][32], gate = 0x4000, clock = 0x08000000, stuck, busy, select_low, spent, kinds[2];
static unsigned short timer[32]; static int say, touched, unclocked;
#define PORT_ON (gate & 0x4000 && clock & 0x08000000)
#define WHEEL_ON (gate & 0x20 && clock & 0x20000)
static unsigned int rd(unsigned int a)
{
	if (a == 0xf2a300b0) return gate;
	if (a == 0xf2a30030) return clock;
	if (a - 0xf2405600 < 0x200) { if (!PORT_ON) unclocked = 1; if (a == 0xf2405600) return busy ? 0x20000000 : 0; return port[(a - 0xf2405600) / 4]; }
	printf("reads %x\n", a); exit(1);
}
/* The controller: the reply was made ready before. After message 21 it makes 30 ready, after 31 it makes 20 ready. */
static void wr(unsigned int a, unsigned int v)
{
	touched++;
	if (say) printf("%x %x\n", a, v);
	if (a == 0xf2a300b4) gate |= v;
	if (a == 0xf2a30034) clock |= v;
	if (a == 0xf2a30038) clock &= ~v;
	if (a - 0xf2405600 < 0x200 && !PORT_ON) unclocked = 1;
	if (a == 0xf2910548) select_low = 1;
	if (a == 0xf2910544) select_low = 0;
	if (a - 0xf2405700 < 0x80) port[(a - 0xf2405600) / 4] = v;
	if (a == 0xf2405600 && v & 0x20000000) {
		unsigned int kind = port[64] & 255;
		if (!select_low) { printf("starts without select\n"); exit(1); }
		if (stuck) { busy = 1; return; }
		if (kind != 0x21 && kind != 0x31) { printf("sends kind %x\n", kind); exit(1); }
		kinds[kind == 0x31]++;
		memcpy(sent, port + 64, 128);
		memcpy(port + 64, ready, 128);
		memcpy(ready, answers[kind == 0x21], 128);
	}
}
static unsigned short rd16(unsigned int a) { if (!WHEEL_ON) unclocked = 1; return timer[(a - 0xf2404000) / 4]; }
static void wr16(unsigned int a, unsigned short v) { if (!WHEEL_ON) unclocked = 1; timer[(a - 0xf2404000) / 4] = v; if (say) printf("%x %x\n", a, v); }
static void front_wait(unsigned int us) { spent += us; }
#include "front.h"
#define IS(what) do { if (!(what)) { printf("FAILED line %d: %s\n", __LINE__, #what); return 1; } } while (0)
int main(int argc, char **argv)
{
	struct front_state s; unsigned int r[32], t[32]; unsigned short last;
	fread(answers, 4, 64, stdin); memcpy(ready, answers[1], 128);
	if (!strcmp(argv[1], "writes")) { say = 1; front_cycle(&s, 1, argc > 2 ? atoi(argv[2]) : 0); return 0; }
	if (!strcmp(argv[1], "flash")) {	/* frames of the controller, one after the other: what does it say? */
		while (fread(r, 4, 32, stdin) == 32) { front_read_flash(r, &s); printf("%u %u %u %08x %08x\n", s.charger, s.ready, s.wrong, s.blocks, s.photo); }
		return 0;
	}
	if (!strcmp(argv[1], "wheel")) { say = 1; wheel_start(); return 0; }
	IS(front_read(answers[0], &s) == 0);
	printf("%d %d %d %d %d %d\n", s.power, s.play, s.menu, s.flash, s.percent, s.source);
	/* every single wrong bit is noticed */
	for (int i = 0; i < 1024; i++) { memcpy(r, answers[0], 128); r[i / 32] ^= 1u << i % 32; IS(front_read(r, &s) == -2); }
	/* each button alone changes only its own answer. The other bits of these bytes change none */
	for (int i = 0; i < 16; i++) {
		struct front_state idle = { 0 }, now = { 0 };
		int want = i == 0 ? 1 : i == 1 ? 2 : i == 2 ? 4 : i == 9 ? 8 : 0;
		memcpy(r, answers[0], 128); r[7] ^= 1u << i; r[31] = front_sum(r) << 16;
		IS(!front_read(answers[0], &idle)); IS(!front_read(r, &now));
		IS(((now.power ^ idle.power) | (now.play ^ idle.play) << 1 | (now.menu ^ idle.menu) << 2 | (now.flash ^ idle.flash) << 3) == want);
		IS(now.percent == idle.percent && now.source == idle.source);
	}
	/* another kind of reply is no button state */
	memcpy(r, answers[0], 128); r[0] ^= 0x30; r[31] = front_sum(r) << 16; IS(front_read(r, &s) == -3);
	/* message 21 alone never brings the buttons */
	for (int i = 0; i < 5; i++) { IS(!front_transfer(front_ask, t)); if (i) IS(front_read(t, &s) == -3); }
	/* the first cycle may bring an old reply, the second one must be good */
	front_cycle(&s, 1, 0); kinds[0] = kinds[1] = spent = 0; IS(front_cycle(&s, 1, 0) == 0); IS(kinds[0] == 1 && kinds[1] == 1);
	printf("one cycle waits %u us\n", spent);
	/* a clock that is off is switched on before the port is read or written */
	gate = clock = 0; IS(front_cycle(&s, 1, 0) == 0); IS(!(clock & 0x08000000));
	/* a port that never finishes, and then stays busy: an error, select high again, nothing written the next time */
	stuck = 1; IS(front_transfer(front_ask, t) == -1); IS(!select_low); clock |= 0x08000000; touched = 0; IS(front_transfer(front_ask, t) == -1); IS(!touched);
	/* wheel: starts only when it does not run, both directions, over the end of the counter, and slow turns lose nothing */
	IS(wheel_start() == 0); IS(timer[0x2c / 4] & 1); timer[5] = 77; IS(wheel_start() == 1); IS(timer[5] == 77);
	last = 65530; IS(wheel_steps(2, &last) == 2); IS(last == 2); IS(wheel_steps(65534, &last) == -1); IS(last == 65534);
	last = 0; { int sum = 0; for (int i = 1; i <= 400; i++) sum += wheel_steps(i, &last); IS(sum == 100); for (int i = 399; i >= 0; i--) sum += wheel_steps(i, &last); IS(sum == 0); }
	/* the four messages 31 that exist have the right sum, and only the one with FLASH_CHARGE allows it. A lens without power never comes with anything for the flash */
	for (int lens = 0; lens < 2; lens++) for (unsigned int flash = 0; flash < 3; flash++) {
		stuck = 1; busy = 0; clock |= 0x08000000; memset(port, 0, sizeof(port)); { unsigned int keep[32]; for (int i = 0; i < 32; i++) keep[i] = front_ask[i]; IS(front_sum(keep) == keep[31] >> 16); }
		stuck = 0; front_cycle(&s, lens, flash); IS(front_sum(sent) == sent[31] >> 16);
		IS(!!(sent[12] & 4) == (lens && flash == FLASH_CHARGE)); IS(!!(sent[8] & 0x8000) == (lens && flash)); IS(!!(sent[12] & 0x100) == lens);
	}
	/* the permission to charge */
	{
		struct front_flash f = { 0 }; struct front_state up = { .flash = 1, .lens = 1 }, down = { .lens = 1 }, wrong = { .flash = 1, .lens = 1, .wrong = 1 }, cold = { .flash = 1 }; unsigned int on, most = 0;
		IS(front_flash_next(&f, &up, 1, 0) == FLASH_REST);	/* nobody asked */
		front_flash_want(&f, FLASH_UP, 0); IS(front_flash_next(&f, &up, 1, 0) == FLASH_UP); IS(front_flash_next(&f, &down, 1, 0) == FLASH_REST); IS(front_flash_next(&f, &up, 0, 0) == FLASH_REST); IS(front_flash_next(&f, &cold, 1, 0) == FLASH_REST);
		for (unsigned int begin = 0; begin < 2; begin++) {	/* also when the clock starts again at 0 meanwhile */
			unsigned int from = begin ? 0u - 2000 : 7000;
			f = (struct front_flash){ 0 }; IS(!front_flash_want(&f, FLASH_CHARGE, from)); on = 0;
			for (unsigned int ms = 0; ms < 20000; ms += 20) {
				unsigned int is = front_flash_next(&f, &up, 1, from + ms);
				if (is == FLASH_CHARGE) { IS(on == ms); on = ms + 20; }
				else { int asked = front_flash_want(&f, FLASH_CHARGE, from + ms); IS(asked == -1 && ms < 5000 + 1000 + 20); if (ms >= 5500) break; }
				front_flash_want(&f, FLASH_CHARGE, from + ms + 10);	/* asking again does not make it longer */
			}
			IS(on == FRONT_CHARGE_MOST); most = on;
			IS(!front_flash_want(&f, FLASH_CHARGE, from + 6000));	/* after the pause */
		}
		f = (struct front_flash){ 0 }; front_flash_want(&f, FLASH_CHARGE, 0); IS(front_flash_next(&f, &down, 1, 20) == FLASH_REST); IS(front_flash_next(&f, &up, 1, 40) == FLASH_UP);	/* it does not come back by itself */
		front_flash_want(&f, FLASH_CHARGE, 50); IS(front_flash_next(&f, &wrong, 1, 60) == FLASH_UP); IS(front_flash_next(&f, &up, 1, 80) == FLASH_UP);
		front_flash_want(&f, FLASH_CHARGE, 90); IS(front_flash_next(&f, &up, 0, 100) == FLASH_REST); IS(front_flash_next(&f, &up, 1, 120) == FLASH_UP);
		printf("charges for %u ms at most\n", most);
	}
	IS(!unclocked);
	puts("OK");
	return 0;
}
'''
# The driver on top of a kernel that only exists here. The controller remembers whether the last message 31 allowed to charge.
KERNEL = r'''
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint32_t u32; typedef uint16_t u16; typedef long ssize_t; typedef int spinlock_t;
#define __iomem
#define module_param(...)
#define MODULE_PARM_DESC(...)
#define HZ 100
#define GFP_KERNEL 0
#define EIO 5
#define ENXIO 6
#define ENOMEM 12
#define EBUSY 16
#define EINVAL 22
#define ENODATA 61
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define min(a, b) ((a) < (unsigned int)(b) ? (a) : (unsigned int)(b))
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
static unsigned long jiffies = 1000;
#define time_after(a, b) ((long)((b) - (a)) < 0)
#define time_before(a, b) time_after(b, a)
#define msecs_to_jiffies(m) ((unsigned long)(m) / 10)
#define jiffies_to_msecs(j) ((unsigned int)((j) * 10))
struct mutex { int held; };
static int mutex_take(struct mutex *m) { if (m->held) { printf("FAILED: takes the lock twice\n"); exit(1); } m->held = 1; return 1; }
static void mutex_give(struct mutex **m) { if (*m) (*m)->held = 0; }
#define guard(k) __attribute__((cleanup(mutex_give))) struct mutex *guard_ = 0; guard_ = TAKE
#define TAKE(m) (mutex_take(m), (m))
#define scoped_guard(k, m) for (struct mutex *g_ __attribute__((cleanup(mutex_give))) = (mutex_take(m), (m)), *once_ = g_; once_; once_ = 0)
struct work_struct { int x; };
struct delayed_work { struct work_struct work; unsigned long at; int waits; void (*run)(struct work_struct *); };
static int system_wq;
static void mod_delayed_work(int q, struct delayed_work *w, unsigned long after) { w->at = jiffies + after; w->waits = 1; }
struct device { void *data; }; struct platform_device { struct device dev; }; struct input_dev { const char *name; struct { int bustype; } id; int (*open)(struct input_dev *); void *data; };
struct device_attribute { ssize_t (*show)(struct device *, struct device_attribute *, char *); ssize_t (*store)(struct device *, struct device_attribute *, const char *, size_t); int attr; };
#define DEVICE_ATTR_RW(n) struct device_attribute dev_attr_##n = { n##_show, n##_store }
struct attribute; struct resource { u32 start; };
#define sysfs_emit(b, ...) sprintf(b, __VA_ARGS__)
static int kstrtobool(const char *s, bool *o) { *o = *s == '1'; return *s != '0' && *s != '1'; }
static int kstrtouint(const char *s, int base, unsigned int *o) { char *e; *o = strtoul(s, &e, base); return e == s || (*e && *e != '\n') ? -EINVAL : 0; }
static void *dev_get_drvdata(struct device *d) { return d->data; }
static void *platform_get_drvdata(struct platform_device *p) { return p->dev.data; }
static void *input_get_drvdata(struct input_dev *i) { return i->data; }
#define dev_err(d, ...) do { } while (0)
enum { KEY_POWER, KEY_PLAY, KEY_MENU, KEY_PROG1, REL_DIAL, REL_WHEEL };
static void input_report_key(struct input_dev *i, int k, int v) { } static void input_report_rel(struct input_dev *i, int k, int v) { } static void input_sync(struct input_dev *i) { }
static void fsleep(unsigned long us) { }
static u32 readl(void *a), readw(void *a); static void writel(u32 v, void *a), writew(u32 v, void *a);
'''
PLAY = r'''
static unsigned int regs[5][128], answer[32], next[32], flash_up = 1, says_wrong, silent, allowed, cycles, spoiled, told_up, rises, lens = 1; static unsigned long allowed_at, longest;
static void entry(unsigned int *f, unsigned int at, unsigned int number, unsigned int size) { f[at / 4] = number | size << 8; }
static void make(unsigned int *f, int kind)
{
	memset(f, 0, 128); f[0] = kind | 96 << 16;
	if (kind == 0x20) f[7] = 1 | (flash_up ? 0 : 0x200);
	else { entry(f, 4, 0, 4); entry(f, 12, 1, 4); entry(f, 20, 2, 4); entry(f, 28, 3, 4); entry(f, 36, 0xa, 32); entry(f, 72, 0xb, 16); entry(f, 92, 0x10, 4); f[6] = says_wrong ? 0x4a : 0x0a; f[8] = lens ? 0x03000000 : 0x02000000; f[22] = allowed ? 2 : 0; }
	f[31] = front_sum(f) << 16 ^ (spoiled ? 0x10000 : 0);
}
static u32 readl(void *a) { return *(u32 *)a; } static u32 readw(void *a) { return 0; } static void writew(u32 v, void *a) { }
static void writel(u32 v, void *a)
{
	*(u32 *)a = v;
	if (a != (void *)regs[0] || !(v & 0x20000000)) return;
	unsigned int *data = regs[0] + 64;
	regs[0][0] = 0;
	if (silent) { regs[0][0] = 0x20000000; return; }
	if ((data[0] & 255) == 0x31) { int now = !!(data[12] & 4); if (now && !allowed) allowed_at = jiffies; if (!now && allowed && jiffies - allowed_at > longest) longest = jiffies - allowed_at; allowed = now; cycles++; now = !!(data[8] & 0x8000); rises += now && !told_up; told_up = now; }
	int kind = (data[0] & 255) == 0x21 ? 0x30 : 0x20;
	memcpy(data, next, 128); make(next, kind);
}
#define IS(what) do { if (!(what)) { printf("FAILED line %d: %s\n", __LINE__, #what); return 1; } } while (0)
static struct front it; static struct device dev = { &it }; static struct input_dev input = { .data = &it }, wheel; static char text[200];
static int put(struct device_attribute *a, const char *s) { return a->store(&dev, a, s, strlen(s)); }
/* Time goes by. polls: somebody reads the buttons. looks: somebody reads "flash" */
static void run(unsigned int ms, int polls, int looks)
{
	for (unsigned int i = 0; i < ms; i += 10, jiffies++) {
		if (it.alone.waits && !time_before(jiffies, it.alone.at)) { it.alone.waits = 0; front_alone(&it.alone.work); }
		if (i % 20) continue;
		if (polls) front_poll(&input);
		if (looks) dev_attr_flash.show(&dev, &dev_attr_flash, text);
	}
}
static void fresh(void) { memset(&it, 0, sizeof(it)); it.wheel = &wheel; memset(regs, 0, sizeof(regs)); regs[4][0xb0 / 4] = regs[4][0x30 / 4] = 0x08004020; allowed = flash_up = 1; allowed = says_wrong = silent = spoiled = told_up = rises = first_up = 0; lens = 1; longest = 0; make(next, 0x20); }
int main(void)
{
	static const unsigned int start[] = { 0xf2405600, 0xf2404000, 0xf2910500, 0xf2912500, 0xf2a30000 };
	struct platform_device pdev = { dev };
	for (int i = 0; i < 5; i++) { blocks[i].start = start[i]; blocks[i].regs = regs[i]; }
	/* without a wish nothing is new, whatever the flash does */
	fresh(); run(1000, 1, 0); IS(cycles == 50); IS(it.sends == 0 && !allowed); flash_up = 0; run(100, 1, 1); IS(it.sends == 0); IS(put(&dev_attr_flash, "2") == -ENXIO); IS(put(&dev_attr_flash, "3") == -EINVAL); IS(put(&dev_attr_flash, "x") == -EINVAL);
	/* somebody polls all the time and forgets the permission: 5 s */
	fresh(); run(100, 1, 1); IS(put(&dev_attr_flash, "2") == 1); run(4900, 1, 1); IS(allowed); run(200, 1, 1); IS(!allowed && longest <= 501); IS(put(&dev_attr_flash, "2") == -EBUSY); run(1000, 1, 1); IS(put(&dev_attr_flash, "2") == 1);
	run(100, 1, 1); IS(allowed); IS(put(&dev_attr_flash, "1") == 1); run(40, 1, 1); IS(!allowed && it.sends == 1); IS(put(&dev_attr_flash, "0") == 1); run(40, 1, 1); IS(it.sends == 0);
	/* only the camera program looks, and it dies */
	fresh(); run(100, 0, 1); IS(put(&dev_attr_flash, "2") == 1); run(1000, 0, 1); IS(allowed && it.sends == 2); longest = 0; run(200, 0, 0); IS(!allowed); { unsigned int n = cycles; run(60000, 0, 0); IS(cycles == n); }
	/* the flash is pushed down, and up again */
	fresh(); run(100, 1, 1); put(&dev_attr_flash, "2"); run(500, 1, 1); IS(allowed); flash_up = 0; run(80, 1, 1); IS(!allowed && it.sends == 0); flash_up = 1; run(500, 1, 1); IS(!allowed && it.sends == 1);
	/* an error of the controller, and a spoiled answer */
	fresh(); run(100, 1, 1); put(&dev_attr_flash, "2"); run(500, 1, 1); says_wrong = 1; run(100, 1, 1); IS(!allowed); IS(put(&dev_attr_flash, "2") == -ENXIO); says_wrong = 0;
	fresh(); run(100, 1, 1); put(&dev_attr_flash, "2"); run(500, 1, 1); spoiled = 1; run(40, 1, 1); spoiled = 0; run(100, 1, 1); IS(!allowed);
	/* a photo that never says that it is over: the permission of its own messages ends with the driver's patience, whether anybody polls or not */
	for (int polls = 0; polls < 2; polls++) {
		fresh(); run(100, 1, 1); put(&dev_attr_flash, "2"); run(500, 1, 1); IS(put(&dev_attr_hold, "1") == 1); { unsigned int n = cycles; run(39000, polls, polls); IS(cycles == n && allowed); } run(1300, polls, 0); IS(!allowed);
		fresh(); run(100, 1, 1); put(&dev_attr_flash, "1"); run(100, 1, 1); put(&dev_attr_hold, "1"); allowed = 1; run(41000, polls, 0); IS(!allowed);
	}
	/* a photo that is over */
	fresh(); run(100, 1, 1); put(&dev_attr_flash, "2"); run(500, 1, 1); put(&dev_attr_hold, "1"); run(700, 1, 1); put(&dev_attr_hold, "0"); run(40, 1, 1); IS(!allowed && !told_up && it.sends == 0); IS(put(&dev_attr_flash, "2") == 1); run(40, 1, 1); IS(allowed && told_up);
	/* the message for a flash that is up: never without a wish, and never without power for the lens */
	fresh(); run(5000, 1, 1); put(&dev_attr_hold, "1"); run(500, 1, 1); put(&dev_attr_hold, "0"); run(500, 1, 1); IS(!told_up && !rises);
	fresh(); lens = 0; put(&dev_attr_flash, "1"); run(1000, 1, 1); IS(!rises && it.sends == 0); lens = 1; run(100, 1, 1); IS(told_up && rises == 1 && it.sends == 1); lens = 0; run(100, 1, 1); IS(!told_up);
	/* first_up: the controller was told by Sony's software that the flash is up. It never hears anything else, and nothing of the kind if the flash is down or the first answer is no answer */
	fresh(); first_up = 1; told_up = 1; next[0] = 0; make(next, 0x20); run(3000, 1, 1); IS(told_up && !rises && it.sends == 1 && !allowed); IS(put(&dev_attr_flash, "0") == 1); run(100, 1, 1); IS(!told_up); run(1000, 1, 1); IS(!rises);
	fresh(); first_up = 1; flash_up = 0; make(next, 0x20); run(100, 1, 1); IS(!rises && !told_up); flash_up = 1; run(1000, 1, 1); IS(!rises && !told_up);
	fresh(); first_up = 1; make(next, 0x30); run(1000, 1, 1); IS(!rises && !told_up);
	fresh(); told_up = 1; make(next, 0x20); run(100, 1, 1); IS(!told_up && !rises);
	/* the camera program dies while others still read the buttons */
	for (int want = '1'; want < '3'; want++) { char what[2] = { want }; fresh(); run(100, 1, 1); IS(put(&dev_attr_flash, what) == 1); run(400, 1, 1); IS(told_up); run(480, 1, 0); IS(told_up); run(100, 1, 0); IS(!told_up && !allowed); run(1000, 1, 1); IS(!told_up && it.sends == 0); }
	/* the driver is unloaded, also in the middle of a photo */
	for (int held = 0; held < 2; held++) { fresh(); run(100, 1, 1); put(&dev_attr_flash, "2"); run(500, 1, 1); if (held) put(&dev_attr_hold, "1"); IS(allowed); front_remove(&pdev); IS(!allowed); }
	/* the port does not answer any more: no message gets through, and none that allows it follows when it answers again */
	fresh(); run(100, 1, 1); put(&dev_attr_flash, "2"); run(500, 1, 1); silent = 1; run(200, 1, 1); silent = 0; regs[0][0] = 0; run(100, 1, 1); IS(!allowed);
	puts("OK");
	return 0;
}
'''
driver = open(HERE + '/mainline/drivers/front-cxd90014.c').read()
driver = ''.join(l for l in driver.splitlines(True) if not l.startswith('#include <linux')); start, end = driver.index('static struct attribute *front_attrs'), driver.index('/* The controller must not keep the permission')
driver = driver[:start] + driver[end:driver.index('static const struct of_device_id')]  # without the battery and the start
os.makedirs(OUT, exist_ok=True); open(OUT + '/front_test.c', 'w').write(C)
subprocess.run(['cc', '-Wall', '-Wno-unused-function', '-Wno-unused-result', '-fsanitize=address,undefined', '-I', HERE + '/mainline/initramfs', OUT + '/front_test.c', '-o', OUT + '/front_test'], check=True)
open(OUT + '/driver_test.c', 'w').write(KERNEL + driver + PLAY)
subprocess.run(['cc', '-Wall', '-Wno-unused-function', '-Wno-unused-variable', '-fsanitize=address,undefined', '-I', HERE + '/mainline/initramfs', OUT + '/driver_test.c', '-o', OUT + '/driver_test'], check=True)
other = bytearray(126); other[0] = 0x30; other = bytes(other) + struct.pack('<H', binascii.crc_hqx(bytes(other), 0xffff))
def run(what, frame): return subprocess.run([OUT + '/front_test', *what.split()], input=frame + other, stdout=subprocess.PIPE).stdout.decode()
bad = 0
def check(name, good, more=''):
    global bad; bad += not good; print('%-6s %s %s' % ('ok' if good else 'FAILED', name, more))

real = {name: reply(name) for name in ('take', 'still1')}
# The set-up writes the length of the transfer before into 08 and 0c. After a message of another length Sony writes that one, so those cycles are compared without the first pair.
def common(cycle): return [(a, 0 if i in (12, 13) else v) for i, (a, v) in enumerate(cycle)]
want = recorded(); got = [tuple(int(x, 16) for x in line.split()) for line in run('writes', real['still1']).splitlines()]
same = sum(common(c) == common(got) for c in want); exact = sum(c == got for c in want)
check('a cycle writes what Sony wrote', want and same == len(want), '%d of %d recorded cycles, %d of them with the same length before, %d writes' % (same, len(want), exact, len(got)))
if same != len(want): print(next(((i, [hex(x) for x in a], [hex(x) for x in b]) for c in want if c != got for i, (a, b) in enumerate(zip(c, got)) if a != b), 'other length'))
wheel = run('wheel', real['still1']).split('\n')
check('the wheel starts like in 4de75e', wheel[:-1] == ['f2a300b4 20', 'f2a30034 20000'] + ['f24040%02x %x' % x for x in ((0, 0), (4, 4), (8, 0), (0x18, 0xffff), (0x1c, 0xffff), (0x28, 0x3f), (0xc, 0), (0x28, 0x3f), (0x14, 0), (0x2c, 1))])
for name, percent in (('take', 96), ('still1', 36)):
    out = run('all', real[name]).splitlines()
    check('reply of ' + name, out[0] == '0 0 0 0 %d 1' % percent and out[-1] == 'OK', ' | '.join(out))
for what, flash, last in (('the flash is up', 1, 0xf6710000), ('it may charge', 2, 0xa4530000)):
    want = recorded(HERE + '/build/live/still2', last); got = [tuple(int(x, 16) for x in line.split()) for line in run('writes %d' % flash, real['still1']).splitlines()]; same = sum(common(c) == common(got) for c in want)
    check(what + ': writes what Sony wrote', want and same == len(want), '%d of %d recorded cycles' % (same, len(want)))
import live_states as st
frames = []; a = st.FRAMES['CA 30'] - st.WATCHED
for _, page, _ in st.pages(open(HERE + '/build/live/states1/states.log', 'rb').read()):
    f = page[a:a + 128]
    if f[0] == 0x30 and binascii.crc_hqx(f[:126], 0xffff) == struct.unpack('<H', f[126:])[0] and (not frames or frames[-1] != f): frames.append(f)
say = [tuple(l.split()) for l in subprocess.run([OUT + '/front_test', 'flash'], input=other * 2 + b''.join(frames), stdout=subprocess.PIPE).stdout.decode().splitlines()]; want = []
for e in map(st.entries, frames): want.append((str({1: 1, 2: 2, 0: 0}.get(e[0x0b][12] & 3, 3)), '01'[not e[2][0] & 0x42], '01'[bool(e[2][0] & 0x40)], e[2][::-1].hex(), e[0x10][::-1].hex()))
states = [s[0] for i, s in enumerate(say) if not i or say[i - 1][0] != s[0]]
check('the controller about the flash, as it was recorded', len(frames) > 20 and say == want, '%d different answers, charger: %s' % (len(frames), ' '.join(states)))
check('and an answer without these parts says nothing', subprocess.run([OUT + '/front_test', 'flash'], input=other * 3 + real['still1'] + frames[0][:127] + b'x', stdout=subprocess.PIPE).stdout.decode() == '3 0 0 ffffffff ffffffff\n' * 3)
out = subprocess.run([OUT + '/driver_test'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT).stdout.decode().splitlines()
check('the driver: the permission to charge always ends, and nobody hears about the flash without a wish', out[-1:] == ['OK'], ' | '.join(out[:3]))
sys.exit(bad)
