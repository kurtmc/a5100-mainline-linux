#!/usr/bin/env python3
"""What is in Android's compiled Java code (oat version 225, 32-bit ARM), and one change to it: android_oat.py FILE.odex [JAR_OR_APK...]

Android's compiler moves numbers of 64 bits through the registers d30 and d31, which this processor does not have: the kernel has to imitate each such instruction (mainline/neon), and a start of an app had 80000 of them.
low_registers() puts d7 or d6 in their place wherever a function does not use those itself. Both are free then, if the function does not get so many numbers that they come in there: calls may destroy them."""
import collections, struct, sys, zipfile


class Oat:
    def __init__(self, data):
        d = self.data = data if isinstance(data, bytearray) else bytearray(data)
        table, = struct.unpack_from("<I", d, 28)
        count, = struct.unpack_from("<H", d, 44)
        parts = [struct.unpack_from("<8I", d, table + 32 * i) for i in range(count)]
        self.loads = [p for p in parts if p[0] == 1]
        tags = dict(struct.unpack_from("<iI", d, next(p[1] for p in parts if p[0] == 2) + 8 * i) for i in range(next(p[4] for p in parts if p[0] == 2) // 8))
        symbols, names = self.at(tags[6]), self.at(tags[5])
        self.symbols = {}
        for i in range(struct.unpack_from("<I", d, self.at(tags[4]) + 4)[0]):
            name, value = struct.unpack_from("<II", d, symbols + 16 * i)
            self.symbols[bytes(d[names + name:d.index(0, names + name)]).decode()] = value
        self.base = self.at(self.symbols["oatdata"])
        if d[self.base:self.base + 8] != b"oat\n225\0":
            raise ValueError("not an oat file of Android 13")
        self.dexes, self.first = struct.unpack_from("<II", d, self.base + 20)
        at = self.base + 64
        size, = struct.unpack_from("<I", d, at)
        words = bytes(d[at + 4:at + 4 + size]).split(b"\0")
        self.words = {words[i].decode(): words[i + 1].decode() for i in range(0, len(words) - 1, 2)}

    def at(self, address):
        return next(address - p[2] + p[1] for p in self.loads if p[2] <= address < p[2] + p[4])

    def functions(self, dexes):
        """(start, size, places for floating point numbers) in the file of each compiled function. dexes: places() of each dex file."""
        d, at, found = self.data, self.base + self.first, {}
        self.states = collections.Counter()
        for n in range(self.dexes):
            size, = struct.unpack_from("<I", d, at)
            table, = struct.unpack_from("<I", d, at + 4 + size + 8)
            at += 4 + size + 40
            for i, mine in enumerate(dexes[n]):
                c = self.base + struct.unpack_from("<I", d, self.base + table + 4 * i)[0]
                state, kind = struct.unpack_from("<HH", d, c)
                self.states[state, kind] += 1
                if kind == 2:  # nothing of it is compiled
                    continue
                methods, = struct.unpack_from("<I", d, c + 4)
                c += 8
                if kind == 1:
                    bits = int.from_bytes(d[c:c + (methods + 31) // 32 * 4], "little")
                    c += (methods + 31) // 32 * 4
                    mine = [x for i, x in enumerate(mine) if bits >> i & 1]
                    methods = bits.bit_count()
                if len(mine) != methods:
                    raise ValueError("another dex file than the one that this was compiled from")
                for code, numbers in zip(struct.unpack_from(f"<{methods}I", d, c), mine):
                    code = self.base + (code & ~1)
                    found[code] = max(numbers, found.get(code, 0))
        return [(c, self.size(c), n) for c, n in sorted(found.items())]

    def size(self, code):
        """A function's length, from the notes about it (CodeInfo): seven numbers of 4 bits, and 12 to 15 say that the number follows in 1 to 4 bytes"""
        notes = code - (struct.unpack_from("<I", self.data, code - 4)[0] & 0x3FFFFFFF)
        bits = int.from_bytes(self.data[notes:notes + 40], "little")
        small, at = [bits >> 4 * i & 15 for i in range(7)], 28
        for i in range(2):
            if small[i] > 11:
                n = 8 * (small[i] - 11)
                small[i] = bits >> at & (1 << n) - 1
                at += n
        return small[1]


def instructions(d, at, size):
    """The 32-bit instructions of a function, and what lies between its instructions"""
    end = at + size
    while at + 4 <= end:
        a, b = struct.unpack_from("<HH", d, at)
        if a >> 11 in (29, 30, 31):
            yield at, a << 16 | b
            at += 4
        else:
            at += 2


# instructions with a D register: mask, value, where its number is (the bit with 16, the lowest bit of the four others)
D = 22, 12  # Dd
M = 5, 0  # Dm
FORMS = ((0xFF200F00, 0xED000B00, (D,)),  # vldr, vstr
         (0xFFE00FD0, 0xEC400B10, (M,)),  # vmov between two registers and a D register
         (0xFFBF0FD0, 0xEEB00B40, (D, M)))  # vmov.f64


def number(word, place):
    return (word >> place[0] & 1) << 4 | word >> place[1] & 15


def low_registers(oat, functions):
    """Change the file's data. Returns how many instructions have a register of this processor now, and how many keep one that it does not have."""
    changed = kept = 0
    for at, size, numbers in functions:
        upper, used, bad = [], set(), 0
        for a, w in instructions(oat.data, at, size):
            if w & 0xEF000000 == 0xEF000000 or w & 0xFF100000 == 0xF9000000:
                bad += 1  # NEON
                continue
            if w & 0xEC000E00 != 0xEC000A00:
                continue
            form = next((f for f in FORMS if w & f[0] == f[1]), None)
            if form:
                high = [p for p in form[2] if number(w, p) > 15]
                used |= {number(w, p) for p in form[2]}
                if high:
                    upper.append((a, w, high))
            else:  # any other: all registers that its fields could mean, as one of 32 or of 64 bits
                used |= {(w >> s & 15) for s in (0, 12, 16)} | {(w >> s & 15) >> 1 for s in (0, 12, 16)}
                if w & 0xFE000000 == 0xEC000000:
                    used |= set(range(8))  # several at once
        free = [r for r in (7, 6) if r not in used and numbers <= 2 * r]
        need = sorted({number(w, p) for a, w, high in upper for p in high})
        if len(need) > len(free) or any(r not in (30, 31) for r in need):
            kept += len(upper)
            continue
        place = dict(zip(need, free))
        for a, w, high in upper:
            for p in high:
                w = w & ~(1 << p[0] | 15 << p[1]) | place[number(w, p)] << p[1]
            struct.pack_into("<HH", oat.data, a, w >> 16, w & 0xFFFF)
            changed += 1
        kept += bad
    return changed, kept


def dex_files(path):
    z = zipfile.ZipFile(path)
    for i in range(1, 99):
        name = f"classes{i if i > 1 else ''}.dex"
        if name not in z.namelist():
            return
        yield z.read(name)


def classes(dex):
    """The names of a dex file's classes, as in Lcom/android/Name;"""
    word = lambda at: struct.unpack_from("<I", dex, at)[0]
    for i in range(word(96)):
        at = word(word(60) + 4 * word(word(68) + 4 * word(word(100) + 32 * i)))
        while dex[at] & 128:
            at += 1
        yield dex[at + 1:dex.index(0, at)].decode()


def places(dex):
    """For each class of a dex file, for each of its functions in the order of the file: how many places the floating point numbers take that it gets"""
    word = lambda at: struct.unpack_from("<I", dex, at)[0]

    def small(at):  # a number of 7 bits per byte
        value = shift = 0
        while True:
            value |= (dex[at] & 127) << shift
            at += 1
            if dex[at - 1] < 128:
                return value, at
            shift += 7

    strings, kinds, protos, methods = word(60), word(68), word(76), word(92)
    need = []
    for i in range(word(72)):
        _, at = small(word(strings + 4 * word(protos + 12 * i)))
        n = 0
        for c in dex[at + 1:dex.index(0, at)]:
            n += (c == 70) + (c == 68) * (2 + n % 2)  # F, D
        need.append(n)
    of = [need[struct.unpack_from("<H", dex, methods + 8 * i + 2)[0]] for i in range(word(88))]
    out = []
    for i in range(word(96)):
        at, mine = word(word(100) + 32 * i + 24), []
        if at:
            counts = []
            for _ in range(4):
                n, at = small(at)
                counts.append(n)
            for _ in range(counts[0] + counts[1]):
                at = small(small(at)[1])[1]
            for n in counts[2:]:
                index = 0
                for _ in range(n):
                    step, at = small(at)
                    index += step
                    mine.append(of[index])
                    at = small(small(at)[1])[1]
        out.append(mine)
    return out


def fix(path, jars):
    """low_registers() for a file on the disk. jars: what it was compiled from"""
    oat = Oat(open(path, "rb").read())
    functions = oat.functions([places(d) for j in jars for d in dex_files(j)])
    changed, kept = low_registers(oat, functions)
    if changed:
        with open(path, "wb") as out:
            out.write(oat.data)
    return len(functions), changed, kept


if __name__ == "__main__":
    oat = Oat(open(sys.argv[1], "rb").read())
    f = oat.functions([places(d) for j in sys.argv[2:] for d in dex_files(j)])
    print(oat.words.get("compiler-filter"), f"{len(f)} functions, {sum(s for _, s, _ in f)} bytes", dict(oat.states))
    print("changed, kept:", low_registers(oat, f))
