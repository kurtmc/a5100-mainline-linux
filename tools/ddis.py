"""Disassemble the power chip's own firmware (darwin_core.bin, Cortex-M, loaded at 0 or as given). ddis.py START LENGTH (hex) | ddis.py strings | ddis.py refs VALUE | ddis.py callers ADDR"""
import re, struct, subprocess, sys
F = 'vendor/sony-fw/out/firmware.tar_unpacked/0640_darwin/darwin_core.bin'; BASE = 0  # file offsets; the image is linked at 0x4200, the 16.5 KB below it is the chip's own boot part, not in the update
d = open(F, 'rb').read()
def text(v):
    if 0 < v < len(d):
        t = d[v:v + 80].split(b'\0')[0]
        if len(t) > 3 and all(31 < c < 127 or c in (10, 13) for c in t): return t.decode().strip()
def dis(a, n):
    out = subprocess.run(['arm-none-eabi-objdump', '-D', '-b', 'binary', '-marm', '-Mforce-thumb', '--start-address=%#x' % a, '--stop-address=%#x' % (a + n), F], capture_output=True, text=True).stdout
    for l in out.splitlines():
        m = re.match(r'\s*([0-9a-f]+):\t[0-9a-f ]+\t(.*)', l)
        if not m: continue
        ins = m[2].replace('\t', ' '); k = re.search(r'^(ldr(?:\.w)?|adr|add) (\w+), (?:\[pc|pc).*[@;(] ?\(?(?:adr r\d, )?(?:0x)?([0-9a-f]+)\)?$', ins)
        if k:
            o = int(k[3], 16)
            if k[1].startswith('ldr') and o + 4 <= len(d): v = struct.unpack_from('<I', d, o)[0]; t = text(v); ins = 'ldr %s, =%x %s' % (k[2], v, repr(t) if t else '')
            else: ins = 'adr %s =%x %r' % (k[2], o, text(o))
        print('%x: %s' % (int(m[1], 16), ins[:110]))
def callers(t):
    H = struct.unpack('<%dH' % (len(d) // 2), d)
    for i in range(len(H) - 1):
        a, b = H[i], H[i + 1]
        if a & 0xf800 == 0xf000 and b & 0xd000 == 0xd000:
            s = (a >> 10) & 1; j1 = (b >> 13) & 1; j2 = (b >> 11) & 1
            off = (s << 24) | ((1 ^ j1 ^ s) << 23) | ((1 ^ j2 ^ s) << 22) | ((a & 0x3ff) << 12) | ((b & 0x7ff) << 1)
            if i * 2 + 4 + (off - (1 << 25) if s else off) == t: print('%x' % (i * 2), end=' ')
    print()
if __name__ == '__main__':
    if sys.argv[1] == 'refs':
        v = int(sys.argv[2], 16); print(['%x' % i for i in range(0, len(d) - 3, 4) if struct.unpack_from('<I', d, i)[0] == v])
    elif sys.argv[1] == 'callers':
        for x in sys.argv[2:]: print(x, end=': '); callers(int(x, 16))
    else: dis(int(sys.argv[1], 16), int(sys.argv[2], 16))
