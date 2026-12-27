"""List the sections, trailing data and embedded archives of a Windows installer, without running it."""
import mmap
import struct
import sys

with open(sys.argv[1], 'rb') as f:
    d = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
pe, = struct.unpack_from('<I', d, 0x3C)
count, = struct.unpack_from('<H', d, pe + 6)
opt, = struct.unpack_from('<H', d, pe + 20)
end = 0
for i in range(count):
    name, vsize, va, size, off = struct.unpack_from('<8sIIII', d, pe + 24 + opt + 40 * i)
    print('%-8s offset=%#x size=%#x' % (name.rstrip(b'\0').decode(), off, size))
    end = max(end, off + size)
print('trailing data at %#x, %d bytes, starts %r' % (end, len(d) - end, d[end:end + 32]))
for label, magic in (('zip', b'PK\x03\x04'), ('cab', b'MSCF\0\0\0\0'), ('7z', b"7z\xbc\xaf\x27\x1c"), ('fdat', b'\x89\x55\x46\x55\x0d\x0a\x1a\x0a'),
                     ('InstallShield', b'ISSetupStream'), ('InstallShield', b'InstallShield'), ('exe', b'MZ\x90\0')):
    hits, at = [], d.find(magic)
    while at != -1 and len(hits) < 5:
        hits.append(hex(at))
        at = d.find(magic, at + 1)
    print('%-14s %s' % (label, ' '.join(hits) or '-'))
