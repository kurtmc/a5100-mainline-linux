"""Run the camera program's interrupt handlers on this computer with memory recorded during live view (build/live, from tools/live_snap.py).
Prints how often each interrupt fired and the hardware registers its handler touches, with every register reading 0 and then all ones.
live_irqs.py [INTERRUPT..]   (default: those that fire only while live view runs)"""
import collections, re, struct, sys
sys.path.insert(0, 'tools')
import avrun, real_frame
BASE = 0x80000000; AREAS = {'program': 0x82d90000, 'work': 0x8e680000}; TABLE = 0x83fac20c  # any entry of the handler table: number, argument, handler, kind
def live_memory():
    ram = bytearray(real_frame.RAM)
    for name, start in AREAS.items():
        index = open('build/live/%s.0' % name, 'rb').read(); data = open('build/live/' + name, 'rb').read()
        for n, (at,) in enumerate(struct.iter_unpack('<I', index)): ram[start + at - BASE:start + at - BASE + 4096] = data[n * 4096:n * 4096 + 4096]
    return bytes(ram)
def rates(first, second, seconds):
    def read(f): return {int(m[1]): sum(map(int, m[2].split())) for l in open('build/live/' + f) if (m := re.match(r'\s*(\d+):((?:\s+\d+){4})', l))}
    a, b = read(first), read(second); return {n: (b[n] - a.get(n, 0)) / seconds for n in b}
def handlers(ram):
    at = lambda p: struct.unpack_from('<4I', ram, p - BASE); p, out = TABLE, {}
    while 0 < at(p - 16)[0] < at(p)[0]: p -= 16
    while 0 < at(p)[0] < 256: n, arg, f, kind = at(p); out[n] = ((f & ~1) - avrun.LINK, arg, kind); p += 16
    return out
def run(f, arg, fill):
    m = real_frame.Real(); m.fill = fill; m.regs.clear(); r, io = m.call(f, arg, limit=3000000)
    return io, m
if __name__ == '__main__':
    real_frame.RAM = live_memory(); table = handlers(real_frame.RAM); usb, live = rates('irq.0', 'irq.1', 4.5), rates('irq-before', 'irq-after', 7)
    want = [int(x) for x in sys.argv[1:]] or [n for n in table if live.get(n) and not usb.get(n)]
    for n in want:
        f, arg, kind = table[n]; print('== %d  %.0f/s live, handler %06x' % (n, live.get(n, 0), f))
        for fill in (0, 0xffffffff):
            io, m = run(f, arg, fill); print('  reads %8x: %s | os %s %s' % (fill, ' '.join('%s%x%s' % (k, a, '=%x' % v if k == 'w' else '') for k, a, s, v, pc in io[:40]), dict(m.calls), 'FAULT ' + m.fault if m.fault else ''))
            for q, body, _ in m.messages[:4]: print('    message to %x: %s' % (q, body[:24].hex(' ', 4)))
