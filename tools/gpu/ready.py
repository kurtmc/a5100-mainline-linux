#!/usr/bin/env python3
"""Finished programs for the graphics chip, behind the end of the driver's own file, so that no app has to translate them.

ready.py LIBRARY OUT KEPT...   LIBRARY (libgallium_dri.so) with the programs of the files KEPT, which Mesa wrote with SUG_KEEP=FILE (on Android the property debug.mesa.sug.keep). Programs that were
                               in LIBRARY before stay in it. Without KEPT it only takes them out.
ready.py list LIBRARY          what is in it
ready.py count LIBRARY KEPT... how many of the programs in LIBRARY were used while KEPT was written, and which ones had to be translated: fails if there were any

The programs have to come from the same build of Mesa: its number is in their names, so others only take up room. mainline/mesa/sugilite/sug_cache.c reads them."""
import re, struct, sys

NAME, IS = 32, b'SUGREADY'
KNOWN, PROGRAM, CODE, USED = range(4)     # as in sug_cache.c


def split(data):
    """A library, as (what the linker made, {name: item})"""
    if data[-16:-8] != IS: return data, {}
    count, size = struct.unpack('<II', data[-8:]); start = len(data) - size; table = len(data) - 16 - count * (NAME + 8); items = {}
    for i in range(count):
        name, at, length = struct.unpack_from(f'<{NAME}sII', data, table + i * (NAME + 8)); items[name] = data[start + at:start + at + length]
    return data[:start], items


def records(path):
    """[(name, kind, process, item)] of a file that the driver wrote"""
    data = open(path, 'rb').read(); at = 0; out = []
    while at < len(data):
        name, size, kind, who = struct.unpack_from(f'<{NAME}sII24s', data, at); at += NAME + 32
        if kind > USED or at + size > len(data): sys.exit(f'{path} ends in the middle of an item, or is not what the driver wrote')
        out.append((name, kind, who.split(b'\0')[0].decode(errors='replace'), data[at:at + size])); at += size
    return out


def kept(path): return {name: item for name, kind, _, item in records(path) if kind != USED}


def words(item):
    """What a program works with: the names in it that say something"""
    found = dict.fromkeys(w.decode() for w in re.findall(rb'[A-Za-z][A-Za-z0-9_]{3,}', item))
    return [w for w in found if re.match(r'[uv][A-Z]|[uv]\w+_S\d|u\w*[a-z]{3}', w) and not w.startswith(('gl_', 'sk_', 'packed'))]


def count(library, paths):
    _, items = split(open(library, 'rb').read()); every = [r for p in paths for r in records(p)]; used = {r[0] for r in every if r[1] == USED}; new = {r[0]: r for r in every if r[1] in (PROGRAM, CODE)}
    # an item in the library does not say what it is, but only a program has these names in it
    programs = {n for n, item in items.items() if b'sk_' in item or b'gl_' in item}; pieces = {n for n, item in items.items() if item} - programs; missing = [r for r in new.values() if r[1] == PROGRAM]
    for _, kind, who, item in new.values(): print(f'  missing: {who}: ' + (f'a program with {" ".join(words(item)[:12]) or "no names"} ({len(item)} bytes)' if kind == PROGRAM else f'code for the chip ({len(item)} bytes)'))
    print(f'{len(programs)} programs with {len(pieces)} pieces of code are ready, {len(programs & used)} with {len(pieces & used)} were used, {len(missing)} programs and {len(new) - len(missing)} pieces of code were translated'); return bool(new)


def joined(library, items):
    library += bytes(-len(library) % 8); body, table = b'', b''
    for name in sorted(items):
        table += struct.pack(f'<{NAME}sII', name, len(body), len(items[name])); body += items[name] + bytes(-len(items[name]) % 8)
    return library + body + table + IS + struct.pack('<II', len(items), len(body) + len(table) + 16) if items else library


if __name__ == '__main__':
    if len(sys.argv) < 3: sys.exit(__doc__)
    if sys.argv[1] == 'count': sys.exit(count(sys.argv[2], sys.argv[3:]))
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
