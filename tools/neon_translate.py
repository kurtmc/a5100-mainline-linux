#!/usr/bin/env python3
"""Replace the NEON instructions in an ARM program or library by code for a processor without NEON.

neon_translate.py IN OUT [--seeds FILE] [--report]

1. Follow the program from places that are code for certain (entry points, exported functions, pointers to Thumb functions in the data, and FILE: places where the kernel
   caught an instruction, one "OFFSET t|a" each), so that no data is taken for instructions. What this does not reach stays as it is, and the kernel emulates it.
2. Collect runs of missing instructions that follow each other and that nothing jumps into.
3. Let the compiler turn neon.h into code for each different run.
4. Put a jump over the first instruction of each run, to a stub that saves the registers, calls that code, and jumps back behind the run.
The stubs and the code are in a new segment at the end of the file. The upper registers are where TPIDRURW points: see mainline/neon/neon_emulate.c."""
import glob, os, re, struct, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(HERE)
NEON = f"{PROJECT}/mainline/neon"
MAX_RUN = 16
# The compiler of the Android NDK, if there is one: clang 23.1.7 makes wrong code for ARM now and then, which neon_translate_test.py finds.
CLANG = next(iter(sorted(glob.glob(os.path.expanduser("~/Android/Sdk/ndk/*/toolchains/llvm/prebuilt/linux-x86_64/bin/clang")), reverse=True)), "clang")


def sext(v, bits):
    return (v & (1 << (bits - 1)) - 1) - (v & 1 << (bits - 1))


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
        self.text = []
        if self.shoff and self.shnum:
            names = struct.unpack_from("<10I", data, self.shoff + 40 * struct.unpack_from("<H", data, 50)[0])
            for k in range(self.shnum):
                name, kind, flags, va, off, size, *_ = struct.unpack_from("<10I", data, self.shoff + 40 * k)
                name = data[names[4] + name:data.index(b"\0", names[4] + name)]
                if kind == 1 and flags & 4 and name not in (b".plt", b".iplt"):
                    self.text.append((va, va + size))
        if not self.text:
            self.text = [(p[2], p[2] + p[4]) for p in self.loads if p[6] & 1]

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
            if self.in_text(v & ~1) and (v & 1 or not v & 2):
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
        if 6 in d:  # symbols: no count is given, but the strings follow them
            at, end = self.offset(d[6]), self.offset(d.get(5, 0)) or 0
            if end <= at:
                end = len(self.data)
            while at + 16 <= end:
                _, value, _, info, _, section = struct.unpack_from("<IIIBBH", self.data, at)
                if info & 15 == 2 and section:
                    add(value)
                at += 16
        # Pointers to Thumb functions in the writable data, such as tables of virtual functions. Their lowest bit is set, as in few other values that lie in the code.
        for _, off, va, _, size, _, flags, _ in self.loads:
            if flags & 2:
                for (v,) in struct.iter_unpack("<I", self.data[off:off + (size & ~3)]):
                    if v & 1 and self.in_text(v):
                        add(v)
        return found


class Code:
    """Follows the flow of a program."""

    def __init__(self, elf):
        self.elf, self.d = elf, elf.data
        self.insns, self.leaders, self.literals = {}, set(), set()  # address -> (state, word or None, in an IT block)

    def half(self, va):
        return struct.unpack_from("<H", self.d, self.elf.offset(va))[0]

    def word(self, va):
        return struct.unpack_from("<I", self.d, self.elf.offset(va))[0]

    def literal(self, va, size):
        self.literals.update(range(va & ~1, va + size, 2))

    def follow(self, seeds):
        todo = list(seeds)
        self.leaders.update(a for a, _ in seeds)
        while todo:
            pc, thumb = todo.pop()
            conditional = 0
            while self.elf.in_text(pc) and pc not in self.insns and pc not in self.literals:
                step = self.thumb if thumb else self.arm
                size, word, goes, stops, block = step(pc)
                self.insns[pc] = (thumb, word, conditional > 0)
                for target, state in goes:
                    if self.elf.in_text(target) and not (state == 0 and target & 3):
                        self.leaders.add(target)
                        if target not in self.insns:
                            todo.append((target, state))
                if stops and not conditional:
                    break
                conditional = block or max(conditional - 1, 0)
                pc += size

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
            if h & 0xf800 == 0x4800:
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
                at, end, wide = pc + 4, pc + 4 + 0x40000, w >> 4 & 1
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
        return 4, w, [], stops and always, 0


def from_thumb(w):
    """As neon_from_thumb() in neon.h."""
    if w & 0xef000000 == 0xef000000:
        return 0xf2000000 | (w >> 28 & 1) << 24 | w & 0xffffff
    if w & 0xff100000 == 0xf9000000:
        return 0xf4000000 | w & 0xffffff
    if w & 0xfe000e00 == 0xec000a00 or w & 0xff000e00 == 0xee000a00:
        return w
    return 0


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


def find_runs(code, uses, elf):
    """Lists of (address, state, key): key is a tuple of instructions in the ARM encoding, with the value for a load from the code."""
    runs, skipped = [], 0
    current, last = None, None
    for pc in sorted(code.insns):
        thumb, w, conditional = code.insns[pc]
        i = 0 if w is None else from_thumb(w) if thumb else w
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
        elif current and last == pc - 4 and current[1] == thumb and pc not in code.leaders and len(current[2]) < MAX_RUN:
            current[2].append(item)
        else:
            current = [pc, thumb, [item]]
            runs.append(current)
        last = pc
    return [(a, t, tuple(k)) for a, t, k in runs], skipped


def describe(key, uses):
    """What a run needs from outside: (doublewords read, written, core registers read, written, kind of arithmetic)."""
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
         "-fno-jump-tables", "-fno-stack-protector", "-munaligned-access", "-mno-implicit-float", "-ffunction-sections", "-w", f"-I{NEON}"]


def compile_bodies(keys, uses, base, folder):
    """Compiles a function for each key and links them at base. Returns the code, and for each key its address and whether it changes the flags."""
    parts = max(1, min(24, len(keys) // 40 + 1))
    def part(n):
        source = f"{folder}/{n}.c"
        with open(source, "w") as f:
            f.write(C_HEAD + "\n".join(c_body(f"run_{k}", keys[k], uses) for k in range(n, len(keys), parts)))
        subprocess.run([CLANG, *FLAGS, "-c", source, "-o", f"{folder}/{n}.o"], check=True)
    with ThreadPoolExecutor(24) as pool:
        list(pool.map(part, range(parts)))
    builtins = f"{PROJECT}/vendor/alpine/sysroot/usr/lib/llvm23/lib/clang/23/lib/armv7-alpine-linux-musleabihf/libclang_rt.builtins-armhf.a"
    with open(f"{folder}/link.ld", "w") as f:
        f.write(f"SECTIONS {{ . = 0x{base:x}; .text : {{ *(.text .text.*) *(.rodata .rodata.*) }} /DISCARD/ : {{ *(.ARM.*) *(.comment) *(.note*) *(.eh_frame*) }} }}")
    subprocess.run(["ld.lld", "-T", f"{folder}/link.ld", "-e", "0", "--no-warn-mismatch", "-o", f"{folder}/all.elf", *[f"{folder}/{n}.o" for n in range(parts)], builtins], check=True)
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
    load = max(linked.loads, key=lambda p: p[4])
    blob = linked.data[load[1]:load[1] + load[4]]
    pad = load[2] - base
    return b"\0" * pad + blob, [(symbols[f"run_{k}"] & ~1, sets[f"run_{k}"]) for k in range(len(keys))]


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


def stub(at, back, thumb, regs, body, flags):
    mask = sum(1 << r for r in regs)
    if thumb:
        t = lambda w: struct.pack("<HH", w >> 16, w & 0xffff)
        code = t(0xe92d0000 | mask)
        code += t(0xf3ef8100) + struct.pack("<HH", 0xb406, 0xa802) if flags else struct.pack("<H", 0x4668)  # mrs r1, apsr; push {r1, r2}; add r0, sp, #8, or mov r0, sp
        code += thumb_branch(at + len(code), body, link=True)
        if flags:
            code += struct.pack("<H", 0xbc06) + t(0xf3818800)  # pop {r1, r2}; msr apsr_nzcvq, r1
        code += t(0xe8bd0000 | mask)
        return code + thumb_branch(at + len(code), back)
    w = lambda *words: struct.pack(f"<{len(words)}I", *words)
    code = w(0xe92d0000 | mask) + (w(0xe10f1000, 0xe92d0006, 0xe28d0008) if flags else w(0xe1a0000d))
    off = body - (at + len(code) + 8)
    code += w(0xfa000000 | (off >> 1 & 1) << 24 | off >> 2 & 0xffffff)
    if flags:
        code += w(0xe8bd0006, 0xe128f001)
    code += w(0xe8bd0000 | mask)
    return code + arm_branch(at + len(code), back)


def translate(data, extra=(), report=print):
    elf = Elf(data)
    if len(elf.text) == 0:
        return None
    code = Code(elf)
    seeds = elf.seeds()
    code.follow([(elf.address(off), t) for off, t in extra if elf.address(off) is not None])
    code.follow(seeds)
    words = set()
    for thumb, w, _ in code.insns.values():
        i = 0 if w is None else from_thumb(w) if thumb else w
        if i and wants(i):
            words.add(i)
    if not words:
        return None
    uses = Uses(words)
    runs, skipped = find_runs(code, uses, elf)
    if not runs:
        return None
    keys = sorted({k for _, _, k in runs}, key=repr)
    number = {k: n for n, k in enumerate(keys)}
    end = max(p[2] + p[5] for p in elf.loads)
    base = (end + 0xfff) & ~0xfff
    header = 32 * (elf.phnum + 1)
    with tempfile.TemporaryDirectory(prefix="neon") as folder:
        blob, bodies = compile_bodies(keys, uses, base + header, folder)
    blob = b"\0" * header + blob
    blob += b"\0" * (-len(blob) % 4)
    out, stubs, at = bytearray(data), [], base + len(blob)
    for pc, thumb, key in runs:
        _, _, rr, wr, _ = describe(key, uses)
        body, flags = bodies[number[key]]
        s = stub(at, pc + 4 * len(key), thumb, pushed(rr, wr), body, flags)
        s += b"\0" * (-len(s) % 4)
        out[elf.offset(pc):elf.offset(pc) + 4] = thumb_branch(pc, at) if thumb else arm_branch(pc, at)
        stubs.append(s)
        at += len(s)
    blob += b"".join(stubs)
    out += b"\0" * (-len(out) % 4096)
    place = len(out)
    headers = [list(struct.unpack_from("<8I", data, elf.phoff + 32 * k)) for k in range(elf.phnum)]
    for h in headers:
        if h[0] == 6:
            h[1], h[2], h[3], h[4], h[5] = place, base, base, header, header
    last = max(k for k, h in enumerate(headers) if h[0] == 1)
    headers.insert(last + 1, [1, place, base, base, len(blob), len(blob), 5, 4096])
    out += b"".join(struct.pack("<8I", *h) for h in headers) + blob[header:]
    struct.pack_into("<I", out, 28, place)
    struct.pack_into("<H", out, 44, len(headers))
    report(f"{len(code.insns)} instructions reached, {len(runs)} runs of {sum(len(k) for _, _, k in runs)} missing ones, {len(keys)} different, {skipped} left to the kernel, {len(blob) >> 10} KB added")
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
