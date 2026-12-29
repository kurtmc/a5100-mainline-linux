"""Find the messages between the camera and its lens in saved memory. lens_frames.py FOLDER_WITH_MEM_FILES
A frame is f0, length (2 bytes, whole frame), class, sequence, type, payload, sum of the bytes from the length on (2 bytes), 55."""
import os, re, struct, sys
BASE = {'program': 0x82d90000, 'work': 0x8e680000, 'picture': 0x90000000, 'yuv': 0xa9800000, 'high': 0xbb000000}
def parse(b, i=0):  # one frame as (class, sequence, type, payload), or None
    if len(b) - i < 9 or b[i] != 0xf0: return None
    n, = struct.unpack_from('<H', b, i + 1)
    if not 9 <= n <= 1024 or i + n > len(b) or b[i + n - 1] != 0x55: return None
    if sum(b[i + 1:i + n - 3]) & 0xffff != struct.unpack_from('<H', b, i + n - 3)[0]: return None
    return b[i + 3], b[i + 4], b[i + 5], bytes(b[i + 6:i + n - 3])
def build(cls, seq, typ, payload=b''):
    body = struct.pack('<HBBB', len(payload) + 9, cls, seq, typ) + bytes(payload)
    return b'\xf0' + body + struct.pack('<H', sum(body) & 0xffff) + b'\x55'
def find(b):
    for m in re.finditer(b'\xf0', b):
        f = parse(b, m.start())
        if f: yield m.start(), f
if __name__ == '__main__':
    for name in ('program', 'work', 'high'):
        path = '%s/%s.mem' % (sys.argv[1], name)
        if not os.path.exists(path): continue
        for at, (c, s, t, p) in find(open(path, 'rb').read()):
            print('%s %08x class %d seq %02x type %02x len %3d: %s' % (name, BASE[name] + at, c, s, t, len(p), p.hex(' ')))
