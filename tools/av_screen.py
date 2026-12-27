"""Turn Sony's display start-up into a table of masked register writes for the camera.

Sony's code runs twice on this laptop: once with every register holding 0 and once with ffffffff. A bit that
ends up different was kept from the hardware, so the table keeps it too. Usage: av_screen.py ADDRESS [--no-feed]
Prints: phase address keep value   (new = old & keep | value, keep 0 means a plain write)
"""
import struct, sys
sys.path.insert(0, 'tools')
import avrun, av_layout

W = lambda *a: struct.pack('<%dI' % len(a), *a)
READERS = range(0xf3441000, 0xf3442000)  # start and busy bits live here, so they always read as idle

def capture(fill, address, feed=True, bpp32=1):
    init = avrun.Machine.__init__
    def patched(self, verbose=False, _=0):
        init(self, verbose, fill)
        if fill:
            for a in READERS:
                if a % 4 == 0: self.regs[a] = 0
    avrun.Machine.__init__ = patched
    try:
        d = av_layout.Display(); marks = [('clocks+init', len(d.io))]
        def mark(n): marks.append((n, len(d.io)))
        d.output(0x3f54c8, W(0)); d.frames(3); mark('mode0')
        d.output(0x3f54c8, W(2)); d.frames(4); mark('mode2')
        if feed: d.call(0x3f54f4, W(0, 0, 0, 0, 0)); d.call(0x3f5cc8); d.frames(4); mark('feed')
        d.output(0x3f55d4, W(1, 0)); d.call(0x3f559c, bytes(44)); d.call(0x3f5cc8); d.frames(3); mark('layer')
        image = struct.pack('<IHHHHHH', address, 640, 480, 0, 0, 640, 480) + W(bpp32, *(0,) * 9)
        for i in range(4): d.call(0x3f5654, image); d.call(0x3f5cc8); d.frames(1); mark('image%d' % i)
        d.frames(1); mark('repeat')
    finally:
        avrun.Machine.__init__ = init
    if d.fault: raise SystemExit('Sony code stopped: %s' % d.fault)
    return d, marks

def table(address, feed=True):
    (a, marks), (b, marks_b) = capture(0, address, feed), capture(0xffffffff, address, feed)
    if marks != marks_b: raise SystemExit('the two runs took different paths: %s %s' % (marks, marks_b))
    out, start = [], 0
    for name, end in marks:
        for x, y in zip(a.io[start:end], b.io[start:end]):
            _, addr, size, v0, pc = x
            if (addr, size, pc) != (y[1], y[2], y[4]): raise SystemExit('writes out of step at %x' % addr)
            if size != 4: raise SystemExit('%d byte write at %x' % (size, addr))
            v1 = y[3] & 0xffffffff; v0 &= 0xffffffff; keep = v0 ^ v1
            if keep & v0: raise SystemExit('inverted bits at %x' % addr)
            out.append((name, addr, keep, v0))
        start = end
    return out

if __name__ == '__main__':
    for name, addr, keep, value in table(int(sys.argv[1], 16), '--no-feed' not in sys.argv): print('%s %08x %08x %08x' % (name, addr, keep, value))
