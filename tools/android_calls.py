#!/usr/bin/env python3
"""Let calls inside a library go straight to its own functions: android_calls.py IN OUT ROOT.. (the files of all images below ROOT). android_calls.py test LIBRARY ROOT.. looks at every changed instruction.

A call of a function that other libraries may see goes through a table (.plt), also when the function is in the same library, because another one could bring a function of the same name that comes first.
That costs 3 instructions and a look at a word far away. Here such calls go straight to the function when nothing else in any of the images has one of that name."""
import collections, os, re, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_hooks, neon_translate as nt

# Made to be replaced, also by what an app may bring.
REPLACEABLE = {"malloc", "free", "calloc", "realloc", "memalign", "posix_memalign", "aligned_alloc", "malloc_usable_size", "valloc", "pvalloc"}
# Never in one process with the libraries of the system: the tools that look for errors, and the libraries for hardware parts of older Android versions.
APART = re.compile(r"/libclang_rt\.|/com\.android\.vndk\.v\d+/")


def symbols(elf):
    """[(name, value, type, does this library define it)] of the table that the linker reads, by number, as far as the relocations and the hash tables need it."""
    d = elf.dynamic
    if not (6 in d and 5 in d and elf.offset(d[6]) is not None):
        return []
    at, strings, data = elf.offset(d[6]), elf.offset(d[5]), elf.data
    if 4 in d:  # DT_HASH says how many there are
        count = struct.unpack_from("<I", data, elf.offset(d[4]) + 4)[0]
    else:
        ends = [elf.offset(d[t]) for t in (5, 0x6ffffef5, 0x6ffffff0, 0x6ffffffc, 0x6ffffffe, 17, 23, 0x6000000f, 0x6fffe000) if t in d]
        count = (min((e for e in ends if e and e > at), default=at) - at) // 16
    out = []
    for k in range(count):
        name, value, _, info, _, section = struct.unpack_from("<IIIBBH", data, at + 16 * k)
        out.append((bytes(data[strings + name:data.index(b"\0", strings + name)]).decode("latin1"), value, info & 15, section != 0 and info >> 4 != 0))
    return out


def shared(roots):
    """The names that more than one file below these folders defines. Two files with the same name count as the same library.
    The folders must hold all images: programs of the vendor image load libraries of the system image, and what a program defines comes first."""
    who = collections.defaultdict(set)
    for root in roots:
        for folder, _, files in os.walk(root):
            for name in files:
                path = os.path.join(folder, name)
                if os.path.islink(path) or name.endswith((".odex", ".oat", ".art", ".vdex")) or APART.search(path):
                    continue
                with open(path, "rb") as f:
                    if f.read(6) != b"\x7fELF\x01\x01":
                        continue
                    f.seek(0)
                    data = f.read()
                try:
                    for symbol, _, kind, defined in symbols(nt.Elf(data)):
                        if defined:
                            who[symbol].add(name)
                except ValueError:  # for another processor
                    pass
    return {n for n, files in who.items() if len(files) > 1}


def patched(data, others, report=print):
    """The file with direct calls. others: what shared() says about the image."""
    elf = nt.Elf(data)
    d = elf.dynamic
    if not (elf.plt and 23 in d and 2 in d):
        return data
    named, own = symbols(elf), {}
    for k in range(d[2] // 8):
        _, info = struct.unpack_from("<II", data, elf.offset(d[23]) + 8 * k)
        if info & 0xff != 22 or info >> 8 >= len(named):
            continue
        name, value, kind, defined = named[info >> 8]
        if defined and kind == 2 and name not in others and name not in REPLACEABLE and not name.startswith(("_Zn", "_Zd")) and elf.in_text(value & ~1):  # _Znwj and _ZdlPv: new and delete
            own[entry(elf, k)] = value
    out, code, n = bytearray(data), nt.Code(elf), 0
    if not own:
        return data
    code.follow(elf.seeds())
    for pc, (thumb, word, _) in code.insns.items():
        if word is None:
            continue
        if thumb and word & 0xfbf08f00 == 0xf2400c00:
            new = far(pc, data[elf.offset(pc):elf.offset(pc) + 12], own)
        else:
            to = own.get(next(iter(code.jumps.get(pc, ((),))[0]), None))
            new = to is not None and direct(pc, thumb, word, to)
        if new:
            out[elf.offset(pc):elf.offset(pc) + len(new)] = new
            n += 1
    report(f"{n} calls go straight to functions of the same library")
    return bytes(out)


def entry(elf, k):
    """Where the jump for relocation k is. The first 32 bytes find the function when it is called for the first time."""
    return elf.plt + 32 + 16 * k


def direct(pc, thumb, word, to):
    """The new instruction in place of the call at pc, or None when there is none that can do it."""
    try:
        if thumb:
            return android_hooks.call(pc, to) if word & 0xf800d001 == 0xf000c000 else None  # blx, as .plt is ARM code
        if word & 0x0e000000 == 0x0a000000 and not to & 1:  # b or bl, also with a condition
            return struct.pack("<I", word & 0xff000000 | struct.unpack("<I", nt.arm_branch(pc, to))[0] & 0xffffff)
        if word >> 24 == 0xeb:
            off = (to & ~1) - (pc + 8)
            return struct.pack("<I", 0xfa000000 | (off >> 1 & 1) << 24 | off >> 2 & 0xffffff) if -(1 << 25) <= off < 1 << 25 else None  # blx
    except ValueError:
        pass
    return None


def far(pc, code, own):
    """The linker's own piece of code for a Thumb jump to .plt: movw ip, #a; movt ip, #b; add ip, pc; bx ip."""
    w = struct.unpack("<HHHHHH", code)
    if w[2] & 0xfbf0 != 0xf2c0 or w[3] & 0x8f00 != 0x0c00 or w[4:] != (0x44fc, 0x4760):
        return None
    half = lambda a, b: (a & 15) << 12 | (a >> 10 & 1) << 11 | (b >> 12 & 7) << 8 | b & 255
    to = own.get((half(w[0], w[1]) | half(w[2], w[3]) << 16) + pc + 12 & 0xffffffff)
    if to is None:
        return None
    if to & 1 and -(1 << 24) <= (to & ~1) - pc - 4 < 1 << 24:
        return nt.thumb_branch(pc, to & ~1)
    off, new = to - pc - 12 & 0xffffffff, b""
    for op, v in (0xf240, off & 0xffff), (0xf2c0, off >> 16):
        new += struct.pack("<HH", op | v >> 12 | (v >> 11 & 1) << 10, (v >> 8 & 7) << 12 | 0x0c00 | v & 255)
    return new


def test(path, others):
    """Every changed instruction, as another program reads it: a jump to the .plt entry of a function has become one to the function."""
    data = open(path, "rb").read()
    result, elf, right, places = patched(data, others), nt.Elf(data), set(), set()
    if len(data) != len(result):
        sys.exit("another size")
    values = {name: value & ~1 for name, value, _, defined in symbols(elf) if defined}
    condition = "((?:eq|ne|hs|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le)?)"
    changed = {elf.address(k) for k in range(len(data)) if data[k] != result[k]}
    table = {}

    def goal(said, at):
        m = re.search(r"0x([0-9a-f]+) <([^>]*)>", said[at][1])
        return m and (int(m[1], 16), m[2])

    def far_goal(said, at):
        a, b = (re.fullmatch(r"r12, #0x([0-9a-f]+)", said.get(x, ("", ""))[1].split("@")[0].strip()) for x in (at, at + 4))
        return a and b and said[at][0] == "movw" and said[at + 4][0] == "movt" and (int(a[1], 16) | int(b[1], 16) << 16) + at + 12 & 0xffffffff

    def compare(kind, part=()):
        old, new = {}, {}
        for f, said in ((path, old), (f"{t}/new", new)):
            for line in subprocess.run(["llvm-objdump", "-d", f"--triple={kind}", "--no-show-raw-insn", *part, f], capture_output=True, text=True, check=True).stdout.splitlines():
                m = re.match(r"\s*([0-9a-f]+):\s+(\S+)\s*(.*)", line)
                if m:
                    said[int(m[1], 16)] = m[2], m[3]
                elif m := re.match(r"([0-9a-f]+) <(.*@plt)>:", line):
                    table[int(m[1], 16)] = m[2]
        for at in old:
            if at not in new or old[at] == new[at]:
                continue
            a, b = goal(old, at), goal(new, at)
            same = [re.fullmatch(f"b(l?)x?{condition}(?:\\.w)?", x[at][0]) for x in (old, new)]
            if a and b and a[1].endswith("@plt") and all(same) and same[0].groups() == same[1].groups() and values.get(a[1][:-4]) == b[0]:
                right.update(range(at, at + 4))
                places.add(at)
            elif far_goal(old, at) in table:
                f = values.get(table[far_goal(old, at)][:-4])
                if new[at][0] == "b.w" and b and b[0] == f or far_goal(new, at) and far_goal(new, at) & ~1 == f:
                    right.update(range(at, at + 8))
                    places.add(at)

    with tempfile.TemporaryDirectory(prefix="calls") as t:
        open(f"{t}/new", "wb").write(result)
        for kind in ("armv7a", "thumbv7a"):  # not every library says which of its code is what
            compare(kind)
        for at in sorted({x & ~1 for x in changed - right}):  # behind data it may have started in the middle of an instruction
            for start in (at, at - 2):
                if at not in right:
                    compare("thumbv7a", (f"--start-address={start:#x}", f"--stop-address={start + 4:#x}"))
    wrong = changed - right
    print(f"{os.path.basename(path)}: {len(places)} calls changed well, {len(wrong)} bytes not", *(f"{x:x}" for x in sorted(wrong)[:5]))
    return len(wrong)


if __name__ == "__main__":
    if sys.argv[1] == "test":
        sys.exit(test(sys.argv[2], shared(sys.argv[3:])) != 0)
    with open(sys.argv[1], "rb") as f:
        data = f.read()
    with open(sys.argv[2], "wb") as f:
        f.write(patched(data, shared(sys.argv[3:])))
    os.chmod(sys.argv[2], os.stat(sys.argv[1]).st_mode)
