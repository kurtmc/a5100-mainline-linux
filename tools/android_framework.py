#!/usr/bin/env python3
"""Change settings of Android that are fixed at build time: android_framework.py framework-res.apk OUT.apk LIST...

LIST has lines like "bool/config_name true", "integer/config_name 12" and "string/config_name string/config_other", which gives the first one the value of the second. They are written over the old values in resources.arsc. An overlay, Android's own way, would be
one more file that every app opens. Android does not compare the contents of apps on the system image with their signature, it only reads who signed them, and that stays."""
import struct, sys, zipfile, zlib

BOOL, INTEGER = 0x12, 0x10


def strings(d, at):
    """The names at this place, as a function: number -> text"""
    _, _, flags, start = struct.unpack_from("<4I", d, at + 8)
    head = struct.unpack_from("<H", d, at + 2)[0]

    def text(i):
        p = at + start + struct.unpack_from("<I", d, at + head + 4 * i)[0]
        if not flags & 0x100:
            size = struct.unpack_from("<H", d, p)[0]  # none of the names is longer than 32767
            return d[p + 2:p + 2 + 2 * size].decode("utf-16-le")
        p += 2 if d[p] & 0x80 else 1
        size, p = ((d[p] & 0x7F) << 8 | d[p + 1], p + 2) if d[p] & 0x80 else (d[p], p + 1)
        return d[p:p + size].decode()
    return text


def chunks(d, at, end):
    while at < end:
        kind, head, size = struct.unpack_from("<HHI", d, at)
        yield kind, head, at, size
        at += size


def values(d):
    """Every simple value without conditions: (type/name, offset of the kind of value, offset of the value)"""
    for kind, head, at, size in chunks(d, 12, len(d)):
        if kind != 0x200:
            continue
        types, keys = (strings(d, at + struct.unpack_from("<I", d, at + o)[0]) for o in (268, 276))
        for kind, head, t, size in chunks(d, at + head, at + size):
            if kind != 0x201:
                continue
            number, flags, _, count, start, config = struct.unpack_from("<BBHIII", d, t + 8)
            if any(d[t + 24:t + 20 + config]):  # for a language, a screen size and so on
                continue
            for i in range(count):
                if flags & 1:
                    o = struct.unpack_from("<HH", d, t + head + 4 * i)[1] * 4
                elif flags & 2:
                    o = struct.unpack_from("<H", d, t + head + 2 * i)[0]
                    o = 0xFFFFFFFF if o == 0xFFFF else o * 4
                else:
                    o = struct.unpack_from("<I", d, t + head + 4 * i)[0]
                if o == 0xFFFFFFFF:
                    continue
                e = t + start + o
                size, flags_, key = struct.unpack_from("<HHI", d, e)
                if not flags_ & 1:  # 1: a list
                    yield f"{types(number - 1)}/{keys(key)}", e + size + 3, e + size + 4


def main():
    source, out, *lists = sys.argv[1:]
    wanted = dict(l.split(None, 1) for name in lists for l in open(name) if l.strip() and not l.startswith("#"))
    apk = bytearray(open(source, "rb").read())
    entry = zipfile.ZipFile(source).getinfo("resources.arsc")
    if entry.compress_type:
        sys.exit("resources.arsc is compressed")
    at = entry.header_offset + 30 + sum(struct.unpack_from("<HH", apk, entry.header_offset + 26))
    table = apk[at:at + entry.file_size]
    there = {name: (table[kind], value) for name, kind, value in values(table)}
    old = {name: struct.unpack_from("<I", table, value)[0] for name, (_, value) in there.items()}
    for name, new in wanted.items():
        new = new.strip()
        kind, v = (there[new][0], old[new]) if new in there else (BOOL, 0xFFFFFFFF * (new == "true")) if new in ("true", "false") else (INTEGER, int(new))
        if there[name][0] != kind:
            sys.exit(f"{name} is of another kind")
        print(f"{name}: {old[name]:#x} -> {v:#x}")
        struct.pack_into("<I", table, there[name][1], v)
    apk[at:at + len(table)] = table
    crc = struct.pack("<I", zlib.crc32(table))
    struct.pack_into("<4s", apk, entry.header_offset + 14, crc)
    end = apk.rindex(b"PK\5\6")
    p = struct.unpack_from("<I", apk, end + 16)[0]
    while apk[p:p + 4] == b"PK\1\2":
        n, extra, comment = struct.unpack_from("<HHH", apk, p + 28)
        if apk[p + 46:p + 46 + n] == b"resources.arsc":
            struct.pack_into("<4s", apk, p + 16, crc)
        p += 46 + n + extra + comment
    open(out, "wb").write(apk)
    if zipfile.ZipFile(out).testzip():
        sys.exit("the new file is broken")


if __name__ == "__main__":
    main()
