"""Check mainline/initramfs/front.h on the PC (the driver includes the same file), against what Sony's camera program really did. front_test.py [RECORDING]

A small program with a pretended port plays the controller. Its register writes must be the recorded ones, in the recorded order, and the replies come from the memory of the recordings.
The frames stay in build/: they hold the camera's clock and battery data.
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

def recorded():
    """The writes of every whole cycle that carries the two quiet messages."""
    log = still_log.load(RECORDING)[0]; cycles, now = [], None
    for r in log[log['size'] == 4]:
        at, value = int(r['at']), int(r['value'])
        if not (0xf2405600 <= at < 0xf2405780 or (at >> 8 in (0xf29105, 0xf29125) and value == 0x4000) or (at, value) in ((0xf2a300b4, 0x4000), (0xf2a30034, 0x8000000), (0xf2a30038, 0x8000000))): continue
        if at == 0xf2910534:
            if now is None or now.count((0xf2910534, 0x4000)) == 2: now = []; cycles.append(now)
        if now is not None: now.append((at, value))
    return [c for c in cycles if (0xf2405700, 0x21) in c and (0xf240577c, 0x05d90000) in c and (0xf240577c, 0xad7b0000) in c]

C = r'''
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static unsigned int port[128], ready[32], answers[2][32], gate = 0x4000, clock = 0x08000000, stuck, busy, select_low, spent, kinds[2];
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
	if (!strcmp(argv[1], "writes")) { say = 1; front_cycle(&s, 1); return 0; }
	if (!strcmp(argv[1], "wheel")) { say = 1; wheel_start(); return 0; }
	IS(front_read(answers[0], &s) == 0);
	printf("%d %d %d %d %d %d\n", s.power, s.play, s.centre, s.flash, s.percent, s.source);
	/* every single wrong bit is noticed */
	for (int i = 0; i < 1024; i++) { memcpy(r, answers[0], 128); r[i / 32] ^= 1u << i % 32; IS(front_read(r, &s) == -2); }
	/* each button alone changes only its own answer. The other bits of these bytes change none */
	for (int i = 0; i < 16; i++) {
		struct front_state idle = { 0 }, now = { 0 };
		int want = i == 0 ? 1 : i == 1 ? 2 : i == 2 ? 4 : i == 9 ? 8 : 0;
		memcpy(r, answers[0], 128); r[7] ^= 1u << i; r[31] = front_sum(r) << 16;
		IS(!front_read(answers[0], &idle)); IS(!front_read(r, &now));
		IS(((now.power ^ idle.power) | (now.play ^ idle.play) << 1 | (now.centre ^ idle.centre) << 2 | (now.flash ^ idle.flash) << 3) == want);
		IS(now.percent == idle.percent && now.source == idle.source);
	}
	/* another kind of reply is no button state */
	memcpy(r, answers[0], 128); r[0] ^= 0x30; r[31] = front_sum(r) << 16; IS(front_read(r, &s) == -3);
	/* message 21 alone never brings the buttons */
	for (int i = 0; i < 5; i++) { IS(!front_transfer(front_ask, t)); if (i) IS(front_read(t, &s) == -3); }
	/* the first cycle may bring an old reply, the second one must be good */
	front_cycle(&s, 1); kinds[0] = kinds[1] = spent = 0; IS(front_cycle(&s, 1) == 0); IS(kinds[0] == 1 && kinds[1] == 1);
	printf("one cycle waits %u us\n", spent);
	/* a clock that is off is switched on before the port is read or written */
	gate = clock = 0; IS(front_cycle(&s, 1) == 0); IS(!(clock & 0x08000000));
	/* a port that never finishes, and then stays busy: an error, select high again, nothing written the next time */
	stuck = 1; IS(front_transfer(front_ask, t) == -1); IS(!select_low); clock |= 0x08000000; touched = 0; IS(front_transfer(front_ask, t) == -1); IS(!touched);
	/* wheel: starts only when it does not run, both directions, over the end of the counter, and slow turns lose nothing */
	IS(wheel_start() == 0); IS(timer[0x2c / 4] & 1); timer[5] = 77; IS(wheel_start() == 1); IS(timer[5] == 77);
	last = 65530; IS(wheel_steps(2, &last) == 2); IS(last == 2); IS(wheel_steps(65534, &last) == -1); IS(last == 65534);
	last = 0; { int sum = 0; for (int i = 1; i <= 400; i++) sum += wheel_steps(i, &last); IS(sum == 100); for (int i = 399; i >= 0; i--) sum += wheel_steps(i, &last); IS(sum == 0); }
	IS(!unclocked);
	puts("OK");
	return 0;
}
'''
os.makedirs(OUT, exist_ok=True); open(OUT + '/front_test.c', 'w').write(C)
subprocess.run(['cc', '-Wall', '-Wno-unused-function', '-Wno-unused-result', '-fsanitize=address,undefined', '-I', HERE + '/mainline/initramfs', OUT + '/front_test.c', '-o', OUT + '/front_test'], check=True)
other = bytearray(126); other[0] = 0x30; other = bytes(other) + struct.pack('<H', binascii.crc_hqx(bytes(other), 0xffff))
def run(what, frame): return subprocess.run([OUT + '/front_test', what], input=frame + other, stdout=subprocess.PIPE).stdout.decode()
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
sys.exit(bad)
