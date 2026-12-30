#!/usr/bin/env python3
"""Finished programs for the graphics chip, behind the end of the driver's own file, so that no app has to translate them.

ready.py LIBRARY OUT KEPT...   LIBRARY (libgallium_dri.so) with the programs of the files KEPT, which Mesa wrote with SUG_KEEP=FILE (on Android the property debug.mesa.sug.keep). Programs that were
                               in LIBRARY before stay in it. Without KEPT it only takes them out.
ready.py list LIBRARY          what is in it

The programs have to come from the same build of Mesa: its number is in their names, so others only take up room. mainline/mesa/sugilite/sug_cache.c reads them."""
import struct, sys

NAME, IS = 32, b'SUGREADY'


def split(data):
    """A library, as (what the linker made, {name: item})"""
    if data[-16:-8] != IS: return data, {}
    count, size = struct.unpack('<II', data[-8:]); start = len(data) - size; table = len(data) - 16 - count * (NAME + 8); items = {}
    for i in range(count):
        name, at, length = struct.unpack_from(f'<{NAME}sII', data, table + i * (NAME + 8)); items[name] = data[start + at:start + at + length]
    return data[:start], items


def kept(path):
    data = open(path, 'rb').read(); at = 0; items = {}
    while at < len(data):
        name, size = struct.unpack_from(f'<{NAME}sI', data, at); at += NAME + 4
        if at + size > len(data): sys.exit(f'{path} ends in the middle of an item')
        items[name] = data[at:at + size]; at += size
    return items


def joined(library, items):
    library += bytes(-len(library) % 8); body, table = b'', b''
    for name in sorted(items):
        table += struct.pack(f'<{NAME}sII', name, len(body), len(items[name])); body += items[name] + bytes(-len(items[name]) % 8)
    return library + body + table + IS + struct.pack('<II', len(items), len(body) + len(table) + 16) if items else library


if __name__ == '__main__':
    if len(sys.argv) < 3: sys.exit(__doc__)
    if sys.argv[1] == 'list':
        _, items = split(open(sys.argv[2], 'rb').read())
    else:
        library, items = split(open(sys.argv[1], 'rb').read())
        if sys.argv[3:]:
            for path in sys.argv[3:]: items.update(kept(path))
        else: items = {}
        out = joined(library, items); assert split(out)[1] == items; open(sys.argv[2], 'wb').write(out)
    programs = [v for v in items.values() if v]
    print(f'{len(items)} items, {len(items) - len(programs)} of them only say that a shader is known, {sum(map(len, programs))} bytes')
