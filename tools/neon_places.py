"""Does a translated library write a register at a place where the original still needs what is in it? For "neon_translate_test.py places".

It shares nothing with the translator's own idea of which registers are free, except the walk that finds the code (neon_translate.Code):
1. Every instruction that the translation changed runs in the emulator unicorn, the original and what the translation has in its place, up to where both go on. What differs then is a register that the place spoils:
   r0 to r12, lr, sp, the flags N, Z, C, V and GE, the ones that a VFP comparison leaves, and s0 to s31 as far as the original leaves them alone.
2. The package capstone says what each instruction of the original reads and writes. From that comes which registers are needed behind each place: something reads them before anything writes them, on any way through the library, into
   the functions that are called and back to those that call. A push of r4 to r11 or d8 to d15 is a way of the value to the end of the function.
A spoilt register that is needed is an error. Where the way leads out of what is known (a call through a register or of another library, the end of a function that others can call), and at calls that a compiler made, the calling convention says what is needed.
How many places need that is counted, too: there everything is taken as needed once, and what is then in conflict rests on the convention."""
import bisect, collections, functools, os, random, struct, sys
import capstone, capstone.arm as A
import neon_translate as nt, neon_registers as nr
from unicorn import *
from unicorn.arm_const import *

LR, N, Z, C, V, GE, VFP = (1 << k for k in range(13, 20))
FLAGS, S0 = N | Z | C | V, 20
ALL = (1 << S0 + 32) - 1
S0_DOWN = (1 << S0) - 1 | 1 << 99
CORE = lambda first, last: (1 << last + 1) - (1 << first)
D = lambda first, last: (1 << 2 * last + 2) - (1 << 2 * first) << S0
KEPT = CORE(4, 11) | D(8, 15)  # by every function
SPOILT = CORE(0, 3) | 1 << 12 | FLAGS | GE | VFP | D(0, 7)  # by a function, if it likes
NAMES = [*(f"r{k}" for k in range(13)), "lr", *"NZCV", "GE", "the VFP flags", *(f"s{k}" for k in range(32))]
CONDITIONS = [Z, Z, C, C, N, N, V, V, C | Z, C | Z, N | V, N | V, Z | N | V, Z | N | V, 0, 0]
ARITHMETIC = {A.ARM_INS_ADD, A.ARM_INS_SUB, A.ARM_INS_RSB, A.ARM_INS_ADC, A.ARM_INS_SBC, A.ARM_INS_RSC, A.ARM_INS_CMP, A.ARM_INS_CMN}
OF = {**{getattr(A, f"ARM_REG_R{k}"): 1 << k for k in range(13)}, A.ARM_REG_LR: LR, **{A.ARM_REG_S0 + k: 1 << S0 + k for k in range(32)}, **{A.ARM_REG_D0 + k: D(k, k) for k in range(16)}, **{A.ARM_REG_Q0 + k: D(2 * k, 2 * k + 1) for k in range(8)}}


def said(names):
    return " ".join(n for k, n in enumerate(NAMES) if names >> k & 1)


@functools.lru_cache(1 << 20)
def reads_writes(code, thumb):
    """What an instruction reads and writes for certain, as masks. A condition is looked at elsewhere, except its own in ARM code."""
    decoder = reads_writes.of[thumb]
    i = next(decoder.disasm(code, 0x1000), None)
    if i is None:
        return ALL, 0
    try:
        read, written = (functools.reduce(lambda m, r: m | OF.get(r, 0), rs, 0) for rs in i.regs_access())
    except capstone.CsError:
        return ALL, 0
    name = i.mnemonic
    if name.startswith(("vpop", "vldm", "vld1", "vld2", "vld3", "vld4")):
        loaded = 0
        for r in i.op_str.partition("{")[2].partition("}")[0].split(","):
            r, part, lane = r.strip().partition("[")
            whole = OF.get(decoder.names.get(r), 0)
            loaded |= whole if not part or lane == "]" else whole & 0x55555555 << S0 << (lane[0] == "1") if name.endswith("32") else 0  # one of the two halves, or a smaller part, which leaves the rest
        read, written = read & CORE(0, 12), written & CORE(0, 12) | loaded  # capstone says that they are read, or nothing
    if name.startswith(("veor", "eor", "sub")) and len({o.strip() for o in i.op_str.split(",")}) == 1:
        read = 0
    if name[0] == "v":
        if name.startswith(("vcmp", "vmsr")):
            written |= VFP
        elif name.startswith("vmrs"):
            read |= VFP
            if "nzcv" in i.op_str:
                written |= FLAGS
        elif name.startswith(("vmov.8", "vmov.16", "vmov.32")) and "[" in i.op_str.split(",")[0]:  # a part of a register
            read, written = read & CORE(0, 12), written & 0x55555555 << S0 << (i.op_str.split("[")[1][0] == "1") if name.endswith("32") else 0  # the rest stays, which is no use of it
    else:
        if i.id in ARITHMETIC and (i.update_flags or i.id in (A.ARM_INS_CMP, A.ARM_INS_CMN)):
            written |= FLAGS
        elif i.update_flags or i.id in (A.ARM_INS_TST, A.ARM_INS_TEQ):
            written |= N | Z  # C can stay as it was
        if i.id in (A.ARM_INS_ADC, A.ARM_INS_SBC, A.ARM_INS_RSC, A.ARM_INS_RRX) or "rrx" in i.op_str or name.startswith("rrx"):
            read |= C
        if i.id == A.ARM_INS_MRS:
            read |= FLAGS | GE
        elif i.id == A.ARM_INS_MSR:
            written |= FLAGS
        elif i.id == A.ARM_INS_SEL:
            read |= GE
        elif name[1:].startswith(("add8", "add16", "sub8", "sub16", "asx", "sax")) and name[0] in "su":
            written |= GE
        elif i.id == A.ARM_INS_IT:
            read |= CONDITIONS[code[0] >> 4]
        elif i.id == A.ARM_INS_SVC:
            return CORE(0, 7), 1
    if not thumb and code[3] >> 4 < 14:
        return read | CONDITIONS[code[3] >> 4], written
    return read, written


reads_writes.of = [capstone.Cs(capstone.CS_ARCH_ARM, m) for m in (capstone.CS_MODE_ARM | capstone.CS_MODE_V8, capstone.CS_MODE_THUMB | capstone.CS_MODE_V8)]
for decoder in reads_writes.of:
    decoder.detail, decoder.names = True, {decoder.reg_name(r): r for r in OF}


def compiled(elf, starts):
    """Did a compiler make the function at this address? Then the table for exceptions has an entry for its beginning that says how to leave it. Functions by hand have none, but lie in the range of the one before them, so there must be
    no other beginning in between. A compiler's function without an entry of its own counts as one by hand, which is the careful side."""
    table = {(va + 8 * k + nt.sext(a, 31)) & 0xffffffff: b != 1 for t, off, va, _, size, *_ in elf.ph if t == 0x70000001 for k, (a, b) in enumerate(struct.iter_unpack("<II", elf.data[off:off + (size & ~7)]))}
    starts = sorted(starts | set(table))
    return lambda pc: bool(k := bisect.bisect_right(starts, pc)) and table.get(starts[k - 1], False)


class Needed:
    """Which registers are needed at each instruction of a program. careful: take everything as needed where the way leads out of what is known."""

    def __init__(self, code, seeds, careful=False):
        self.code, insns = code, code.insns
        starts = {a for a, _ in seeds} | {t for pc in code.jumps if nr.kind(code, pc) == "call" for t in code.jumps[pc][0]}
        by_compiler, starts = compiled(code.elf, starts), sorted(starts)
        plt = range(code.elf.plt, code.elf.plt + 32 + 16 * (code.elf.dynamic.get(2, 0) // 8)) if code.elf.plt else ()
        unknown = (ALL, KEPT | CORE(0, 3) | SPOILT & ~(1 << 12)) if careful else (CORE(0, 3), KEPT)
        outside = (unknown[0] & ~(1 << 12), unknown[1] & ~(1 << 12))  # the table of the linker writes r12 itself
        self.convention = ALL if careful else KEPT | CORE(0, 3)
        self.rules = set()
        self.step, self.next, self.calls, self.puts, self.away, users = {}, {}, {}, {}, set(), collections.defaultdict(list)
        before, given = None, 0
        for pc, (thumb, w, conditional) in sorted(insns.items()):
            size = 2 if thumb and w is None else 4
            raw = code.d[code.elf.offset(pc):code.elf.offset(pc) + size]
            read, written = reads_writes(raw, thumb)
            passes, targets, stops = 0, *(code.jumps.get(pc) or ((), False))
            if raw[1:2] == b"\xb4" and size == 2 or raw[1:2] == b"\xb5" and size == 2:
                passes = read & KEPT
            elif thumb and w is not None and (w & 0xffffa000 == 0xe92d0000 or w & 0xffbf0f00 == 0xed2d0b00) or not thumb and w & 0xffff0000 == 0xe92d0000 or not thumb and w & 0xffbf0f00 == 0xed2d0b00:
                passes = read & KEPT
            read &= ~passes
            self.puts[pc] = written
            if conditional:  # what comes from right in front, under the same condition, comes from there only
                how = code.conditions.get(pc) if thumb else w >> 28
                read &= ~given if (pc, how) == before else ~0
                given = 0 if written & FLAGS else (given if (pc, how) == before else 0) | written
                before = pc + size, how
                written = 0
                read |= CONDITIONS[code.conditions[pc]] if pc in code.conditions else FLAGS if thumb else 0
            after = pc + size if pc + size in insns and not (stops and not conditional) else None
            kind = nr.kind(code, pc) if pc in code.jumps or thumb and w is None and code.half(pc) & 0xff80 == 0x4780 or not thumb and w & 0x0ffffff0 == 0x012fff30 else ""
            goes = [after] if after is not None else []
            if kind == "call":
                inside = [t for t in targets if t in insns and t not in plt]
                rules = not careful and bool(inside) and by_compiler(pc)  # such a caller keeps to the convention: it gives nobody a value in r12 or in the flags, and expects none there
                self.rules.update({pc} if rules else ())
                self.calls[pc] = inside, after, read | (0 if inside else outside[0] if targets else unknown[0]) & ~LR, (~0 if inside else outside[1] if targets else unknown[1]) & ~LR
                for t in inside:
                    users[t].append(pc)
                written = 0
            else:
                goes += [t for t in targets if t in insns]
                if targets and any(t not in insns for t in targets) or kind == "away":
                    read |= unknown[0]
                    passes |= KEPT
                    self.away.add(pc)
                elif kind == "lost":  # inside the function, to a place that nobody knows
                    k = bisect.bisect(starts, pc)
                    read = ALL if careful or not k else self.used(starts[k - 1], min(starts[k] if k < len(starts) else pc + 4096, pc + 0x10000), thumb) | KEPT | CORE(0, 3)
                elif kind == "return":
                    passes |= ALL & ~written
            self.step[pc], self.next[pc] = (read, ~written & ALL, passes), goes
            for t in goes:
                users[t].append(pc)
        # What the program reads from here to the end of the function, and what is still the same at the end
        self.reads, self.stays = reads, stays = dict.fromkeys(insns, 0), dict.fromkeys(insns, 0)
        todo = collections.deque(sorted(insns, reverse=True))
        waiting = set(todo)
        while todo:
            pc = todo.popleft()
            waiting.discard(pc)
            r = s = 0
            for t in self.next[pc]:
                r |= reads[t]
                s |= stays[t]
            read, kept, passes = self.step[pc]
            if pc in self.calls:
                inside, after, given, through = self.calls[pc]
                known = 0
                rules = KEPT | CORE(0, 3) if pc in self.rules else ~LR
                for t in inside:
                    given |= reads[t] & rules
                    known |= stays[t] & (KEPT | CORE(0, 3) if pc in self.rules else ~0)
                through = through & (known if inside else ALL)
                r, s = given | r & through, s & through
            new = read | r & kept, s & kept | passes
            if new != (reads[pc], stays[pc]):
                reads[pc], stays[pc] = new
                for u in users[pc]:
                    if u not in waiting:
                        waiting.add(u)
                        todo.append(u)
        # What those who call want behind the end of the function
        self.wanted = wanted = dict.fromkeys(insns, 0)
        todo = []
        def give(pc, what):
            if what & ~wanted[pc] or pc not in seen:
                seen.add(pc)
                wanted[pc] |= what
                todo.append(pc)
        seen = set()
        for pc, _ in seeds:
            if pc in insns:
                give(pc, self.convention)
        while True:
            while todo:
                pc = todo.pop()
                for t in self.next[pc]:
                    give(t, wanted[pc])
                if pc in self.calls and self.calls[pc][1] is not None:
                    for t in self.calls[pc][0]:
                        give(t, self.at(self.calls[pc][1], wanted[pc]) & (KEPT | CORE(0, 3) if pc in self.rules else ~LR))
                elif pc in self.calls:
                    for t in self.calls[pc][0]:
                        give(t, 0)
            left = next((pc for pc in insns if pc not in seen), None) if len(seen) < len(insns) else None
            if left is None:
                break
            for pc in insns:
                if pc not in seen and not any(u in seen for u in users[pc]):
                    give(pc, self.convention)
            if not todo:
                give(left, self.convention)

    def used(self, first, last, thumb):
        """The registers that something between two addresses names, also what the walk did not find."""
        out, at, elf = 0, first, self.code.elf
        while at < last and elf.offset(at) is not None:
            raw = self.code.d[elf.offset(at):elf.offset(at) + 4]
            size = 2 if thumb and raw[1] >> 3 < 0b11101 else 4
            read, written = reads_writes(raw[:size], thumb)
            out |= written | (read if read != ALL else 0)
            at += size
        return out

    def at(self, pc, wanted=None):
        return self.reads[pc] | self.stays[pc] & (self.wanted[pc] if wanted is None else wanted)

    def why(self, pc, name):
        """The way from pc to an instruction that reads this register."""
        bit, back, todo = 1 << NAMES.index(name), {pc: None}, collections.deque([pc])
        while todo:
            at = todo.popleft()
            read, kept, _ = self.step[at]
            goes = list(self.next[at])
            if at in self.calls:
                inside, after, given, _ = self.calls[at]
                read |= given
                goes = [t for t in (*inside, after) if t is not None]
            if read & bit:
                way = []
                while at is not None:
                    way.append(at)
                    at = back[at]
                return way[::-1]
            for t in goes if kept & bit else ():
                if t not in back and self.at(t) & bit:
                    back[t] = at
                    todo.append(t)
        return []

    def changes(self, pc):
        """What can be different behind the call at pc."""
        out, todo, seen = 0, [pc], set()
        while todo:
            at = todo.pop()
            if at in seen:
                continue
            seen.add(at)
            out |= self.puts[at]
            if at in self.calls:
                out |= LR
                todo += self.calls[at][0]
                if not self.calls[at][0]:
                    out |= SPOILT
            elif at in self.away:
                out |= SPOILT
            if at != pc:
                todo += self.next[at]
        return out


HEAP, STACK, HOME, BASE = 0x60000000, 0x7f000000, 0x7ff10000, 0x10000000
UC_CORE = [*(UC_ARM_REG_R0 + k for k in range(13)), UC_ARM_REG_LR, UC_ARM_REG_SP]
UC_D = [UC_ARM_REG_D0 + k for k in range(32)]


class Runner:
    """Runs pieces of a library."""

    def __init__(self, data, text):
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A15)
        elf = nt.Elf(data)
        for p in elf.loads:
            first, last = p[2] & ~0xfff, p[2] + p[5] + 0xfff & ~0xfff
            uc.mem_map(BASE + first, last - first)
            uc.mem_write(BASE + p[2], data[p[1]:p[1] + p[4]])
        for at in elf.pointers() or ():
            uc.mem_write(BASE + at, struct.pack("<I", int.from_bytes(uc.mem_read(BASE + at, 4), "little") + BASE & 0xffffffff))
        for at, size in ((HEAP, 0x4000), (STACK - 0x8000, 0x9000), (HOME, 0x1000)):
            uc.mem_map(at, size)
        uc.reg_write(UC_ARM_REG_CP_REG, (15, 0, 0, 1, 0, 0, 2, 0xf << 20))
        uc.reg_write(UC_ARM_REG_FPEXC, 1 << 30)
        uc.reg_write(UC_ARM_REG_CP_REG, (15, 0, 0, 13, 0, 0, 2, HOME))
        self.extra = {}
        uc.hook_add(UC_HOOK_MEM_UNMAPPED, self.unmapped)
        uc.hook_add(UC_HOOK_BLOCK, self.block, None, BASE + text[0], BASE + text[1] - 1)

    def unmapped(self, uc, access, at, size, value, _):
        if access == UC_MEM_FETCH_UNMAPPED or len(self.extra) > 40:
            return False
        for page in {at & ~0xfff, at + size - 1 & 0xfffff000} - set(self.extra):
            try:
                uc.mem_map(page, 0x1000)
            except UcError:
                return False
            uc.mem_write(page, self.memory[:0x1000])
            self.extra[page] = 1
        return True

    def block(self, uc, at, size, _):
        if at != self.start and self.end is None:
            uc.emu_stop()

    def run(self, start, thumb, end, state):
        """From start to end, or if that is None, to where it comes back into the text."""
        uc = self.uc
        core, self.memory, numbers, flags = state
        self.start, self.end = BASE + start, end
        for page in self.extra:
            uc.mem_unmap(page, 0x1000)
        self.extra = {}
        uc.mem_write(HEAP, self.memory)
        uc.mem_write(STACK - 0x800, self.memory[:0x1000])
        uc.mem_write(HOME, struct.pack("<16Q", *numbers[16:]) + bytes(64))
        uc.reg_write(UC_ARM_REG_CPSR, 0x10 | thumb << 5 | (flags & 15) << 28 | (flags >> 8 & 15) << 16)  # first, as another mode has another stack
        for r, x in zip(UC_CORE, core):
            uc.reg_write(r, x)
        for r, x in zip(UC_D, numbers):
            uc.reg_write(r, x)
        uc.reg_write(UC_ARM_REG_FPSCR, 0x03000000 | (flags >> 4 & 15) << 28)
        uc.emu_start(BASE + start | thumb, 0xfffffffe if end is None else BASE + end, 0, 1 if end in (start + 2, start + 4) else 20000)
        pc = uc.reg_read(UC_ARM_REG_PC) - BASE
        cpsr = uc.reg_read(UC_ARM_REG_CPSR)
        return pc, [uc.reg_read(r) for r in UC_CORE], [cpsr >> 28, cpsr >> 16 & 15, uc.reg_read(UC_ARM_REG_FPSCR) >> 28], [uc.reg_read(r) for r in UC_D[:16]]


@functools.lru_cache(64)
def state(seed):
    rng = random.Random(seed)
    address = lambda: HEAP + 0x1000 + rng.randrange(0x200) * 16
    number = lambda: struct.unpack("<Q", struct.pack("<2f", *(rng.choice([1, 2, 3, 5, 0.5, 0.25, 7, 100]) * rng.choice([1, -1]) + k * 0.125 for k in range(2))))[0]
    core = [address() for _ in range(14)] + [STACK]
    core = [x + 16 * k for k, x in enumerate(core[:-1])] + [STACK]
    same = number()
    return core, struct.pack("<4096I", *(address() for _ in range(4096))), [number() + k if seed & 1 else same for k in range(32)], rng.getrandbits(12)


def spoils(old, new, pc, thumb, size, leaves, seeds=(2, 3, 4, 5)):
    """(where the two go on, what the new code at pc changes that the old code does not). The translation can have a value in another of the registers for floating point numbers. In the runs with an even number all
    of them are the same, so that r0 to r12 come out the same. The others show which of those registers change."""
    out, to = 0, None
    for seed in seeds:
        st = state(seed)
        to, core, flags, numbers = new.run(pc, thumb, None if leaves else pc + size, st)
        _, core2, flags2, numbers2 = old.run(pc, thumb, to, st)
        assert _ == to, "the two do not come to the same place"
        if not seed & 1:
            out |= sum(1 << k if k < 14 else 1 << 99 for k in range(15) if core[k] != core2[k])
        d = 0 if seed & 1 else flags[0] ^ flags2[0]
        out |= (N if d & 8 else 0) | (Z if d & 4 else 0) | (C if d & 2 else 0) | (V if d & 1 else 0) | (GE if flags[1] != flags2[1] else 0) | (VFP if flags[2] != flags2[2] and not seed & 1 else 0)
        for k in range(16) if seed & 1 else ():
            for half in range(2):
                a, b, before = (x >> 32 * half & 0xffffffff for x in (numbers[k], numbers2[k], st[2][k]))
                if a != before and b == before:
                    out |= 1 << S0 + 2 * k + half
    return to, out


def branch(code, new, pc, thumb):
    """Does the new instruction at pc lead away?"""
    if thumb:
        h = struct.unpack_from("<HH", new, pc)
        return h[0] & 0xf800 == 0xf000 and h[1] & 0x8000 != 0 and h[1] & 0x5000 in (0x1000, 0)
    return struct.unpack_from("<I", new, pc)[0] & 0x0f000000 == 0x0a000000


def calls(before, after, starts, walk, report, name):
    """The step in front of the translation, neon_patch_image.improved(), gives calls other targets and functions other code. Does somebody need a register behind such a call that the old function never changes and the new one can?"""
    if before == after:
        return []
    old, new = nt.Code(nt.Elf(before)), nt.Code(nt.Elf(after))
    old.follow(walk)
    new.follow(walk)
    old, new, errors = Needed(old, starts), Needed(new, starts), []
    for pc, (_, behind, _, _) in old.calls.items():
        wrong = old.at(behind) & new.changes(pc) & ~old.changes(pc) & SPOILT if behind is not None and pc in new.calls else 0
        if wrong:
            errors.append((pc, behind, wrong))
            if len(errors) <= 20:
                report(f"{name}: the call at 0x{pc:x} leads to other code, which changes {said(wrong)}, needed behind it")
    return errors


def check(first, original, translated, seeds=(), report=print, name=""):
    """Compares a library before and after neon_translate.translate(). first: before improved(). Returns the errors, and (changed instructions, places run, those that rest on the convention, those that did not run)."""
    elf = nt.Elf(original)
    starts = elf.seeds()
    walk = starts | {(elf.address(o), t) for o, t in seeds if elf.address(o) is not None}
    errors = calls(first, original, starts, walk, report, name)
    code = nt.Code(elf)
    code.follow(walk)
    text = min(a for a, _ in elf.text), max(b for _, b in elf.text)
    changed = []
    for pc, (thumb, w, _) in sorted(code.insns.items()):
        size, o = 2 if thumb and w is None else 4, elf.offset(pc)
        if original[o:o + size] != translated[o:o + size]:
            changed.append((pc, thumb, size))
    if not changed:
        return errors, (0, 0, 0, 0)
    old, new = Runner(original, text), Runner(translated, text)
    needed, careful = Needed(code, starts), Needed(code, starts, True)
    convention, failed, done, behind, before = 0, [], 0, -1, len(errors)
    for pc, thumb, size in changed:
        if pc < behind:
            continue  # inside the run that the last jump replaced
        leaves = branch(code, translated, elf.offset(pc), thumb)
        try:
            to, bad = spoils(old, new, pc, thumb, size, leaves)
        except (UcError, AssertionError) as e:
            failed.append((pc, str(e)))
            continue
        done += 1
        if leaves and pc < to < pc + 200:
            behind = to
        at = pc
        while at < to and at in code.insns:  # what the old code writes itself can have come out as it was before
            bad &= needed.step[at][1] | S0_DOWN
            at += 2 if code.insns[at][0] and code.insns[at][1] is None else 4
        wrong = bad & (needed.at(to) | 1 << 99) if to in code.insns else bad
        if wrong:
            errors.append((pc, to, wrong))
        elif bad & careful.at(to):
            convention += 1
    for pc, to, wrong in errors[before:before + 20]:
        report(f"{name}: the code at 0x{pc:x} spoils {said(wrong)}{' sp' if wrong >> 99 else ''}, needed at 0x{to:x}")
    for pc, why in failed[:5]:
        report(f"{name}: 0x{pc:x} did not run: {why}")
    return errors, (len(changed), done, convention, len(failed))
