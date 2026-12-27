"""Write the scripts for the next live switch to build/live/play from Sony's traced routines (needs the snapshot of live_takeover.py and live_pull.py). Prints the hash that check_script.py must know."""
import sys
sys.path.insert(0, 'tools')
import live_call as L
from link_hash import digest
GUARD = ['poll f2a300b0 ffffffff f7ffffee 1', 'poll f2a30020 ffffffff 0107030e 1']
ACK = ['w fc080110 0 1', 'w fc01ff00 0 1']; KICK = ['w f3000010 0 8', 'w f3002000 0 10', 'w f3002000 0 10000', 'w f3002000 0 100000', 'w f3000014 0 8']
START = ['w fc088808 0 1', 'w fc088808 0 0', 'w fc088808 0 1']  # software start of a message. A message without it is left for the hardware to send.
STATE = ['r ' + a for a in ('f3000040', 'f3000044', 'f3000048', 'f3000410', 'f3002404', 'f3020284', 'f3030120', 'fc01ff00', 'fc080110', 'fc088900', 'fc088904', 'fc088908')]
POWERED = ['poll fc029004 f0 f0 1']  # all four supplies are on, as in live view
def traced(f, *args):
    m = L.machine(); r, io = m.call(f, L.OBJ[0], *[m.alloc(256) if a == '@' else a for a in args], limit=6000000)
    if m.fault: raise SystemExit(m.fault)
    out = []
    for k, a, z, v, pc in io:
        if k == 'wait': out.append('ms %d' % max(1, v // 1000))
        elif k == 'w':
            out.append('w %x 0 %x' % (a, v & 0xffffffff))
            if out[-3:] == START: out += ['poll fc088904 1 1 50', 'w fc088904 0 1', 'w fc01ff00 0 1']  # Sony waits here until the message is out, and its interrupt 136 acknowledges it
    return out
DELAY_TIMER = (0xf2403b00, 0xf2a300b4, 0xf2a30034, 0xf2a30038, 0xf2a300b8)  # PWM timer 11 and its clocks: Sony uses it only to time the waits (191488). 191488 selects divider 4, which is 1 MHz in Sony's hwtimer.c, so waits are microseconds
def restart(power):
    """Sony's own sensor start, 4a95ae then 259238: (power off 19038c, power on 18f994,) setup 19026c, live view mode 190e68. The power lines are changed bit by bit, so the other lines keep their state: two runs, from all 0 and all 1, show which bits each write touches."""
    def run(fill):
        m = L.machine(**{'xfc0290%02x' % o: fill for o in (0, 4, 8, 0x10, 0x14, 0x18, 0x20, 0x24, 0x28)}); out = []
        for f, args in ((0x19038c, ()), (0x18f994, ()), (0x19026c, (0,)), (0x190e68, (m.alloc(256), m.alloc(256), 0)))[0 if power else 2:]:
            r, io = m.call(f, L.OBJ[0], *args, limit=6000000); out += io
            if m.fault: raise SystemExit(m.fault)
        return out
    a, b, out, n = run(0), run(0xff), [], 0
    if [x[:3] for x in a] != [x[:3] for x in b]: raise SystemExit('the two runs differ')
    for i, ((k, at, z, v, pc), other) in enumerate(zip(a, b)):
        if k == 'wait': out.append('ms %d' % -(-v // 1000))
        if k != 'w' or at in DELAY_TIMER: continue
        if at >> 12 == 0xfc029:
            if a[i - 1][:2] != ('r', at): raise SystemExit('power line written without reading it at %x' % pc)
            touched = (a[i - 1][3] ^ v) | (b[i - 1][3] ^ other[3])
            if touched: out.append('w %x %x %x' % (at, 0xffffffff & ~touched, v & touched))
            continue
        if v != other[3]: raise SystemExit('%x depends on the power lines' % at)
        out.append('w %x 0 %x' % (at, v & 0xffffffff))
        if out[-3:] == START: out += ['poll fc088904 1 1 50', 'w fc088904 0 1', 'w fc01ff00 0 1']
    return out
if __name__ == '__main__':
    mode = traced(0x190e68, '@', '@', 0); frames = lambda n, body: ['block f', 'poll fc080110 1 1 60', *ACK, *body, 'end', 'run f %d' % n]
    S = {'a-ack': [*GUARD, *frames(15, []), 'say after 15 acknowledged frames', *STATE], 'b-mode': [*GUARD, 'say sensor mode as in 190e68', *mode, 'ms 60', *STATE, *frames(10, []), 'say after 10 more frames', *STATE],
         'e-setup': [*GUARD, 'say sensor setup and mode, power stays on', *restart(False), 'ms 60', *STATE], 'f-power': [*GUARD, *POWERED, 'say sensor power off, on, setup and mode', *restart(True), 'ms 60', *STATE],
         'c-restart': [*GUARD, *frames(25, KICK), 'say after 25 frames with the restart', *STATE], 'd-both': [*GUARD, *mode, *frames(25, KICK), 'say mode, then 25 frames with the restart', *STATE]}
    for n, lines in S.items(): open('build/live/play/' + n, 'w').write('\n'.join(lines) + '\n'); print(n, len(lines), 'lines, hash', digest(lines))
