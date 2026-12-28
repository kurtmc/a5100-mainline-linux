"""Write mainline/initramfs/colour.h: the register writes with which Sony's camera software makes the colour picture of live view from the raw picture. Traced offline on the snapshot in build/live/take (live_call.py).
Sony does it in two steps for each picture: the raw engine corrects the picture (writes and a DMA list), the scaler makes 640x360 of it and sends that through a link inside the chip to the unit at 0xf3040000, which writes it to memory with four smaller copies."""
import struct, sys; sys.path.insert(0, 'tools')
import avrun, live_call as L, live_owner as o
K = avrun.LINK; SCRATCH = 0x40c00000; PICTURE = 0x93022000  # the only unit here that takes full addresses. The others count from the start of the RAM
FIX, SCALERS = (0x43ef8070, 0x43ef5934), {'a': (0x43ef7698, 0x43ef5c04), 'b': (0x43ef7798, 0x43ef5c04)}  # Sony's queue and a request. The request of scaler a serves for b, its own was already done in the snapshot
START, OPEN, TABLES, STRIPS, WHOLE = 0x5e5946, 0x3e1464, 0x5e4746, 0x43ef87cc, 0x43ef87ec  # two ways to start an engine: the raw engine works in strips, a scaler takes the whole picture and is told its size
OUTPUT = K + 0x90f684; CLOCK_ON, CLOCK_OFF, UNIT = 0x5dff5e, 0x5df4cc, 17
def machine():
    m = L.machine()
    for name, at in (('lists-96', 0x96100000), ('lists-93', 0x93300000)):
        d = open('%s/%s.mem' % (L.t.OUT, name), 'rb').read(); m.uc.mem_map(at, (len(d) + 0xfffff) & ~0xfffff); m.uc.mem_write(at, d)
    return m
def call(m, f, *a):
    r, io = m.call(f, *a, limit=9000000)
    if m.fault: raise SystemExit('fault in %x: %s' % (f, m.fault))
    return r, [(a, v & 0xffffffff) for k, a, z, v, pc in io if k == 'w']
def start(queue, request, way):
    m = machine(); m.uc.mem_write(request + 336, struct.pack('<I', way))
    return call(m, START, request, o.word(queue + 0xfc))[1]
def opened(queue, request):
    """Set up a scaler as Sony's live view does. An odd mode makes 0008 read 715, which is what it was in the recording of take25."""
    w = []
    for f in (OPEN, TABLES): m = machine(); m.uc.mem_write(queue + 112, struct.pack('<I', 1)); w += call(m, f, queue, request)[1]
    return [x for x in w if x[0] >> 12 != 0xf0103]  # without the reset of its DMA channel, which this start does not use
def output():
    m = machine(); levels = [PICTURE, PICTURE + 0x96000, PICTURE + 0xbb800, PICTURE + 0xc6c00, PICTURE + 0xca800]  # as 0x23ef08 places them
    on = call(m, CLOCK_ON, UNIT)[1]; w = call(m, 0x56b9da, OUTPUT, 0)[1] + call(m, 0x56b9c8, OUTPUT)[1] + call(m, 0x56b9f4, OUTPUT, 1)[1]
    m.uc.mem_write(SCRATCH, struct.pack('<5I', 0, 360, 3, 1, 0)); m.uc.mem_write(SCRATCH + 0x100, b''.join(struct.pack('<5I', a, 0, 0, 0, 1) for a in levels))  # 360 lines from link 1
    own = struct.unpack('<I', m.uc.mem_read(OUTPUT + 4, 4))[0]; r, x = call(m, 0x188560, own, SCRATCH, K + 0x25b641, SCRATCH + 0x100)
    if r: raise SystemExit('the output unit was not set up: %d' % r)
    return on, w + x, call(m, 0x18853c, own)[1]
if __name__ == '__main__':
    on, out, off = output(); fix = start(*FIX, STRIPS); scale = {n: start(*q, WHOLE) for n, q in SCALERS.items()}; openings = {n: opened(*q) for n, q in SCALERS.items()}
    for n, base in (('a', 0xf30a0000), ('b', 0xf30b0000)):
        d = dict(scale[n])
        if d[base + 0x1220] != 0x0ee9c000 or d[base + 0x12a0] != 0x60000000 or d[base + 0x202c] != 0x2800168 or (d[base + 0xd028], d[base + 0xd02c]) != (1024, 684): raise SystemExit('scaler %s is not started as expected' % n)
    if dict(out)[0xf3040128] != PICTURE or dict(out)[0xf3040124] != 0 or dict(openings['b'])[0xf30b0008] != 0x715 or fix[-1] != (0xf0103110, 1): raise SystemExit('the writes are not as expected')
    table = lambda n, rows: 'static const unsigned int %s[][2] = {\n%s\n};\n' % (n, '\n'.join('\t' + ' '.join('{ 0x%08x, 0x%x },' % r for r in rows[i:i + 6]) for i in range(0, len(rows), 6)))
    tables = {'colour_clock_on': on, 'colour_output': out, 'colour_fix': fix, 'colour_open_a': openings['a'], 'colour_scale_a': scale['a'], 'colour_open_b': openings['b'], 'colour_scale_b': scale['b'], 'colour_clock_off': off}
    open('mainline/initramfs/colour.h', 'w').write('#pragma once\n/* Made by tools/live_colour.py: the register writes of Sony\'s camera software that turn a raw picture into a colour picture, in its order */\n' + ''.join(table(*t) for t in tables.items()))
    print('colour.h:', ', '.join('%s %d' % (n[7:], len(r)) for n, r in tables.items()), 'writes')
