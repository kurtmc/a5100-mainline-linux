"""Print the camera's button wiring from the key table in Sony's settings store (Backup.bin, property 0x01120000)."""
import pathlib
import struct
import sys

d = pathlib.Path(sys.argv[1]).read_bytes()
size = struct.unpack_from('<I', d, 0x14)[0]
print('type  source  low  high  keycode  mode')
for o in range(0x18, 0x18 + size, 64):
    f = struct.unpack_from('<11I', d, o)
    print('%-5d %6d %4d %5d  %5d/%#05x  %s' % (f[1], f[2], f[5], f[6], f[9], f[9], ' '.join('%x' % x for x in (f[0], f[3], f[4], f[7], f[8], f[10])) + ' | ' + d[o + 44:o + 64].hex()))
