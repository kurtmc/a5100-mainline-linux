"""Build an initramfs (newc cpio) from a list of 'dir', 'nod' and 'file' lines, without needing root."""
import pathlib
import sys


def entry(ino, name, mode, data=b'', rdev=(0, 0)):
    path = name.lstrip('/').encode() + b'\0'
    fields = [ino, mode, 0, 0, 1, 0, len(data), 0, 0, *rdev, len(path), 0]
    head = b'070701' + b''.join(b'%08x' % f for f in fields) + path
    pad = lambda b: b + b'\0' * (-len(b) % 4)
    return pad(head) + pad(data)


out = b''
for ino, line in enumerate(filter(None, map(str.split, pathlib.Path(sys.argv[1]).read_text().splitlines())), 1):
    kind, name = line[:2]
    if kind == 'dir':
        out += entry(ino, name, 0o040000 | int(line[2], 8))
    elif kind == 'nod':
        out += entry(ino, name, (0o020000 if line[5] == 'c' else 0o060000) | int(line[2], 8), rdev=(int(line[6]), int(line[7])))
    elif kind == 'file':
        out += entry(ino, name, 0o100000 | int(line[3], 8), pathlib.Path(line[2]).read_bytes())
    else:
        sys.exit('unknown line: ' + ' '.join(line))
pathlib.Path(sys.argv[2]).write_bytes(out + entry(0, 'TRAILER!!!', 0))
