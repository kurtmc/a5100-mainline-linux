"""Walk Sony's camera program. avfunc.py got CODE_OFFSET_OF_REGISTRATION GOT_OFFSET | dis START LENGTH (hex). Shows string literals and call targets."""
import glob, re, struct, subprocess, sys
f = glob.glob('vendor/sony-fw/out/firmware.tar_unpacked/0700_part_image/dev/nflasha3_unpacked_unpacked/av-cam.bin')[0]
d = open(f, 'rb').read()
LINK = 0x43541000

def dis(a, b):
    return subprocess.run(['tools/avdis.sh', '%x' % a, '%x' % b], capture_output=True, text=True).stdout.splitlines()

def text(v):
    for o in (v, v - LINK):
        if 0 < o < len(d):
            t = d[o:o + 90].split(b'\0')[0]
            if len(t) > 3 and all(31 < c < 127 or c == 10 for c in t): return t.decode().strip()

def show(a, n):
    regs = {}
    for l in dis(a, a + n):
        m = re.match(r'(\w+): ldr(?:\.w)? (r\d+|r1\d|ip|lr), =0x(\w+)', l)
        if m: regs[m[2]] = int(m[3], 16)
        m = re.match(r'(\w+): add (r\d+|ip|lr), pc', l)
        if m and m[2] in regs:
            v = (regs[m[2]] + int(m[1], 16) + 4) & 0xffffffff; t = text(v)
            l += '   ; -> %x %s' % (v, repr(t) if t else '')
        print(l)

if sys.argv[1] == 'got':
    at, off = int(sys.argv[2], 16), int(sys.argv[3], 16)
    for back in range(at, at - 0x4000, -2):       # the function start sets r4 = GOT
        h = struct.unpack_from('<H', d, back)[0]
        if h == 0x447c:
            for l in dis(back - 40, back + 2):
                m = re.search(r'ldr(?:\.w)? r4, =0x(\w+)', l)
                if m: lit = int(m[1], 16)
            got = (lit + back + 4) & 0xffffffff
            v = struct.unpack_from('<I', d, got + off)[0]
            print('GOT at %x, entry %x, file offset %x' % (got, v, (v - LINK) & 0xffffffff)); break
else:
    show(int(sys.argv[2], 16), int(sys.argv[3], 16))
