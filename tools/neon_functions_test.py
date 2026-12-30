#!/usr/bin/env python3
"""Run functions of a library and of its translation side by side on random registers and memory, and compare what they do: neon_functions_test.py ORIGINAL TRANSLATED [RUNS] [SEED]
neon_functions_test.py conditions [RUNS] [SEED] does that with neon_conditions.s, functions with the cases that went wrong once, and asks neon_places.py about them, too.

Needs the Python package unicorn, an emulator for single functions. The original runs on a processor with NEON. Both get the same registers and random memory:
addresses, small numbers, floating point numbers. A call writes random values into the registers that it may change, at the same calls the same ones. In every second run only calls of other libraries do that, and those
inside of the library are followed. Compared are the arguments of all calls, the registers that count at the end, and the memory. Only functions whose code the translation changed are taken. Works for the files of neon_oat.py too.
Where a run finds no memory, both start again with some there. A run counts if both came to an end; the last line says how many of the changed places the good runs came past.
A BAD can be a false alarm: a variable on the stack that a call of another library would have filled, or 0 against a number below 2^-126 from VMIN and VMAX (neon.h leaves those to the processor)."""
import bisect, functools, os, random, shutil, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_hooks, neon_oat, neon_places, neon_translate as nt, neon_registers as nr
from unicorn import *
from unicorn.arm_const import *

HEAP, HEAP_SIZE, STACK, STACK_SIZE, END, HOME, BASE = 0x60000000, 0x40000, 0x7f000000, 0x20000, 0x7ff00000, 0x7ff10000, 0x35000000
SAVED = [UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7, UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11, UC_ARM_REG_SP]
ARGS = [UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3]
D = [UC_ARM_REG_D0 + k for k in range(32)]


@functools.lru_cache(2000)
def numbers(seed, count):
    """Random words that look like what a program works with."""
    rng, out = random.Random(seed), []
    for _ in range(count):
        kind = rng.randrange(20)
        out.append(HEAP + rng.randrange(4096, HEAP_SIZE - 8192) // 16 * 16 if kind < 11 else rng.randrange(8) if kind < 14 else rng.randrange(300) if kind < 16 else
                   struct.unpack("<I", struct.pack("<f", rng.choice([0, 1, -1, 0.5, 2, rng.uniform(-1000, 1000), rng.uniform(-1, 1)])))[0] if kind < 18 else 0 if kind < 19 else rng.getrandbits(32))
    return [x ^ 1 << 31 if BASE <= x < HEAP else x for x in out]  # the code of the two is not the same


@functools.lru_cache(3000)
def contents(seed, size):
    return struct.pack(f"<{size // 4}I", *numbers(seed, size // 4))


class Machine:
    def __init__(self, data, calls, ends, own):
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A15)
        elf, self.blocks, self.writable = nt.Elf(data), set(), []
        for p in elf.loads:  # not at 0, where small numbers would be addresses in it
            first, last = p[2] & ~0xfff, p[2] + p[5] + 0xfff & ~0xfff
            uc.mem_map(BASE + first, last - first)
            uc.mem_write(BASE + p[2], data[p[1]:p[1] + p[4]])
        for at in elf.pointers() or ():
            uc.mem_write(BASE + at, struct.pack("<I", (int.from_bytes(uc.mem_read(BASE + at, 4), "little") + BASE) & 0xffffffff))
        for at, size in elf.got:  # what the linker would find in other libraries
            for k in range(at, at + size, 4):
                if not any(uc.mem_read(BASE + k, 4)):
                    uc.mem_write(BASE + k, struct.pack("<I", HEAP + 0x1000 + k % 0x8000))
        fixed = []
        for p in elf.loads:
            first, last = p[2] & ~0xfff, p[2] + p[5] + 0xfff & ~0xfff
            if p[6] & 2:
                self.writable.append((BASE + first, bytes(uc.mem_read(BASE + first, last - first))))
            else:
                fixed.append((BASE + first, last - first))
        for pc, thumb, long, near in calls:
            if near and not own:
                continue
            uc.mem_write(BASE + pc, struct.pack("<H", 0xdf01) + (b"\x00\xbf" if long else b"") if thumb else struct.pack("<I", 0xef000001))
        self.table = range(BASE + elf.plt, BASE + elf.plt + 48 + elf.dynamic.get(2, 0) // 8 * 16) if elf.plt else ()
        for at in range(elf.plt + 32, elf.plt + 32 + elf.dynamic.get(2, 0) // 8 * 16, 16) if elf.plt else ():
            uc.mem_write(BASE + at, struct.pack("<II", 0xef000001, 0xe12fff1e))  # and bx lr
        for at, size in fixed:
            uc.mem_protect(at, size, UC_PROT_READ | UC_PROT_EXEC)
        self.areas = [(HEAP, HEAP_SIZE), (STACK - STACK_SIZE, STACK_SIZE + 0x1000)]
        for at, size in self.areas:
            uc.mem_map(at, size, UC_PROT_READ | UC_PROT_WRITE)  # a jump to a random address ends here
        uc.mem_map(END, 0x1000)
        uc.mem_map(HOME, 0x1000)
        uc.reg_write(UC_ARM_REG_CP_REG, (15, 0, 0, 1, 0, 0, 2, 0xf << 20))
        uc.reg_write(UC_ARM_REG_FPEXC, 1 << 30)
        self.fresh, self.extra, self.ends = uc.context_save(), set(), ends
        uc.hook_add(UC_HOOK_MEM_UNMAPPED, self.unmapped)
        uc.hook_add(UC_HOOK_INTR, self.called)
        uc.hook_add(UC_HOOK_BLOCK, lambda uc, at, size, _: self.block(at, size))

    def block(self, at, size):
        self.count += 1
        self.blocks.add((at - BASE, size))
        if self.count > 1500:
            self.why = "long"
            self.uc.emu_stop()

    def unmapped(self, uc, access, at, size, value, _):
        self.why = "wild address"
        there = list(uc.mem_regions())
        self.more = {p for p in (at & ~0xfff, at + size - 1 & 0xfffff000) if access != UC_MEM_FETCH_UNMAPPED and not BASE <= p < HEAP and not any(a <= p <= b for a, b, _ in there)}
        return False

    def called(self, uc, number, _):
        if number != 2:
            self.why = f"exception {number}"
            return uc.emu_stop()
        self.calls.append(tuple(uc.reg_read(r) for r in (*ARGS, UC_ARM_REG_R12)))
        self.clobber(len(self.calls))
        sp = uc.reg_read(UC_ARM_REG_SP)
        if STACK - STACK_SIZE + 4096 < sp <= STACK:
            uc.mem_write(sp - 4096, bytes(4096))  # what the two left there is not the same, and some functions read variables without a value
        pc = uc.reg_read(UC_ARM_REG_PC)
        if pc not in self.table:  # there it was the call that led to the table
            uc.reg_write(UC_ARM_REG_LR, pc | uc.reg_read(UC_ARM_REG_CPSR) >> 5 & 1)
        if pc - BASE in self.ends:
            self.why = "no way back"
            uc.emu_stop()
        elif len(self.calls) > 60:
            self.why = "long"
            uc.emu_stop()

    def clobber(self, n):
        uc, v = self.uc, numbers(self.seed + n, 106)
        for r, x in zip(ARGS, v):
            uc.reg_write(r, x)
        for k in [*range(8), *range(16, 32)]:
            uc.reg_write(D[k], v[2 * k + 10] | v[2 * k + 11] << 32)
        uc.mem_write(HOME, struct.pack("<32I", *v[42:74]))

    def pages(self, wanted):
        """Memory at the addresses in the set wanted, besides the areas that are always there."""
        for page in self.extra - wanted:
            self.uc.mem_unmap(page, 0x1000)
        for page in wanted - self.extra:
            self.uc.mem_map(page, 0x1000, UC_PROT_READ | UC_PROT_WRITE)
        self.extra = set(wanted)

    def run(self, start, seed):
        uc, self.seed, self.calls, self.count, self.why, self.more = self.uc, seed, [], 0, "", set()
        self.blocks.clear()
        uc.context_restore(self.fresh)
        for page in self.extra:
            uc.mem_write(page, contents(seed % 32 + page % 31 * 100, 0x1000))
        for k, (at, size) in enumerate(self.areas):
            uc.mem_write(at, contents(seed % 32 + 100 * k, size))
        for at, data in self.writable:
            uc.mem_write(at, data)
        uc.reg_write(UC_ARM_REG_CPSR, 0x10 | (seed & 15) << 28)
        self.clobber(0)
        v = numbers(seed + 7777, 80)
        for r, x in zip([*SAVED[:8], UC_ARM_REG_R12], v):
            uc.reg_write(r, x)
        for k in range(8, 16):
            uc.reg_write(D[k], v[20 + 2 * k] | v[21 + 2 * k] << 32)
        uc.reg_write(UC_ARM_REG_SP, STACK)
        uc.reg_write(UC_ARM_REG_LR, END)
        uc.reg_write(UC_ARM_REG_CP_REG, (15, 0, 0, 13, 0, 0, 2, HOME))
        uc.reg_write(UC_ARM_REG_CP_REG, (15, 0, 0, 13, 0, 0, 3, HEAP + 4096))
        uc.reg_write(UC_ARM_REG_FPSCR, 0x03000000)
        try:
            uc.emu_start(BASE + start, END, 0, 60000)
        except UcError as e:
            self.why = self.why or f"error {e.errno}"
        pc = uc.reg_read(UC_ARM_REG_PC)
        if not self.why and pc != END:
            self.why = "stopped"
        sp = uc.reg_read(UC_ARM_REG_SP)
        memory = {page: bytes(uc.mem_read(page, 0x1000)) for page in self.extra if not STACK - (64 << 20) < page < STACK}  # there it is what lay below the stack of a function with much on it
        memory[HEAP] = bytes(uc.mem_read(HEAP, HEAP_SIZE))
        memory[STACK] = bytes(uc.mem_read(sp, STACK + 0x1000 - sp)) if STACK - STACK_SIZE < sp <= STACK else b""
        for at, data in self.writable:
            memory[at] = bytes(uc.mem_read(at, len(data)))
        return {"calls": self.calls, "end": self.why, "result": tuple(uc.reg_read(r) for r in ARGS[:2]), "saved": tuple(uc.reg_read(r) for r in SAVED), "d8 to d15": tuple(uc.reg_read(D[k]) for k in range(8, 16)), "memory": memory,
                "r12": uc.reg_read(UC_ARM_REG_R12)}


def ends_there(code, entries, pc):
    """Is the call at pc the last instruction of a function, because it does not return? Then another function, or no code, is behind it. Instructions that do nothing can fill the gap."""
    at = pc + (2 if code.insns[pc][1] is None else 4)
    for _ in range(3):
        if at in entries or at not in code.insns:
            return True
        thumb, w, _ = code.insns[at]
        if not (thumb and w is None and code.half(at) in (0xbf00, 0x46c0) or not thumb and w == 0xe320f000):
            return False
        at += 2 if thumb else 4
    return False


def conditions():
    """Twice: as the walk finds the code, and with all places that a profile could name."""
    folder, here = tempfile.mkdtemp(prefix="conditions"), os.path.dirname(os.path.abspath(__file__))
    library, new = f"{folder}/a.so", f"{folder}/b.so"
    subprocess.run([f"{android_hooks.NDK}/clang", "--target=armv7a-linux-androideabi33", "-shared", "-nostdlib", "-Wl,-s", "-w", "-o", library, f"{here}/neon_conditions.s"], check=True)
    with open(library, "rb") as f:
        data = f.read()
    code = nt.Code(nt.Elf(data))
    code.follow(code.elf.seeds())
    known = set(code.insns)
    neon_places.tables(code)
    named = [(code.elf.offset(pc), 1) for pc, (thumb, w, _) in code.insns.items() if thumb and w is not None and (pc in code.conditions or pc not in known) and nt.wants(nt.from_thumb(w))]
    bad = 0
    for seeds in [], named:
        result = nt.translate(data, seeds, print)
        with open(new, "wb") as f:
            f.write(result)
        errors, counts = neon_places.check(data, data, result, seeds)
        print(f"{len(seeds)} places from a profile, {counts[0]} changed instructions, {len(errors)} errors of neon_places.py")
        bad += len(errors) + counts[3] + subprocess.run([sys.executable, __file__, library, new, *sys.argv[2:]]).returncode
    shutil.rmtree(folder)
    return bad > 0


def main():
    original, translated = (open(f, "rb").read() for f in sys.argv[1:3])
    runs, seed = int(sys.argv[3]) if len(sys.argv) > 3 else 2000, int(sys.argv[4]) if len(sys.argv) > 4 else 1
    elf = nt.Elf(original)
    code = nt.Code(elf)
    seeds = elf.seeds()
    if sys.argv[1].endswith((".oat", ".odex")):  # Java code, changed by neon_oat.py
        seeds = {(start, 1) for start, size, shift in neon_oat.methods(original) if original[start - shift:start - shift + size] != translated[start - shift:start - shift + size]}
    code.follow(seeds)
    calls = []
    for pc, (thumb, w, _) in code.insns.items():
        if (pc in code.jumps or thumb and w is None and code.half(pc) & 0xff80 == 0x4780 or not thumb and w & 0x0ffffff0 == 0x012fff30) and nr.kind(code, pc) == "call":
            calls.append((pc, thumb, w is not None, any(t in code.insns for t in code.jumps[pc][0]) if pc in code.jumps else False))
    entries = {a for a, _ in seeds}
    ends = {pc + (2 if thumb else 4) for pc, thumb, _, _ in calls if pc in code.jumps and code.jumps[pc][1] and not code.insns[pc][2] or ends_there(code, entries, pc)}  # behind the svc in place of calls that do not return
    changed = sorted(pc for pc in code.insns if original[elf.offset(pc):elf.offset(pc) + 4] != translated[elf.offset(pc):elf.offset(pc) + 4])
    places = set(changed)
    left = set()  # what the kernel does. It would find d16 to d31 where the translation keeps them, and the emulator does not
    for pc, (thumb, w, _) in code.insns.items():
        if w is not None:
            a, b = struct.unpack_from("<HH", translated, elf.offset(pc))
            i = nt.from_thumb(a << 16 | b) if thumb else b << 16 | a
            if i and (i >> 28 == 15 and nt.wants(i) or i >> 28 != 15 and nt.wants(i & 0xfffffff | 14 << 28)):
                left.add(pc)
    starts = {a: t for a, t in seeds} | {t: code.insns[t][0] for pc, (ts, _) in code.jumps.items() for t in ts if t in code.insns and nr.kind(code, pc) == "call"}
    order, functions, last = sorted(starts), [], None
    for pc in changed:
        k = bisect.bisect(order, pc) - 1
        if k >= 0 and order[k] != last:
            last = order[k]
            functions.append(last)
    if not functions:
        sys.exit("no function was changed")
    # Who calls these, or calls their callers, too: a number that a function gives back in d0 is only looked at there
    around, group = set(functions), set(functions)
    for _ in range(2):
        group = {order[bisect.bisect(order, pc) - 1] for pc, (ts, _) in code.jumps.items() if nr.kind(code, pc) == "call" and any(t in group for t in ts) and bisect.bisect(order, pc)} - around
        around |= group
    outer = sorted(around - set(functions))
    machines = [[Machine(d, calls, ends, own) for d in (original, translated)] for own in (True, False)]
    rng, good, bad, short, kernel, past, why = random.Random(seed), 0, 0, 0, 0, set(), {}
    for n in range(runs):
        f = functions[n % len(functions)] if n < len(functions) * 2 else rng.choice(functions)
        a, b = machines[n % 2 if n >= len(functions) else 0]
        if n % 4 == 3 and outer and n >= len(functions):
            f, (a, b) = rng.choice(outer), machines[1]
        s = rng.getrandbits(40)
        start = f | starts[f]
        wanted = set()
        while True:
            for m in a, b:
                m.pages(wanted)
            x, y = a.run(start, s), b.run(start, s)
            more = (a.more | b.more) - wanted
            if not more or len(wanted) > 30:
                break
            wanted |= more
        if x["end"] or y["end"]:
            why[x["end"] or y["end"]] = why.get(x["end"] or y["end"], 0) + 1
        if {"long", "stopped"} & {x["end"], y["end"]}:
            short += 1
            continue
        if any(pc in left for at, size in b.blocks for pc in range(at & ~1, (at & ~1) + size, 2)) or any(elf.in_text(at & ~1) and at & ~1 not in code.insns for at, _ in b.blocks):  # or code that the walk did not find
            kernel += 1
            continue
        ran = {pc for at, size in a.blocks for pc in range(at & ~1, (at & ~1) + size, 2) if pc in places}
        differ = [k for k in x if x[k] != y[k] and not (x["end"] and k != "calls" and k != "end")]
        if differ:
            bad += 1
            if bad <= 12:
                print(f"BAD function {f:x} seed {s:x} {'near' if a is machines[0][0] else 'deep'}: {differ}, {len(ran)} changed places, ends {x['end']!r} {y['end']!r}")
                if differ == ["memory"]:
                    for page in x["memory"]:
                        if x["memory"][page] != y["memory"].get(page):
                            print("   ", f"{x['saved'][-1] if page == STACK else page:x}", [(hex((x['saved'][-1] if page == STACK else page) + k), x["memory"][page][k:k + 4].hex(), y["memory"].get(page, b"")[k:k + 4].hex()) for k in range(0, len(x["memory"][page]), 4) if x["memory"][page][k:k + 4] != y["memory"].get(page, b"")[k:k + 4]][:4])
        else:
            good += 1
            past |= ran
    print(f"{runs} runs of {len(functions)} functions, {good} the same, {bad} BAD, {short} too long, {kernel} with instructions left to the kernel; ends {why}; came past {len(past)} of {len(places)} changed places")
    sys.exit(bad > 0)


if __name__ == "__main__":
    sys.exit(conditions() if sys.argv[1] == "conditions" else main())
