"""Disassemble Sony's boot loader copy. ldis.py FILE START LENGTH (hex) | ldis.py FILE find TEXT. Thumb-2; literals, strings and call targets shown. Its base address is worked out from the string pointers."""
import re, struct, subprocess, sys
from collections import Counter
f = sys.argv[1]; d = open(f, 'rb').read()
strs = {m.start() for m in re.finditer(rb'(?<=\0)[\x20-\x7e\n]{6,}\0', d)}
def text(o):
    if 0 < o < len(d):
        t = d[o:o + 90].split(b'\0')[0]
        if len(t) > 3 and all(31 < c < 127 or c in (10, 13) for c in t): return t.decode()
words = [struct.unpack_from('<I', d, i)[0] for i in range(0, len(d) - 3, 4)]
low = Counter()
S = sorted(strs)
for w in set(words):
    if 0x80000000 <= w < 0xd0000000 and not w & 3:
        for s in S[:400:7]:
            if not s & 3: low[w - s] += 1
base = low.most_common(1)[0][0] if low else 0
def dis(a, n):
    out = subprocess.run(['arm-none-eabi-objdump', '-D', '-b', 'binary', '-marm', '-Mforce-thumb', '--start-address=%#x' % a, '--stop-address=%#x' % (a + n), f], capture_output=True, text=True).stdout
    regs = {}
    for l in out.splitlines():
        m = re.match(r'\s*([0-9a-f]+):\t[0-9a-f ]+\t(.*)', l)
        if not m: continue
        at, ins = int(m[1], 16), m[2].replace('\t', ' ')
        k = re.search(r'^ldr(?:\.w)? (\w+), \[pc, #-?\d+\].*[@;] \(?(?:0x)?([0-9a-f]+)', ins)
        if k:
            o = int(k[2], 16)
            if o + 4 <= len(d):
                v = struct.unpack_from('<I', d, o)[0]; regs[k[1]] = v; t = text(v - base) or text(v); ins = 'ldr %s, =%x %s' % (k[1], v, repr(t) if t else '')
        k = re.search(r'\(adr \w+, 0x([0-9a-f]+)\)', ins)
        if k:
            o = int(k[1], 16); t = text(o); ins = re.sub(r'add (\w+),.*', r'adr \1', ins) + ' =%x %s' % (o, repr(t) if t else '[%s]' % d[o:o + 8].hex())
        k = re.match(r'add (\w+), pc$', ins)
        if k and k[1] in regs:
            v = (regs[k[1]] + at + 4) & 0xffffffff; t = text(v); ins += '  ; -> %x %s' % (v, repr(t) if t else '')
        print('%x: %s' % (at, ins[:110]))
if __name__ == '__main__':
    print('base', hex(base), low.most_common(3), file=sys.stderr)
    if sys.argv[2] == 'find':
        o = d.find(sys.argv[3].encode()); p = struct.pack('<I', o + base)
        print('%x' % o, 'pointers:', ['%x' % (i * 4) for i, w in enumerate(words) if w == o + base])
    else: dis(int(sys.argv[2], 16), int(sys.argv[3], 16))
