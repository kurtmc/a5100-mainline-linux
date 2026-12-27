"""Write the scripts for the next live switch to build/live/play from Sony's traced routines (needs the snapshot of live_takeover.py and live_pull.py). Prints the hash that check_script.py must know."""
import hashlib, sys
sys.path.insert(0, 'tools')
import live_call as L, avrun
GUARD = ['poll f2a300b0 ffffffff f7ffffee 1', 'poll f2a30020 ffffffff 0107030e 1']
ACK = ['w fc080110 0 1', 'w fc01ff00 0 1']; KICK = ['w f3000010 0 8', 'w f3002000 0 10', 'w f3002000 0 10000', 'w f3002000 0 100000', 'w f3000014 0 8']
START = ['w fc088808 0 1', 'w fc088808 0 0', 'w fc088808 0 1']  # software start of a message. A message without it is left for the hardware to send.
STATE = ['r ' + a for a in ('f3000040', 'f3000044', 'f3000048', 'f3000410', 'f3002404', 'f3020284', 'f3030120', 'fc01ff00', 'fc080110')]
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
def digest(lines): return hashlib.sha256(' '.join('%x=%x' % (int(f[1], 16), int(f[3], 16)) for f in map(str.split, lines) if f and f[0] == 'w' and int(f[1], 16) >> 12 in (0xfc088, 0xfc0a3, 0xf3122)).encode()).hexdigest()[:16]
if __name__ == '__main__':
    mode = traced(0x190e68, '@', '@', 0); frames = lambda n, body: ['block f', 'poll fc080110 1 1 60', *ACK, *body, 'end', 'run f %d' % n]
    S = {'a-ack': [*GUARD, *frames(15, []), 'say after 15 acknowledged frames', *STATE], 'b-mode': [*GUARD, 'say sensor mode as in 190e68', *mode, 'ms 60', *STATE, *frames(10, []), 'say after 10 more frames', *STATE],
         'c-restart': [*GUARD, *frames(25, KICK), 'say after 25 frames with the restart', *STATE], 'd-both': [*GUARD, *mode, *frames(25, KICK), 'say mode, then 25 frames with the restart', *STATE]}
    for n, lines in S.items(): open('build/live/play/' + n, 'w').write('\n'.join(lines) + '\n'); print(n, len(lines), 'lines, hash', digest(lines))
