#!/usr/bin/env python3
"""Replace the NEON instructions in an ARM program or library by code for a processor without NEON.

neon_translate.py IN OUT [--seeds FILE] [--report]

1. Follow the program from places that are code for certain (entry points, exported functions, pointers to Thumb functions in the data, and FILE: places where the kernel
   caught an instruction, one "OFFSET t|a" each), so that no data is taken for instructions. What this does not reach stays as it is, and the kernel emulates it.
2. Collect runs of missing instructions that follow each other and that nothing jumps into.
3. Let the compiler turn neon.h into code for each different run.
4. Put a jump over the first instruction of each run, to a stub that saves the registers, calls that code, and jumps back behind the run.
That is the last resort. For single instructions among d0 to d15 there can be one that this processor has, and neon_direct.py knows short code for others. The values of d16 to d31 always stay in the thread's page: a place
for them among d0 to d7 made code faster, but nobody can prove who else has a value there.
The stubs and the code are in a new segment at the end of the file. The upper registers are where TPIDRURW points: see mainline/neon/neon_emulate.c."""
import collections, functools, glob, hashlib, heapq, hmac, lzma, os, re, struct, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import neon_direct as direct
PROJECT = os.path.dirname(HERE)
NEON = f"{PROJECT}/mainline/neon"
MAX_RUN = 16
THREADS = 24
# The compiler of the Android NDK, if there is one: clang 23.1.7 makes wrong code for ARM now and then, which neon_translate_test.py finds.
CLANG = next(iter(sorted(glob.glob(os.path.expanduser("~/Android/Sdk/ndk/*/toolchains/llvm/prebuilt/linux-x86_64/bin/clang")), reverse=True)), "clang")


ENDLESS = {b"__stack_chk_fail", b"abort", b"exit", b"_exit", b"__cxa_throw", b"__cxa_rethrow", b"__cxa_end_cleanup", b"_Unwind_Resume", b"_ZSt9terminatev", b"__cxa_bad_cast", b"__cxa_bad_typeid", b"__cxa_throw_bad_array_new_length", b"__assert",
           b"__assert2", b"__android_log_assert", b"_ZSt17__throw_bad_allocv", b"__cxa_pure_virtual", b"longjmp", b"siglongjmp", b"pthread_exit", b"__libc_fatal", b"__fortify_fatal"}


def sext(v, bits):
    return (v & (1 << (bits - 1)) - 1) - (v & 1 << (bits - 1))


def looks_like_arm(w):
    """Nearly every ARM instruction starts with 0xe (no condition), and those for NEON with 0xf2, 0xf3 or 0xf4. In Thumb code few words do."""
    return w >> 28 == 14 or w >> 24 in (0xf2, 0xf3, 0xf4)


class Elf:
    def __init__(self, data):
        self.data = data
        if data[:6] != b"\x7fELF\x01\x01" or struct.unpack_from("<H", data, 18)[0] != 40:
            raise ValueError("not a 32-bit ARM ELF file")
        self.entry, self.phoff, self.shoff = struct.unpack_from("<III", data, 24)
        self.phnum, _, self.shnum, _ = struct.unpack_from("<HHHH", data, 44)
        self.ph = [struct.unpack_from("<8I", data, self.phoff + 32 * k) for k in range(self.phnum)]
        self.loads = [p for p in self.ph if p[0] == 1]
        self.dynamic = {}
        for t, off, va, _, size, *_ in self.ph:
            if t == 2:
                for k in range(size // 8):
                    tag, value = struct.unpack_from("<iI", data, off + 8 * k)
                    if tag == 0:
                        break
                    self.dynamic.setdefault(tag & 0xffffffff, value)
        self.text, self.symbols, self.plt, self.got, self.marks = [], [], 0, [], {}  # marks: where code of one kind or data begins, as the assembler noted it: address -> "a", "t" or "d"
        if self.shoff and self.shnum:
            names = struct.unpack_from("<10I", data, self.shoff + 40 * struct.unpack_from("<H", data, 50)[0])
            for k in range(self.shnum):
                name, kind, flags, va, off, size, *_ = struct.unpack_from("<10I", data, self.shoff + 40 * k)
                name = data[names[4] + name:data.index(b"\0", names[4] + name)]
                if kind == 1 and flags & 4 and name not in (b".plt", b".iplt"):
                    self.text.append((va, va + size))
                if name == b".plt":
                    self.plt = va
                if name == b".got":
                    self.got.append((va, size))
                if kind == 2:
                    strings = struct.unpack_from("<10I", data, self.shoff + 40 * struct.unpack_from("<10I", data, self.shoff + 40 * k)[6])[4]
                    for at, value, size_, info, _, section in struct.iter_unpack("<IIIBBH", data[off:off + size - size % 16]):
                        if info == 0 and section and data[strings + at] == 36 and data[strings + at + 1:strings + at + 2] in (b"a", b"t", b"d") and data[strings + at + 2] in (0, 46):
                            self.marks[value] = chr(data[strings + at + 1])
                if kind == 2:
                    self.symbols += struct.iter_unpack("<IIIBBH", data[off:off + size - size % 16])
                if name == b".gnu_debugdata" and kind == 1:  # a small compressed ELF file with the names of the local functions
                    self.symbols += Elf(lzma.decompress(data[off:off + size])).symbols
        if not self.text:
            self.text = [(p[2], p[2] + p[4]) for p in self.loads if p[6] & 1]

    @functools.cached_property
    def endless(self):
        """Where calls to functions of other libraries go that never return."""
        d, found = self.dynamic, set()
        if not (self.plt and 23 in d and 6 in d and 5 in d):
            return found
        for k in range(d.get(2, 0) // 8):
            _, info = struct.unpack_from("<II", self.data, self.offset(d[23]) + 8 * k)
            name = self.offset(d[5]) + struct.unpack_from("<I", self.data, self.offset(d[6]) + 16 * (info >> 8))[0]
            if self.data[name:self.data.index(b"\0", name)] in ENDLESS:
                found.add(self.plt + 32 + 16 * k)
        return found

    def offset(self, va):
        for _, off, start, _, size, *_ in self.loads:
            if start <= va < start + size:
                return va - start + off
        return None

    def address(self, offset):
        for _, off, start, _, size, *_ in self.loads:
            if off <= offset < off + size:
                return offset - off + start
        return None

    def in_text(self, va):
        return any(a <= va < b for a, b in self.text)

    def seeds(self):
        """(address, is it Thumb) of functions."""
        found = set()
        def add(v):
            if not self.in_text(v & ~1) or not v & 1 and (v & 2 or not self.offset(v + 4)):
                return
            if not v & 1:
                first, second = struct.unpack_from("<II", self.data, self.offset(v))
                if first >> 24 == 0xea:  # an entry of a table of jumps, and the last one has no neighbour
                    to = v + 8 + sext(first & 0xffffff, 24) * 4
                    second = struct.unpack_from("<I", self.data, self.offset(to))[0] if self.in_text(to) else 0
                if not looks_like_arm(first) or not looks_like_arm(second):
                    return
            found.add((v & ~1, v & 1))
        add(self.entry)
        d = self.dynamic
        for tag in (12, 13):
            if d.get(tag):
                add(d[tag])
        for array, size in ((25, 27), (26, 28), (32, 33)):
            if array in d and self.offset(d[array]) is not None:
                for k in range(d.get(size, 0) // 4):
                    add(struct.unpack_from("<I", self.data, self.offset(d[array]) + 4 * k)[0])
        if 6 in d:  # symbols: no count is given, but another table follows them (strings, hashes, or the versions, which look like places in the code)
            at = self.offset(d[6])
            end = min((o for o in (self.offset(d[t]) for t in (4, 5, 7, 17, 23, 0x6000000f, 0x6fffe000, 0x6ffffef5, 0x6ffffff0, 0x6ffffffc, 0x6ffffffe) if t in d) if o and o > at), default=len(self.data))
            while at + 16 <= end:
                _, value, _, info, _, section = struct.unpack_from("<IIIBBH", self.data, at)
                if info & 15 == 2 and section:
                    add(value)
                at += 16
        for _, value, _, info, _, section in self.symbols:
            if info & 15 == 2 and section:
                add(value)
        # Pointers to Thumb functions in the data. The relocations name the places of all pointers. Without any, every odd value that lies in the code counts as one.
        places = self.pointers()
        if places is None:
            places = [va + k for _, off, va, _, size, _, flags, _ in self.loads if flags & 2 for k in range(0, size & ~3, 4)]
        for at in places:
            off = self.offset(at)
            if off is not None and off + 4 <= len(self.data):
                v = struct.unpack_from("<I", self.data, off)[0]
                if v & 1:
                    add(v)
        found.update(self.unwound(found))
        return found

    def pointers(self):
        """The addresses of all words that the linker moves together with the file, or None if the file has no such list."""
        d, found, known = self.dynamic, [], False
        for table, size in ((36, 35), (0x6fffe000, 0x6fffe001)):  # RELR: an address, or a mask of the 31 words that follow
            if table in d:
                known, at = True, 0
                for (e,) in struct.iter_unpack("<I", self.data[self.offset(d[table]):][:d[size] & ~3]):
                    if e & 1:
                        found += [at + 4 * k for k in range(31) if e >> k + 1 & 1]
                        at += 124
                    else:
                        found.append(e)
                        at = e + 4
        if 17 in d and d.get(18):
            known = True
            found += [at for at, info in struct.iter_unpack("<II", self.data[self.offset(d[17]):][:d[18] & ~7]) if info & 0xff in (2, 23)]
        if 0x6000000f in d:  # the same, packed: groups of places with signed LEB128 numbers
            known, off = True, self.offset(d[0x6000000f])
            packed, k = self.data[off:off + d[0x60000010]], 4

            def number():
                nonlocal k
                value = shift = 0
                while True:
                    byte = packed[k]
                    k += 1
                    value |= (byte & 127) << shift
                    shift += 7
                    if not byte & 128:
                        return value - (1 << shift) if byte & 64 else value
            assert packed[:4] == b"APS2"
            left, at, info = number(), number(), 0
            while left > 0:
                size, flags = number(), number()
                step = number() if flags & 2 else 0
                info = number() if flags & 1 else info
                if flags & 8 and flags & 4:
                    number()
                for _ in range(size):
                    at += step if flags & 2 else number()
                    info = info if flags & 1 else number()
                    if flags & 8 and not flags & 4:
                        number()
                    if info & 0xff in (2, 23):
                        found.append(at & 0xffffffff)
                left -= size
        return found if known else None

    def unwound(self, known):
        """Functions in the table for exceptions. It does not say whether they are Thumb. ARM functions are left to the
        jumps that lead to them, which name the kind."""
        found, named = set(), {a for a, _ in known}
        for t, off, va, _, size, *_ in self.ph:
            if t != 0x70000001:
                continue
            table = [((va + 8 * k + sext(a, 31)) & 0xffffffff, b) for k, (a, b) in enumerate(struct.iter_unpack("<II", self.data[off:off + (size & ~7)]))]
            for (at, how), (end, _) in zip(table, table[1:] + [(0, 0)]):
                if how == 1 or not self.in_text(at) or at & 1 or at in named:  # 1: cannot be unwound, which may also stand for data
                    continue
                here = self.offset(at)
                words = [looks_like_arm(w) for (w,) in struct.iter_unpack("<I", self.data[here:here + min(max(end - at, 4) & ~3, 64)])]
                if at & 2 or sum(words) / len(words) <= 0.3:
                    found.add((at, 1))
        return found


class Code:
    """Follows the flow of a program."""

    def __init__(self, elf):
        self.elf, self.d = elf, elf.data
        self.inside = []  # where the walk came to the middle of an instruction
        self.insns, self.leaders, self.literals, self.unknown = {}, set(), set(), 0  # address -> (state, word or None, does it depend on a condition)
        self.jumps = {}  # address -> (targets, does it leave for good), for those that do not only go on
        self.lost = set()  # tables of branches whose size is not known
        self.conditions = {}  # address -> the condition of an instruction in an IT block

        marks = sorted(elf.marks.items())
        for (at, kind), (end, _) in zip(marks, marks[1:] + [(0, 0)]):
            if kind == "d" and elf.in_text(at):
                self.literals.update(range(at & ~1, min(end, at + 0x10000) if end else at + 2, 2))

    def around(self, places):
        """All instructions that follow each other without a gap around these places: any of them may be the wrong one."""
        found = set()
        for place in places:
            for step in (-2, 2):
                at, gap = place, 0
                while gap < 2:
                    gap = 0 if at in self.insns else gap + 1
                    found.add(at)
                    at += step
        return found

    def behind_it(self, pc):
        """Can pc be inside an IT block that the walk did not find?"""
        for at in range(pc - 2, pc - 16, -2):
            h = self.half(at) if self.elf.in_text(at) else 0
            if at not in self.insns and h & 0xff00 == 0xbf00 and h & 15:
                p = at + 2
                for _ in range(4 - ((h & -h).bit_length() - 1)):
                    if p == pc:
                        return True
                    p += 2 if self.half(p) >> 11 < 0b11101 else 4
        return False

    def table_size(self, pc, r):
        """How many entries the table of the branch at pc has: the instructions before it make sure that register r is small enough."""
        at = pc
        for _ in range(40):
            at = next((a for a in (at - 2, at - 4) if a in self.insns and a + (2 if self.insns[a][1] is None else 4) == at), None)
            if at is None:
                return None
            w = self.insns[at][1]
            if w is None:
                h = self.half(at)
                if h & 0xff00 == 0x2800 | r << 8 and r < 8:  # cmp r, #n
                    return (h & 0xff) + 1
                if h & 0xf800 in (0x2000, 0x3000, 0x3800, 0x4800, 0x9800, 0xa800) and h >> 8 & 7 == r and h & 0xf800 != 0x3000 and h & 0xf800 != 0x3800 or h & 0xff00 == 0x4600 and (h >> 4 & 8 | h & 7) == r:
                    return None  # it comes from somewhere else
            elif w & 0xffffff00 == 0xf1b00f00 | r << 16:  # cmp.w r, #n
                return (w & 0xff) + 1
            elif w & 0xfff08020 == 0xf3c00000 and w >> 8 & 15 == r:  # ubfx r, x, #a, #b
                return 1 << (w & 31) + 1 if w & 31 < 8 else None
            elif w & 0xffe0ff00 == 0xf0000000 | r << 8:  # and r, x, #n
                return (w & 0xff) + 1
        return None

    def half(self, va):
        return struct.unpack_from("<H", self.d, self.elf.offset(va))[0]

    def word(self, va):
        return struct.unpack_from("<I", self.d, self.elf.offset(va))[0]

    def literal(self, va, size):
        self.literals.update(range(va & ~1, va + size, 2))

    def follow(self, seeds, jumps=True):
        """jumps=False: these places are code, but nothing need jump there. Always goes on at the lowest address: the data of a function lies behind its code, so that the instructions that read it are known before the walk could run into it behind a call
        that does not return."""
        todo = [(a, t) for a, t in seeds]
        heapq.heapify(todo)
        self.leaders.update(a for a, _ in todo if jumps)
        while todo:
            pc, thumb = heapq.heappop(todo)
            conditional = 0
            # A place that the kernel named can lie in the middle of an IT block. Who began there took its instruction for one without a condition, and that is put right when the walk comes from the front.
            while self.elf.in_text(pc) and (pc not in self.insns or conditional and pc not in self.conditions) and pc not in self.literals:
                before = self.insns.get(pc - 2)
                if before and (before[1] is not None or not before[0]):
                    self.inside.append(pc)
                    break
                if self.half(pc) == 0xd4d4 or self.half(pc) == 0 and self.half(pc + 2 if self.elf.in_text(pc + 2) else pc) == 0:
                    break  # what the linker fills gaps with, and zeros, which are data
                size, word, goes, stops, block = (self.thumb if thumb else self.arm)(pc)
                self.insns[pc] = (thumb, word, conditional > 0 or not thumb and word >> 28 < 14)
                if conditional:
                    self.conditions[pc] = then.pop(0)
                if block:  # what the instruction IT says: a condition, and for each instruction behind the first one its lowest bit
                    then = [self.half(pc) >> 4 & 15] + [self.half(pc) >> 4 & 14 | self.half(pc) >> 3 - k & 1 for k in range(3)]
                for target, state in goes:
                    if self.elf.in_text(target) and not (state == 0 and target & 3):
                        self.leaders.add(target)
                        if target not in self.insns:
                            heapq.heappush(todo, (target, state))
                    if target in self.elf.endless:
                        stops = True
                if goes or stops:
                    self.jumps[pc] = [t for t, _ in goes], stops
                if stops and not self.insns[pc][2]:
                    break
                conditional = block or max(conditional - 1, 0)
                pc += size

    def overlaps(self):
        """Places where one instruction starts inside another one, or where data was taken for code: a sign of a wrong turn."""
        return self.inside + [pc for pc, (t, w, _) in self.insns.items() if (w is not None or not t) and pc + 2 in self.insns or pc in self.literals]

    def thumb(self, pc):
        """size, the word if it has 32 bits, targets, does it leave for good, length of the IT block it starts"""
        h = self.half(pc)
        if h >> 11 < 0b11101:
            if h & 0xf000 == 0xd000:
                c = h >> 8 & 15
                return 2, None, [] if c >= 14 else [(pc + 4 + sext(h & 0xff, 8) * 2, 1)], c == 14, 0
            if h & 0xf800 == 0xe000:
                return 2, None, [(pc + 4 + sext(h & 0x7ff, 11) * 2, 1)], True, 0
            if h & 0xf500 == 0xb100:
                return 2, None, [(pc + 4 + (h >> 3 & 0x40 | h >> 2 & 0x3e), 1)], False, 0
            if h & 0xff00 == 0xbf00 and h & 15:
                return 2, None, [], False, 4 - (((h & 15) & -(h & 15)).bit_length() - 1)
            if h & 0xf800 in (0x4800, 0xa000):  # a load from the code, or the address of data in it
                self.literal((pc + 4 & ~3) + (h & 0xff) * 4, 4)
            stops = h & 0xff80 == 0x4700 or h & 0xff00 == 0xbd00 or (h & 0xfc00 == 0x4400 and h & 0x300 in (0x000, 0x200) and (h >> 4 & 8 | h & 7) == 15)
            return 2, None, [], stops, 0
        if not self.elf.in_text(pc + 2):
            return 4, None, [], True, 0
        w = h << 16 | self.half(pc + 2)
        if w & 0xf8008000 == 0xf0008000:  # branches and control
            s, j1, j2, kind = w >> 26 & 1, w >> 13 & 1, w >> 11 & 1, w >> 12 & 5
            if kind or w & 0x4000:
                off = sext(s << 24 | (1 ^ j1 ^ s) << 23 | (1 ^ j2 ^ s) << 22 | (w >> 16 & 0x3ff) << 12 | (w & 0x7ff) << 1, 25)
                if w & 0xd000 == 0xd000:
                    return 4, w, [(pc + 4 + off, 1)], False, 0
                if w & 0xd000 == 0xc000:
                    return 4, w, [((pc + 4 & ~3) + (off & ~3), 0)], False, 0
                if w & 0xd000 == 0x9000:
                    return 4, w, [(pc + 4 + off, 1)], True, 0
            if w >> 22 & 15 < 14 and w & 0xd000 == 0x8000:
                off = sext(s << 20 | j2 << 19 | j1 << 18 | (w >> 16 & 0x3f) << 12 | (w & 0x7ff) << 1, 21)
                return 4, w, [(pc + 4 + off, 1)], False, 0
            return 4, w, [], w & 0xfff0f000 == 0xf7f0a000 or w & 0xfff0d000 == 0xf3d08000, 0
        if w & 0xfff0ffe0 == 0xe8d0f000:  # a table of branches, which ends where the nearest target begins
            goes = []
            if h & 15 == 15:
                at, wide, size = pc + 4, w >> 4 & 1, self.table_size(pc, w & 15)
                end = at + ((size or 0) << wide)
                self.unknown += size is None
                if size is None:
                    self.lost.add(pc)
                while at < end and self.elf.in_text(at + wide):
                    e = self.half(at) if wide else self.d[self.elf.offset(at)]
                    target = pc + 4 + 2 * e
                    if target <= at:
                        break
                    goes.append((target, 1))
                    end = min(end, target)
                    at += 1 + wide
                self.literal(pc + 4, max(0, (at - pc - 4 + 1) & ~1))
            return 4, w, goes, True, 0
        if w & 0xff7f0000 == 0xf85f0000 or w & 0xff7f0000 == 0xf81f0000 or w & 0xff7f0000 == 0xf83f0000 or w & 0xfe7f0000 == 0xf81f0000:
            self.literal((pc + 4 & ~3) + (1 if w >> 23 & 1 else -1) * (w & 0xfff), 4)
        if w & 0xff3f0e00 == 0xed1f0a00:
            self.literal((pc + 4 & ~3) + (1 if w >> 23 & 1 else -1) * (w & 0xff) * 4, 8 if w & 0x100 else 4)
        if w & 0xfe5f0000 == 0xe85f0000 and w & 0x01200000:
            self.literal((pc + 4 & ~3) + (1 if w >> 23 & 1 else -1) * (w & 0xff) * 4, 8)
        stops = (w & 0xff70f000 == 0xf850f000) or (w & 0xfe508000 == 0xe8108000)
        return 4, w, [], stops, 0

    def arm(self, pc):
        w = self.word(pc)
        always = w >> 28 == 14
        if w >> 28 == 15:
            if w & 0xfe000000 == 0xfa000000:
                return 4, w, [(pc + 8 + sext(w & 0xffffff, 24) * 4 + (w >> 23 & 2), 1)], False, 0
            return 4, w, [], False, 0
        if w & 0x0e000000 == 0x0a000000:
            return 4, w, [(pc + 8 + sext(w & 0xffffff, 24) * 4, 0)], always and not w >> 24 & 1, 0
        if w & 0x0f7f0000 == 0x051f0000:
            self.literal(pc + 8 + (1 if w >> 23 & 1 else -1) * (w & 0xfff), 4)
        if w & 0x0f3f0e00 == 0x0d1f0a00:
            self.literal(pc + 8 + (1 if w >> 23 & 1 else -1) * (w & 0xff) * 4, 8 if w & 0x100 else 4)
        stops = w & 0x0ffffff0 == 0x012fff10 or w & 0x0c10f000 == 0x0410f000 or w & 0x0e108000 == 0x08108000 or w & 0x0ff000f0 == 0x07f000f0
        if w & 0x0c00f000 == 0x0000f000 and w & 0x01800000 != 0x01000000 and not (w & 0x02000090 == 0x90):
            stops = True
        return 4, w, [], stops, 0


def from_thumb(w):
    """As neon_from_thumb() in neon.h."""
    if w & 0xef000000 == 0xef000000:
        return 0xf2000000 | (w >> 28 & 1) << 24 | w & 0xffffff
    if w & 0xff100000 == 0xf9000000:
        return 0xf4000000 | w & 0xffffff
    if w & 0xfe000e00 == 0xec000a00 or w & 0xff000e00 == 0xee000a00:
        return w
    return 0


def to_thumb(i):
    """The Thumb encoding of an instruction for NEON or VFP."""
    if i >> 25 == 0x79:
        return 0xef000000 | (i >> 24 & 1) << 28 | i & 0xffffff
    return 0xf9000000 | i & 0xffffff if i >> 24 == 0xf4 else i


def wants(i):
    """As neon_wants()."""
    if i & 0xfe000000 == 0xf2000000 or i & 0xff100000 == 0xf4000000:
        return True
    if i >> 28 != 14:
        return False
    if i & 0x0f000f10 == 0x0e000b10:
        return bool(i & 0x00c000e0)
    if i & 0x0fe00fd0 == 0x0c400b10:
        return bool(i & 0x20)
    if i & 0x0e000f00 == 0x0c000b00:
        return bool(i & 0x00400000) or (i & 0x01200000 != 0x01000000 and (i >> 12 & 15) + (i & 0xff) // 2 > 16)
    if i & 0x0f000f10 == 0x0e000b00:
        return bool(i & 0x00400020) or bool(i & 0x80 and i & 0x00b00000 != 0x00b00000)
    return i & 0x0fff0ed0 == 0x0ef70ac0


def bits(mask):
    return [k for k in range(32) if mask >> k & 1]


class Uses:
    """What uses.cc says about instructions."""

    def __init__(self, words):
        tool = f"{PROJECT}/build/neon/uses"
        if not os.path.exists(tool) or os.path.getmtime(tool) < max(os.path.getmtime(f"{NEON}/{f}") for f in ("uses.cc", "neon.h")):
            os.makedirs(os.path.dirname(tool), exist_ok=True)
            subprocess.run(["clang++", "-std=c++17", "-O1", "-w", "-o", f"{tool}.new{os.getpid()}", f"{NEON}/uses.cc"], check=True)
            os.replace(f"{tool}.new{os.getpid()}", tool)
        words = sorted(words)
        out = subprocess.run([tool], input="\n".join(f"{w:x}" for w in words), capture_output=True, text=True, check=True).stdout.split("\n")
        self.of, self.compares = {}, set()
        for w, line in zip(words, out):
            f = line.split()
            self.of[w] = (f[0] == "1", int(f[1], 16), int(f[2], 16), int(f[3], 16), int(f[4], 16), int(f[5]), int(f[6]))
            if f[7] == "1":
                self.compares.add(w)


def find_runs(code, words, uses, elf):
    """Lists of missing instructions that follow each other: (address, state, items). An item is an instruction in the ARM encoding, or such a one with its value for a load from the code."""
    runs, skipped = [], 0
    current, last = None, None
    for pc in sorted(code.insns):
        thumb, w, conditional = code.insns[pc]
        i = words.get(pc)
        item = None
        if i and wants(i):
            known, _, _, rr, wr, *_ = uses.of[i]
            if conditional or not known or any(pc + k in code.literals for k in (0, 2)):
                skipped += 1
            elif i & 0x0f3f0f00 == 0x0d1f0b00 and i >> 28 == 14 and i & 0x00200000 == 0:  # from the code itself
                at = ((pc + 4 & ~3) if thumb else pc + 8) + (1 if i >> 23 & 1 else -1) * (i & 0xff) * 4
                off = elf.offset(at)
                if off is not None and i >> 20 & 1:
                    item = (i, struct.unpack_from("<Q", elf.data, off)[0])
            elif wr & 0xa000 or rr & 0x8000:
                skipped += 1
            else:
                item = i
        if item is None:
            current = None
        elif current and last == pc - 4 and current[1] == thumb and pc not in code.leaders:
            current[2].append(item)
        else:
            current = [pc, thumb, [item]]
            runs.append(current)
        last = pc
    return runs, skipped


def pieces(items, plans, uses):
    """Cuts a run into parts: (first, last + 1, how). how is "same" for single instructions that go into the place of the old ones, "short" for those with short code, and "call" for those that need a compiled function."""
    out, k, n = [], 0, len(items)

    def regs(j):
        """doublewords read and written"""
        if isinstance(items[j], tuple):
            return 0, 1 << ((items[j][0] >> 18 & 16) | (items[j][0] >> 12 & 15))
        return uses.of[items[j]][1:3]
    hard = [j for j in range(n) if plans[j] is None]
    regions = []
    for j in hard:
        if regions and j < regions[-1][1] + 3 and j - regions[-1][0] < MAX_RUN:
            regions[-1][1] = j + 1
        else:
            regions.append([j, j + 1])
    for r in regions:  # what loads the operands and stores the results goes along: the values need not pass through the VFP unit
        low = max((q[1] for q in regions if q[1] <= r[0]), default=0)
        while r[0] > low and r[1] - r[0] < MAX_RUN and regs(r[0] - 1)[1] and any(regs(r[0] - 1)[1] & regs(j)[0] for j in range(*r)):
            r[0] -= 1
        high = min((q[0] for q in regions if q[0] >= r[1]), default=n)
        while r[1] < high and r[1] - r[0] < MAX_RUN and not regs(r[1])[1] and any(regs(r[1])[0] & regs(j)[1] for j in range(*r)):
            r[1] += 1
    at = 0
    for a, b in regions + [[n, n]]:
        while at < a:
            how = "same" if len(plans[at]) == 1 and isinstance(plans[at][0], int) else "short"
            if out and out[-1][2] == how:
                out[-1][1] = at + 1
            else:
                out.append([at, at + 1, how])
            at += 1
        if a < b:
            out.append([a, b, "call"])
            at = b
    return out


def describe(key, uses):
    """What a run needs from outside: (doublewords read, written, core registers read, written, kind of arithmetic). """
    rd = wd = rr = wr = real = 0
    for item in key:
        if isinstance(item, tuple):
            wd |= 1 << ((item[0] >> 18 & 16) | (item[0] >> 12 & 15))
            continue
        _, a, b, c, d, f, _ = uses.of[item]
        rd |= a & ~wd
        rr |= c & ~wr
        # a register that is written only in part is among those read
        wd |= b
        wr |= d
        real = max(real, f)
    return rd, wd, rr, wr, real


def pushed(rr, wr):
    """The core registers that a stub saves, where the code finds and changes them."""
    return sorted({0, 1, 2, 3, 12, 14} | set(bits((rr | wr) & 0x1fff)))


C_HEAD = """typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64; typedef int s32; typedef long long s64;
typedef u16 u16a __attribute__((aligned(1), may_alias)); typedef u32 u32a __attribute__((aligned(1), may_alias)); typedef u64 u64a __attribute__((aligned(1), may_alias));
static inline __attribute__((always_inline)) int peek(u32 at, int size, u64 *x) { *x = size == 1 ? *(u8 *)at : size == 2 ? *(u16a *)at : size == 4 ? *(u32a *)at : *(u64a *)at; return 0; }
static inline __attribute__((always_inline)) int poke(u32 at, int size, u64 x) { if (size == 1) *(u8 *)at = x; else if (size == 2) *(u16a *)at = x; else if (size == 4) *(u32a *)at = x; else *(u64a *)at = x; return 0; }
#define NEON_READ(at, size, x) peek(at, size, x)
#define NEON_WRITE(at, size, x) poke(at, size, x)
#define NEON_FAST
#define F ".fpu vfpv4-d16\\n"
#define two(op, a, b) ({ u32 o; asm volatile(F "vmov s0, %1\\nvmov s1, %2\\n" op ".f32 s0, s0, s1\\nvmov %0, s0" : "=r"(o) : "r"((u32)(a)), "r"((u32)(b))); o; })
#define nf_add(a, b) two("vadd", a, b)
#define nf_sub(a, b) two("vsub", a, b)
#define nf_mul(a, b) two("vmul", a, b)
#define nf_fma(d, a, b) ({ u32 o; asm volatile(F "vmov s0, %1\\nvmov s1, %2\\nvmov s2, %3\\nvfma.f32 s0, s1, s2\\nvmov %0, s0" : "=r"(o) : "r"((u32)(d)), "r"((u32)(a)), "r"((u32)(b))); o; })
#define compare(cond, a, b) ({ u32 o; asm volatile(F "vmov s0, %1\\nvmov s1, %2\\nvcmp.f32 s0, s1\\nvmrs APSR_nzcv, fpscr\\nmov %0, #0\\nit " cond "\\nmov" cond " %0, #1" : "=&r"(o) : "r"((u32)(a)), "r"((u32)(b)) : "cc"); o; })
#define nf_lt(a, b) compare("mi", a, b)
#define nf_le(a, b) compare("ls", a, b)
#define nf_eq(a, b) compare("eq", a, b)
#define one(op, a) ({ u32 o; asm volatile(F "vmov s0, %1\\n" op " s0, s0\\nvmov %0, s0" : "=r"(o) : "r"((u32)(a))); o; })
#define nf_from_int(a, sign, fraction) ({ u32 y = (sign) ? one("vcvt.f32.s32", a) : one("vcvt.f32.u32", a); (fraction) ? nf_mul(y, (u32)(127 - (fraction)) << 23) : y; })
#define nf_to_int(a, sign, fraction) ({ u32 y = (fraction) ? nf_mul(a, (u32)(127 + (fraction)) << 23) : (a); (sign) ? one("vcvt.s32.f32", y) : one("vcvt.u32.f32", y); })
#define NEON_VFP(b, text, s) asm volatile(F "vldmia %0, {d0-d2}\\n" text "\\nvstmia %0, {d0}" : : "r"(b) : "memory")
#include "neon.h"
"""


def c_body(name, key, uses):
    rd, wd, rr, wr, real = describe(key, uses)
    regs = pushed(rr, wr)
    scratch = {0: 0, 1: 0b11, 2: 0b111}[real]  # d0 to d2 are what the VFP operations work in
    out = [f"void {name}(u32 *sv) {{", "u64 d[32]; u32 r[16], qc = 0; struct neon_regs s = { d, r, &qc };"]
    upper = (rd | wd) >> 16
    low_in, low_out = (rd | scratch) & 0xffff, (wd | scratch) & 0xffff
    if upper:
        out.append('u64 *home; asm("mrc p15, 0, %0, c13, c0, 2" : "=r"(home));')
    for k in bits(low_in):
        out.append(f'asm volatile(F "vmov %Q0, %R0, d{k}" : "=r"(d[{k}]));')
    for k in bits(rd & 0xffff0000):
        out.append(f"d[{k}] = home[{k - 16}];")
    for k in bits(rr & 0x1fff):
        out.append(f"r[{k}] = sv[{regs.index(k)}];")
    if rr & 0x4000:
        out.append(f"r[14] = sv[{regs.index(14)}];")
    if rr & 0x2000:
        out.append(f"r[13] = (u32)(sv + {len(regs)});")
    for item in key:
        if isinstance(item, tuple):
            out.append(f"d[{(item[0] >> 18 & 16) | (item[0] >> 12 & 15)}] = 0x{item[1]:x}ull;")
        elif item in uses.compares:  # these comparisons are done by the VFP unit, whose flags the program may still need
            out.append(f'{{ u32 flags; asm volatile(F "vmrs %0, fpscr" : "=r"(flags)); neon_exec(&s, 0x{item:08x}); asm volatile(F "vmsr fpscr, %0" : : "r"(flags)); }}')
        else:
            out.append(f"neon_exec(&s, 0x{item:08x});")
    for k in bits(wd & 0xffff0000):
        out.append(f"home[{k - 16}] = d[{k}];")
    for k in bits(wr):
        out.append(f"sv[{regs.index(k)}] = r[{k}];")
    for k in bits(low_out):
        out.append(f'asm volatile(F "vmov d{k}, %Q0, %R0" : : "r"(d[{k}]));')
    out.append("}")
    return "\n".join(out)


# Without the last scheduler: it moves inline assembly whose result is not used past a copy into the same register (clang 19 and 23.1.7).
FLAGS = ["-mllvm", "-post-RA-scheduler=0", "--target=armv7a-none-eabi", "-mcpu=cortex-a5", "-mthumb", "-mfloat-abi=soft", "-O2", "-ffreestanding", "-fno-builtin", "-fomit-frame-pointer", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
         "-fno-jump-tables", "-fno-stack-protector", "-munaligned-access", "-mno-implicit-float", "-ffunction-sections", "-w",
         "-fwrapv",  # neon.h adds numbers with a sign, too: without this the compiler makes (x + x) >> 63 from VADD.I64 and VSHR.S64 to x >> 63
         f"-I{NEON}"]


def compile_bodies(keys, uses, base, folder):
    """Compiles a function for each key and links them at base. Returns the code, and for each key its address and whether it changes the flags."""
    parts = max(1, len(keys) // 60 + 1)
    kept, objects = f"{PROJECT}/build/neon/objects", []
    os.makedirs(kept, exist_ok=True)
    named = [(hashlib.sha256(repr(k).encode()).digest(), n) for n, k in enumerate(keys)]
    buckets = [[] for _ in range(parts)]
    for digest, n in named:
        buckets[int.from_bytes(digest[:4], "little") % parts].append((digest.hex()[:24], n))
    symbol = {n: f"run_{digest.hex()[:24]}" for digest, n in named}
    with open(f"{NEON}/neon.h", "rb") as f:
        common = repr((CLANG, FLAGS)).encode() + f.read()

    def part(bucket):
        """Compiles some of the functions, or takes them from an earlier time: a change of this program or of another part of the file does not matter to them."""
        source = C_HEAD + "\n".join(c_body(symbol[n], keys[n], uses) for _, n in sorted(bucket))
        target = f"{kept}/{hashlib.sha256(common + source.encode()).hexdigest()}.o"
        if not os.path.exists(target):
            subprocess.run([CLANG, *FLAGS, "-x", "c", "-c", "-", "-o", f"{target}.{os.getpid()}"], input=source, text=True, check=True)
            os.replace(f"{target}.{os.getpid()}", target)
        return target
    with ThreadPoolExecutor(THREADS) as pool:
        objects = list(pool.map(part, filter(None, buckets)))
    builtins = f"{PROJECT}/vendor/alpine/sysroot/usr/lib/llvm23/lib/clang/23/lib/armv7-alpine-linux-musleabihf/libclang_rt.builtins-armhf.a"
    with open(f"{folder}/link.ld", "w") as f:
        f.write(f"SECTIONS {{ . = 0x{base:x}; .text : {{ *(.text .text.*) *(.rodata .rodata.*) }} /DISCARD/ : {{ *(.ARM.*) *(.comment) *(.note*) *(.eh_frame*) }} }}")
    subprocess.run(["ld.lld", "-T", f"{folder}/link.ld", "-e", "0", "--no-warn-mismatch", "-o", f"{folder}/all.elf", *objects, builtins], check=True)
    linked = Elf(open(f"{folder}/all.elf", "rb").read())
    listing = subprocess.run(["llvm-objdump", "-d", "--triple=thumbv7a", "--mattr=+vfp4", "--no-show-raw-insn", "--no-leading-addr", f"{folder}/all.elf"], capture_output=True, text=True, check=True, env={**os.environ, "DEBUGINFOD_URLS": ""}).stdout
    sets, name = {}, None
    calls = {}
    changes = re.compile(r"^\s+(cmp|cmn|tst|teq|vmrs|<unknown>|q\w+|[su]sat\w*|sml[as]\w+|smu[as]d\w*|[a-z]+s)(\.w|\.n)?(\s|$)")
    for line in listing.split("\n"):
        m = re.match(r"^<(.+)>:", line)
        if m:
            name = m[1]
            sets[name], calls[name] = False, set()
        elif name:
            m = changes.match(line)
            if m and m[1] not in ("vmls", "vfms", "vnmls", "vabs", "mls", "bls", "vfnms"):
                sets[name] = True
            m = re.search(r"\bb(?:lx?)?(?:\.w)?\s.*<([^+>]+)", line)
            if m:
                calls[name].add(m[1])
    for n in sets:
        if any(sets.get(c, True) for c in calls[n]):
            sets[n] = True
    symbols = {}
    for line in subprocess.run(["llvm-nm", f"{folder}/all.elf"], capture_output=True, text=True, check=True).stdout.split("\n"):
        f = line.split()
        if len(f) == 3 and f[2].startswith("run_"):
            symbols[f[2]] = int(f[0], 16)
    load = next(p for p in linked.loads if p[2] <= min(symbols.values()) < p[2] + p[4])
    pad = load[2] - base  # negative if the linker put its headers in front
    blob = b"\0" * pad + linked.data[load[1] + max(0, -pad):load[1] + load[4]]
    for name, at in symbols.items():
        assert blob[(at & ~1) - base:][:2] == linked.data[linked.offset(at & ~1):][:2], name
    return blob, [(symbols[symbol[n]] & ~1, sets[symbol[n]]) for n in range(len(keys))]


def kind(code, pc):
    """What a jump is: "call", "jump", "return", "away" (to an address in a register) or "lost" (nobody knows where)."""
    thumb, w, _ = code.insns[pc]
    if thumb and w is None:
        h = code.half(pc)
        if h & 0xff80 == 0x4780:
            return "call"
        if h & 0xff80 == 0x4700:
            return "return" if h >> 3 & 15 == 14 else "away"
        return "return" if h & 0xff00 == 0xbd00 or h == 0x46f7 else "jump" if pc in code.jumps and code.jumps[pc][0] else "jump" if h & 0xff00 in (0xde00, 0xdf00) else "lost"
    if thumb:
        if w & 0xf8008000 == 0xf0008000:
            return "call" if w & 0xc000 == 0xc000 else "jump"
        if w & 0xfff0ffe0 == 0xe8d0f000:
            return "lost" if pc in code.lost or not code.jumps[pc][0] else "jump"
        if w & 0xfe508000 == 0xe8108000 or w & 0xffff0fff == 0xf85d0b04:  # pop
            return "return"
        return "away" if w & 0xff70f000 == 0xf850f000 and w >> 16 & 15 != 15 else "lost"
    if w >> 28 == 15 or w & 0x0f000000 == 0x0b000000 or w & 0x0ffffff0 == 0x012fff30:
        return "call"
    if w & 0x0e000000 == 0x0a000000 or w & 0x0ff000f0 == 0x07f000f0:  # the second one is UDF, which ends the program
        return "jump"
    if w & 0x0ffffff0 == 0x012fff10:
        return "return" if w & 15 == 14 else "away"
    if w & 0x0e108000 == 0x08108000 or w & 0x0fff0fff == 0x049d0004 or w & 0x0fffffff == 0x01a0f00e:
        return "return"
    return "lost"


def tables(code):
    """Walks also through what comes behind a tbb or tbh when the code does not say how long its table is. The table ends at the latest where the nearest target begins."""
    done = set()
    while True:
        new = {pc for pc in code.jumps if pc not in done and code.insns[pc][0] and (code.insns[pc][1] or 0) & 0xffffffe0 == 0xe8dff000 and kind(code, pc) == "lost"}
        if not new:
            return
        done |= new
        for pc in new:
            size, at, first, found = 2 if code.insns[pc][1] & 16 else 1, pc + 4, pc + 1024, set()
            while at < first and code.elf.offset(at) is not None:
                o = code.elf.offset(at)
                entry = int.from_bytes(code.d[o:o + size], "little")
                if not entry and at + size == first:
                    at += size  # fills up to an even address
                    break
                found.add(pc + 4 + 2 * entry)
                first, at = min(first, *found), at + size
            if all(code.elf.in_text(t) and t >= at for t in found):
                code.literal(pc + 4, at - pc - 4)
                code.follow({(t, 1) for t in found})
                code.jumps[pc] = sorted(found), True
                code.lost.discard(pc)


def sealed(elf, code):
    """BoringSSL stops the program at its start if the checksum of its own code is wrong. Google's build writes the checksum into the finished library, so a changed library needs a new one.
    Returns the limits of the code and of the constants that it covers, and the place of the checksum. They are among the addresses that the check uses: the right ones give the checksum in the file."""
    text = elf.data.find(b"FIPS integrity test\0")
    if text < 0:
        return None
    text, uses = elf.address(text), {}
    for pc, (thumb, w, _) in code.insns.items():
        if not thumb or w is not None or code.half(pc) & 0xf800 != 0x4800:
            continue
        h, value = code.half(pc), code.word((pc + 4 & ~3) + (code.half(pc) & 0xff) * 4)
        for at in range(pc + 2, pc + 24, 2):  # add rX, pc
            if at in code.insns and code.insns[at][1] is None and code.half(at) == (0x4478 | h >> 8 & 7):
                uses[pc] = value + at + 4 & 0xffffffff
                break
    for ref in [pc for pc, a in uses.items() if a == text]:
        found = set()
        for pc, a in uses.items():
            if -0x800 < pc - ref < 0x200 and elf.offset(a) is not None:
                found.update((a, struct.unpack_from("<I", elf.data, elf.offset(a) & ~3)[0]))
        inside = sorted(a & ~1 for a in found if elf.in_text(a & ~1))
        outside = sorted(a for a in found if not elf.in_text(a) and elf.offset(a) is not None)
        cut = lambda a, b: struct.pack("<Q", b - a) + elf.data[elf.offset(a):elf.offset(a) + b - a]
        for k, a in enumerate(inside):
            for b in inside[k + 1:]:
                first = hmac.new(bytes(64), cut(a, b), hashlib.sha256)
                for n, c in enumerate(outside):
                    for d in outside[n + 1:]:
                        if elf.offset(d) - elf.offset(c) != d - c:
                            continue
                        both = first.copy()
                        both.update(cut(c, d))
                        place = elf.data.find(both.digest())
                        if place >= 0:
                            return a, b, c, d, place
    raise ValueError("this library checks its own code, but the checksum was not found")


def resealed(elf, code, out):
    """Write the new checksum into out, which is the file elf with other instructions, if it needs one."""
    seal = sealed(elf, code)
    if seal:
        a, b, c, d, place = seal
        cut = lambda a, b: struct.pack("<Q", b - a) + bytes(out[elf.offset(a):elf.offset(a) + b - a])
        out[place:place + 32] = hmac.new(bytes(64), cut(a, b) + cut(c, d), hashlib.sha256).digest()
    return seal is not None


def thumb_branch(at, to, link=False):
    off = to - (at + 4)
    if not -(1 << 24) <= off < 1 << 24:
        raise ValueError("too far for a Thumb branch")
    s = off >> 24 & 1
    j1, j2 = 1 ^ (off >> 23 & 1) ^ s, 1 ^ (off >> 22 & 1) ^ s
    return struct.pack("<HH", 0xf000 | s << 10 | off >> 12 & 0x3ff, (0xd000 if link else 0x9000) | j1 << 13 | j2 << 11 | off >> 1 & 0x7ff)


def arm_branch(at, to):
    off = to - (at + 8)
    if not -(1 << 25) <= off < 1 << 25:
        raise ValueError("too far for an ARM branch")
    return struct.pack("<I", 0xea000000 | off >> 2 & 0xffffff)


def call(at, thumb, regs, body, flags):
    """Calls the compiled code of a run and leaves all registers as they were, except for its results."""
    mask = sum(1 << r for r in regs)
    if thumb:
        t = lambda w: struct.pack("<HH", w >> 16, w & 0xffff)
        code = t(0xe92d0000 | mask)
        code += t(0xf3ef8100) + struct.pack("<HH", 0xb406, 0xa802) if flags else struct.pack("<H", 0x4668)  # mrs r1, apsr; push {r1, r2}; add r0, sp, #8, or mov r0, sp
        code += thumb_branch(at + len(code), body, link=True)
        if flags:
            code += struct.pack("<H", 0xbc06) + t(0xf3818800)  # pop {r1, r2}; msr apsr_nzcvq, r1
        code += t(0xe8bd0000 | mask)
        return code
    w = lambda *words: struct.pack(f"<{len(words)}I", *words)
    code = w(0xe92d0000 | mask) + (w(0xe10f1000, 0xe92d0006, 0xe28d0008) if flags else w(0xe1a0000d))
    off = body - (at + len(code) + 8)
    code += w(0xfa000000 | (off >> 1 & 1) << 24 | off >> 2 & 0xffffff)
    if flags:
        code += w(0xe8bd0006, 0xe128f001)
    return code + w(0xe8bd0000 | mask)


def extended(out, headers, base, blob):
    """The file with one more segment of code at the address base. The segment begins with room for the program headers."""
    out += b"\0" * (-len(out) % 4096)
    if base - len(out) < 1 << 20:
        out += b"\0" * (base - len(out))  # Android's linker looks for its own program headers in memory where they are in the file
    place, header = len(out), 32 * (len(headers) + 1)
    for h in headers:
        if h[0] == 6:
            h[1], h[2], h[3], h[4], h[5] = place, base, base, header, header
    last = max(k for k, h in enumerate(headers) if h[0] == 1)
    headers.insert(last + 1, [1, place, base, base, len(blob), len(blob), 5, 4096])
    out += b"".join(struct.pack("<8I", *h) for h in headers) + blob[header:]
    struct.pack_into("<I", out, 28, place)
    struct.pack_into("<H", out, 44, len(headers))
    return out


def translate(data, extra=(), report=print):
    elf = Elf(data)
    if len(elf.text) == 0:
        return None
    code = Code(elf)
    seeds = elf.seeds()
    code.follow([(elf.address(off), t) for off, t in extra if elf.address(off) is not None], jumps=False)
    code.follow(seeds)
    # What is only found behind a table of unknown length stays as it is. But it says which addresses hold data, and who jumps where: the walk above goes on behind a function that never returns.
    seen = set(code.insns)
    tables(code)
    wrong = code.overlaps()
    doubtful = code.around(wrong + [pc for off, t in extra if t and (pc := elf.address(off)) is not None and pc not in code.conditions and code.behind_it(pc)])
    words = {}  # the missing instructions
    for pc, (thumb, w, _) in code.insns.items():
        i = 0 if w is None else from_thumb(w) if thumb else w
        if i and wants(i) and pc in seen:
            words[pc] = i
    if not words:
        return None
    out, uses = bytearray(data), Uses(set(words.values()))
    runs, skipped = find_runs(code, words, uses, elf)
    skipped += sum(len(k) for a, _, k in runs if a in doubtful)
    runs = [r for r in runs if r[0] not in doubtful]
    stubs, keys, counts = [], {}, collections.Counter()
    for pc, thumb, items in runs:
        plans = [direct.plan(i) if isinstance(i, int) and uses.of[i][1] >> 16 == 0 == uses.of[i][2] >> 16 else None for i in items]
        short = lambda a, b: direct.code([x for j in range(a, b) for x in plans[j]], thumb)
        cut = pieces(items, plans, uses)
        for a, b, how in cut:
            if how == "short" and short(a, b) is None:
                plans[a:b] = [None] * (b - a)
        cut = pieces(items, plans, uses)
        while cut and cut[0][2] == "same" or cut and cut[-1][2] == "same":
            a, b, _ = cut.pop(0 if cut[0][2] == "same" else -1)
            for j in range(a, b):
                at = elf.offset(pc + 4 * j)
                out[at:at + 4] = direct.pack(plans[j][0], thumb)
            counts["same"] += b - a
        if not cut:
            continue
        first, last, parts = cut[0][0], cut[-1][1], []
        for a, b, how in cut:
            if how == "call":
                key = tuple(items[a:b])
                keys.setdefault(key, len(keys))
                parts.append(key)
            elif parts and isinstance(parts[-1], bytes):
                parts[-1] = short(parts_from, b)
            else:
                parts_from = a
                parts.append(short(a, b))
            counts[how] += b - a
        stubs.append((pc + 4 * first, pc + 4 * last, thumb, parts))
    listed = list(keys)
    end = max(p[2] + p[5] for p in elf.loads)
    base = max(end, len(data)) + 0xfff & ~0xfff
    header = 32 * (elf.phnum + 1)
    blob, bodies = b"", []
    if keys:
        with tempfile.TemporaryDirectory(prefix="neon") as folder:
            blob, bodies = compile_bodies(listed, uses, base + header, folder)
    blob = b"\0" * header + blob
    blob += b"\0" * (-len(blob) % 4)
    made, at = [], base + len(blob)
    for pc, back, thumb, parts in stubs:
        s = b""
        for p in parts:
            if isinstance(p, bytes):
                s += p
            else:
                _, _, rr, wr, _ = describe(p, uses)
                s += call(at + len(s), thumb, pushed(rr, wr), *bodies[keys[p]])
        s += thumb_branch(at + len(s), back) if thumb else arm_branch(at + len(s), back)
        s += b"\0" * (-len(s) % 4)
        out[elf.offset(pc):elf.offset(pc) + 4] = thumb_branch(pc, at) if thumb else arm_branch(pc, at)
        made.append(s)
        at += len(s)
    seal = resealed(elf, code, out)
    blob += b"".join(made)
    headers = [list(struct.unpack_from("<8I", data, elf.phoff + 32 * k)) for k in range(elf.phnum)]
    if made:
        out = extended(out, headers, base, blob)
    report(f"{len(code.insns)} instructions reached, {len(words)} missing ones: {counts['same']} got another instruction, {counts['short']} short code, {counts['call']} a function ({len(keys)} different), {skipped} left to the kernel, "
           f"{len(blob) >> 10} KB added{', new checksum of its code' if seal else ''}{f', nothing changed around {len(wrong)} contradictions' if wrong else ''}")
    return bytes(out)


if __name__ == "__main__":
    extra = []
    if "--seeds" in sys.argv:
        for line in open(sys.argv[sys.argv.index("--seeds") + 1]):
            f = line.split()
            extra.append((int(f[0], 16), int(f[1] == "t")))
    source, target = sys.argv[1:3]
    result = translate(open(source, "rb").read(), extra)
    if result is None:
        sys.exit("nothing to translate")
    with open(target, "wb") as f:
        f.write(result)
    os.chmod(target, os.stat(source).st_mode)
