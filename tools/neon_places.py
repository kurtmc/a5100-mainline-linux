"""Does each changed instruction of a translated library give what the original one gives, in everything that somebody still reads? neon_patch_image.py asks this about each file, and lets none out with a wrong place.

It takes one thing from the translator: the walk that finds the code (neon_translate.Code).
1. The package capstone says what each instruction of the original reads and writes, for each byte of d0 to d31. From that comes what is needed at each place: something reads it before anything writes it, on any way through the
   library, into the functions that are called and back to those that call. A push of r4 to r11 or d8 to d15 is a way of the value to the end of the function.
2. Every changed instruction runs in the emulator unicorn, the original and what the translation has in its place, up to where both go on, with the same values in all registers. What is needed there has to be the same: r0 to r12, lr,
   sp, the flags N, Z, C, V and GE, those of a VFP comparison, d0 to d15, d16 to d31 in the thread's page, and the memory. An IT block runs as a whole, with its condition true and not true. No jump may stand in the middle of one.
Where the way leads out of what is known (a call through a register or of another library, the end of a function that others can call), and at calls that a compiler made, the calling convention says what is needed.
How many places need that is counted, too: there everything is taken as needed once, and what is then in conflict rests on the convention."""
import bisect, collections, ctypes, functools, os, random, struct, sys
import capstone, capstone.arm as A
import neon_translate as nt
from unicorn import *
from unicorn.arm_const import *
from unicorn.unicorn_py3.unicorn import uclib

LR, N, Z, C, V, GE, VFP = (1 << k for k in range(13, 20))
FLAGS, S0 = N | Z | C | V, 20
ALL = (1 << S0 + 256) - 1  # each byte of d0 to d31 for itself
UPPER = (1 << 128) - 1 << S0 + 128  # d16 to d31
MEMORY, PC, SP = 1 << 300, 1 << 301, 1 << 302
CORE = lambda first, last: (1 << last + 1) - (1 << first)
D = lambda first, last: (1 << 8 * last + 8) - (1 << 8 * first) << S0
KEPT = CORE(4, 11) | D(8, 15)  # by every function
SPOILT = CORE(0, 3) | 1 << 12 | FLAGS | GE | VFP | D(0, 7) | D(16, 31)  # by a function, if it likes
NAMES = [*(f"r{k}" for k in range(13)), "lr", *"NZCV", "GE", "the VFP flags", *(f"d{k // 8}" for k in range(256))]
CONDITIONS = [Z, Z, C, C, N, N, V, V, C | Z, C | Z, N | V, N | V, Z | N | V, Z | N | V, 0, 0]
ARITHMETIC = {A.ARM_INS_ADD, A.ARM_INS_SUB, A.ARM_INS_RSB, A.ARM_INS_ADC, A.ARM_INS_SBC, A.ARM_INS_RSC, A.ARM_INS_CMP, A.ARM_INS_CMN}
OF = {**{getattr(A, f"ARM_REG_R{k}"): 1 << k for k in range(13)}, A.ARM_REG_LR: LR, **{A.ARM_REG_S0 + k: 15 << S0 + 4 * k for k in range(32)}, **{A.ARM_REG_D0 + k: D(k, k) for k in range(32)}, **{A.ARM_REG_Q0 + k: D(2 * k, 2 * k + 1) for k in range(16)}}

LOCAL = KEPT | CORE(0, 3) | D(0, 7)  # what a compiled function can get from or give to another one of the same library: numbers go in d0 to d7 between those that nobody else calls


INSIDE = "inside an IT block"
# What the check finds and what is right all the same: file -> address -> (what it finds, why it does no harm). A new line needs a proof, not a guess: somebody has to have run the code up to where the difference is gone.
HARMLESS = {}


def said(names):
    """The names of what is wrong, or the text that says it"""
    return names if isinstance(names, str) else " ".join([*dict.fromkeys(n for k, n in enumerate(NAMES) if names >> k & 1), *(n for n, bit in (("the memory", MEMORY), ("the place where it goes on", PC), ("sp", SP)) if names & bit)])


def lane(decoder, name, register):
    """The bytes of a register, or of one part of it: d3, d3[], d3[1]"""
    register, part, k = register.strip().partition("[")
    mask = OF.get(decoder.names.get(register), 0)
    if part and k != "]":
        size = int(name.partition(".")[2].strip("abcdefghijklmnopqrstuvwxyz")) // 8
        mask &= mask // 255 * ((1 << size) - 1 << size * int(k[:-1]))
    return mask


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
            loaded |= lane(decoder, name, r)
        read, written = read & CORE(0, 12), written & CORE(0, 12) | loaded  # capstone says that they are read, or nothing
    if name[0] == "v" and "{" not in i.op_str and "." in name:  # capstone leaves out, or takes for the whole register, the one part that a calculation takes for all
        to, *sources = (r.strip() for r in i.op_str.split(","))
        if sources and sources[-1][0] == "d" and sources[-1].endswith("]"):
            read = functools.reduce(lambda m, r: m | lane(decoder, name, r), sources, OF.get(decoder.names.get(to), 0) if name.startswith(("vmla", "vmls", "vfma", "vfms", "vqdmlal", "vqdmlsl", "vqrdmla", "vqrdmls")) else 0)
    if name.startswith(("vld", "vst")) and i.op_str.count("]") and i.op_str.rpartition("]")[2].startswith(", "):  # and that this address changes
        written |= OF.get(decoder.names.get(i.op_str.rpartition("[")[2].partition("]")[0].partition(":")[0]), 0)
    if name.startswith(("vpush", "vstm")):  # capstone leaves out what they store
        for r in i.op_str.partition("{")[2].partition("}")[0].split(","):
            read |= OF.get(decoder.names.get(r.strip()), 0)
    if name.startswith(("vzip", "vuzp", "vtrn", "vswp")):
        read = written = functools.reduce(lambda m, r: m | OF.get(decoder.names.get(r.strip()), 0), i.op_str.split(","), 0)
    if name.startswith("vext"):  # the end of one register and the beginning of the other
        to, a, b, k = (x.strip() for x in i.op_str.split(","))
        size, k = OF[decoder.names[to]].bit_count(), int(k[1:], 0) * int(name.partition(".")[2]) // 8
        read = sum(OF[decoder.names[r]] & OF[decoder.names[r]] // ((1 << size) - 1) * bits for r, bits in ((a, (1 << size) - (1 << k)), (b, (1 << k) - 1))) if a != b else OF[decoder.names[a]]
    if name.startswith(("veor", "eor", "sub")) and len({o.strip() for o in i.op_str.split(",")}) == 1:
        read = 0
    if name[0] == "v":
        if name.startswith(("vcmp", "vmsr")):
            written |= VFP
        elif name.startswith("vmrs"):
            read |= VFP
            if "nzcv" in i.op_str:
                written |= FLAGS
        elif name.startswith(("vmov.8", "vmov.16", "vmov.32")) and "[" in i.op_str.split(",")[0]:
            read, written = read & CORE(0, 12), lane(decoder, name, i.op_str.split(",")[0])  # the rest stays, which is no use of it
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
    if thumb and i.id == A.ARM_INS_B:  # a jump under a condition of its own
        how = Needed.condition(None, code[:i.size], True)
        read |= CONDITIONS[how] if how is not None else 0
    return read, written


reads_writes.of = [capstone.Cs(capstone.CS_ARCH_ARM, m) for m in (capstone.CS_MODE_ARM | capstone.CS_MODE_V8, capstone.CS_MODE_THUMB | capstone.CS_MODE_V8)]
for decoder in reads_writes.of:
    decoder.detail, decoder.names = True, {decoder.reg_name(r): r for r in OF}


APART = {"vand", "vorr", "veor", "vbic", "vorn", "vbsl", "vbit", "vbif", "vmvn", "vmov", "vadd", "vsub", "vmul", "vmla", "vmls", "vfma", "vfms", "vmax", "vmin", "vabs", "vneg", "vceq", "vcge", "vcgt", "vcle", "vclt", "vcvt", "vrecpe", "vrecps", "vrsqrte", "vrsqrts",
         "vshl", "vshr", "vqadd", "vqsub", "vhadd", "vrhadd", "vabd", "vaba", "vsra"}


@functools.lru_cache(1 << 20)
def lanes(code, thumb):
    """For instructions that work on each part of a vector for itself, or copy it: (first bit of the target, of each source, bytes, bytes of a part). A part of a source matters only when that part of the target does: compilers copy whole registers of which only one half was ever set."""
    i = next(reads_writes.of[thumb].disasm(code, 0x1000), None)
    name, _, kind = i.mnemonic.partition(".") if i else ("", "", "")
    if name not in APART or "[" in i.op_str or "{" in i.op_str:
        return None
    names = reads_writes.of[thumb].names
    to, *sources = [OF.get(names.get(r.strip()), 0) for r in i.op_str.split(",") if "#" not in r]
    if not to or not sources or any(m.bit_count() != to.bit_count() or not m >> S0 for m in sources):
        return None
    if name in ("vand", "vorr", "veor", "vbic", "vorn", "vbsl", "vbit", "vbif", "vmvn", "vmov"):
        part = 1
    elif i.op_str.strip()[0] == "s" or kind == "f64":  # one number
        part = to.bit_count()
    else:
        part = int(kind.partition(".")[0][1:] if kind[0].isalpha() else kind) // 8
    if name in ("vbsl", "vbit", "vbif", "vmla", "vmls", "vfma", "vfms", "vaba", "vsra"):
        sources.append(to)
    return (to & -to).bit_length() - 1, tuple({(m & -m).bit_length() - 1 for m in sources}), to.bit_count(), part


def taken_off(word):
    """Which of r4 to r11 and lr an entry of the table for exceptions takes from the stack, or None if it does not say so itself"""
    if word == 1 or word >> 24 != 0x80:
        return None
    codes, mask = [word >> 16 & 255, word >> 8 & 255, word & 255], 0
    while codes:
        c = codes.pop(0)
        if c >> 4 == 8 and codes:
            mask |= (c << 8 & 0xf00 | codes.pop(0)) << 4
        elif c >> 4 == 10:
            mask |= CORE(4, 4 + (c & 7)) | (c >> 3 & 1) << 14
        elif c in (0xb1, 0xb2, 0xb3, 0xc6, 0xc7, 0xc8, 0xc9) and codes:
            codes.pop(0)
    return mask


def compiled(code, starts):
    """Did a compiler make the function at this address? Then the table for exceptions has an entry for its beginning that says how to leave it. The linker leaves out an entry that is the same as the one before it. So a beginning without
    one counts, too, if the entry in front of it fits what the function puts on the stack. Functions by hand have no entry. A compiler's function that is not recognized counts as one by hand, which is the careful side."""
    elf = code.elf
    table = {(va + 8 * k + nt.sext(a, 31)) & 0xffffffff: b for t, off, va, _, size, *_ in elf.ph if t == 0x70000001 for k, (a, b) in enumerate(struct.iter_unpack("<II", elf.data[off:off + (size & ~7)]))}
    starts, entries = sorted(starts | set(table)), sorted(table)

    def made(start):
        if start in table:
            return table[start] != 1
        k = bisect.bisect(entries, start)
        if not k or start not in code.insns or not code.insns[start][0]:
            return False
        h, w = code.half(start), code.insns[start][1]
        mask = h & 0xff | (h >> 8 & 1) << 14 if h & 0xfe00 == 0xb400 else w & 0xffff if w is not None and w >> 16 == 0xe92d else 0
        return bool(mask & 0x4000) and taken_off(table[entries[k - 1]]) == mask & (CORE(4, 11) | 0x4000)
    known = {}

    def answer(pc):
        k = bisect.bisect_right(starts, pc)
        if not k:
            return False
        if starts[k - 1] not in known:
            known[starts[k - 1]] = made(starts[k - 1])
        return known[starts[k - 1]]
    return answer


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
                code.follow({(t, 1) for t in found})
                code.jumps[pc] = sorted(found), True
                code.lost.discard(pc)


class Needed:
    """Which registers are needed at each instruction of a program. careful: take everything as needed where the way leads out of what is known."""

    def __init__(self, code, seeds, careful=False):
        self.code, insns = code, code.insns
        starts = {a for a, _ in seeds} | {t for pc in code.jumps if kind(code, pc) == "call" for t in code.jumps[pc][0]}
        by_compiler, starts = self.by_compiler, starts = compiled(code, starts), sorted(starts)
        plt = range(code.elf.plt, code.elf.plt + 32 + 16 * (code.elf.dynamic.get(2, 0) // 8)) if code.elf.plt else ()
        unknown = (ALL, KEPT | CORE(0, 3) | SPOILT & ~(1 << 12)) if careful else (CORE(0, 3), KEPT)
        outside = (unknown[0] & ~(1 << 12), unknown[1] & ~(1 << 12))  # the table of the linker writes r12 itself
        self.convention = ALL if careful else KEPT | CORE(0, 3)
        self.rules = set()
        self.step, self.next, self.calls, self.puts, self.away, users = {}, {}, {}, {}, set(), collections.defaultdict(list)
        self.between, self.held = collections.Counter(), collections.Counter()  # what is needed from one instruction to another with the same condition, and not in front of the first; and what a return under that condition hands on
        unsure = {}  # d0 to d7 where a jump goes nobody knows where: needed as far as that function goes
        before, chain = None, []
        # When instructions depend on a condition, also those that set the flags again, and then a jump on the same or the opposite one follows, it goes one of its two ways only if they ran: else the flags are as they were.
        # What they wrote is needed from there and not from in front of them.
        self.ran, self.on, sure = {}, collections.defaultdict(list), None
        self.apart, run, goes_on = {}, [], None  # what lanes() says; the instructions with a condition right in front
        aims = {t for goes, _ in code.jumps.values() for t in goes}
        for pc, (thumb, w, conditional) in sorted(insns.items()):
            size = 2 if thumb and w is None else 4
            raw = code.d[code.elf.offset(pc):code.elf.offset(pc) + size]
            read, written = reads_writes(raw, thumb)
            if size == 2 and pc in code.conditions:  # in an IT block a short instruction leaves the flags alone, unless it compares
                h = code.half(pc)
                written &= ~0 if h >> 11 == 5 or h & 0xff00 == 0x4500 or h & 0xffc0 in (0x4200, 0x4280, 0x42c0) else ~FLAGS
            had, passes, targets, stops = 0, 0, *(code.jumps.get(pc) or ((), False))
            if raw[1:2] == b"\xb4" and size == 2 or raw[1:2] == b"\xb5" and size == 2:
                passes = read & KEPT
            elif thumb and w is not None and (w & 0xffffa000 == 0xe92d0000 or w & 0xffbf0f00 == 0xed2d0b00) or not thumb and w & 0xffff0000 == 0xe92d0000 or not thumb and w & 0xffbf0f00 == 0xed2d0b00:
                passes = read & KEPT
            read &= ~passes
            self.puts[pc] = written
            apart = lanes(raw, thumb) if size == 4 and read >> S0 and not conditional else None
            if apart:
                self.apart[pc] = apart
                read &= CORE(0, 14) | FLAGS
            how = code.conditions.get(pc) if thumb and conditional else self.condition(raw, thumb)
            if sure and sure[1] == pc and pc not in aims:
                if pc in code.jumps and kind(code, pc) == "jump" and how is not None and how >> 1 == sure[0] >> 1 and (not thumb or not conditional):
                    for t in targets if how == sure[0] else [pc + size]:
                        left = self.ran[pc, t] = functools.reduce(lambda m, c: m | c[1], sure[2], 0)
                        for p, wrote in [(pc, 0), *reversed(sure[2])]:
                            left &= ~wrote
                            if left:
                                self.on[p].append((left, t))
                    sure = None
                elif how is None and not written & FLAGS and pc not in code.jumps:
                    sure = sure[0], pc + size, sure[2] + [(pc, 0)]
                elif how == sure[0] and pc not in code.jumps:
                    sure = how, pc + size, sure[2] + [(pc, written)]
                else:
                    sure = None
            elif sure and sure[1] == pc:
                sure = None
            if sure is None and how is not None and pc not in code.jumps and how < 14:
                sure = how, pc + size, [(pc, written)]
            if conditional:  # what comes from right in front, under the same condition, comes from there only
                how = code.conditions.get(pc) if thumb else w >> 28
                if (pc, how) != before or pc in aims:
                    chain = []
                had = functools.reduce(lambda m, c: m | c[1], chain, 0)
                left, hands = read & had, had if pc in code.jumps and kind(code, pc) == "return" else 0
                for p, wrote in [(pc, 0), *reversed(chain)]:
                    left, hands = left & ~wrote, hands & ~wrote
                    self.between[p] |= left
                    self.held[p] |= hands
                read &= ~had
                chain = [] if written & FLAGS else chain + [(pc, written)]
                before = pc + size, how
                # What was written under the opposite condition as well does not come from further away
                run = (run if pc == goes_on and pc not in aims else []) + [(pc, how, written)]
                both = written & functools.reduce(lambda m, c: m | c[2], (c for c in run if c[1] == how ^ 1), 0) if pc + size in insns and pc not in code.jumps else 0
                early = 0
                for p, other, wrote in run if both else ():
                    if early:
                        self.on[p].append((early, pc + size))
                    early |= wrote & both if other == how ^ 1 else 0
                goes_on = pc + size
                if written & FLAGS:
                    run = []
                written = both
                read |= CONDITIONS[code.conditions[pc]] if pc in code.conditions else FLAGS if thumb else 0
            elif before and before[0] == pc and thumb and w is None and raw[1] == 0xbf and raw[0] & 15:
                before = pc + size, before[1]  # one more IT
                goes_on = pc + size if goes_on == pc and pc not in aims else None
                chain = chain + [(pc, 0)]
            after = pc + size if pc + size in insns and not (stops and not conditional) else None
            what = kind(code, pc) if pc in code.jumps or thumb and w is None and code.half(pc) & 0xff80 == 0x4780 or not thumb and w & 0x0ffffff0 == 0x012fff30 else ""
            goes = [after] if after is not None else []
            if what == "call":
                inside = [t for t in targets if t in insns and t not in plt]
                rules = not careful and bool(inside) and by_compiler(pc)  # such a caller keeps to the convention: it gives nobody a value in r12 or in the flags, and expects none there
                self.rules.update({pc} if rules else ())
                self.calls[pc] = inside, after, read | (0 if inside else outside[0] if targets else unknown[0]) & ~LR, (~0 if inside else outside[1] if targets else unknown[1]) & ~LR
                for t in inside:
                    users[t].append(pc)
                written = 0
            else:
                goes += [t for t in targets if t in insns]
                if targets and any(t not in insns for t in targets) or what == "away":
                    read |= unknown[0]
                    passes |= KEPT
                    self.away.add(pc)
                elif what == "lost":  # inside the function, to a place that nobody knows
                    k = bisect.bisect(starts, pc)
                    read = every = ALL if careful or not k else self.used(starts[k - 1], min(starts[k] if k < len(starts) else pc + 4096, pc + 0x10000), thumb) | KEPT | CORE(0, 3)
                    if not careful:
                        read, unsure[pc] = every & ~D(0, 7), every & D(0, 7)
                elif what == "return":
                    passes |= ALL & ~written & ~had
            self.step[pc], self.next[pc] = (read, ~written & ALL, passes), goes
            for t in goes:
                users[t].append(pc)
        # Which of d0 to d7 a function can give back: what it writes, or one that it calls
        self.gives = gives = {}
        within = {}
        for t in {t for pc in self.rules for t in self.calls[pc][0]}:
            seen, todo = set(), [t]
            while todo:
                pc = todo.pop()
                if pc not in seen:
                    seen.add(pc)
                    todo += self.next[pc]
            gives[t] = functools.reduce(lambda m, pc: m | self.puts[pc] & D(0, 7), seen, 0)
            within[t] = {f for pc in seen if pc in self.calls for f in self.calls[pc][0]}
        more = True
        while more:
            more = False
            for t, inside in within.items():
                out = functools.reduce(lambda m, f: m | gives.get(f, D(0, 7)), inside, gives[t])
                more |= out != gives[t]
                gives[t] = out
        # Twice: what stays the same until the end of a function counts as needed only if somebody wants it there, which the first time says
        for last in (None,) if careful else (None, 1):
            last = last and self.wanted
            # What the program reads from here to the end of the function, and what is still the same at the end
            self.reads, self.stays, self.maybe = reads, stays, maybe = [dict.fromkeys(insns, 0) for _ in range(3)]
            todo = collections.deque(sorted(insns, reverse=True))
            waiting = set(todo)
            by_hand = {t for pc in code.jumps if not by_compiler(pc) for t in code.jumps[pc][0]}
            self.begins = begins = set() if careful else {pc for pc in starts if pc in insns and (by_compiler(pc) or pc not in by_hand)}  # functions that only get what the convention allows: compiled, or called only by such
            while todo:
                pc = todo.popleft()
                waiting.discard(pc)
                r = s = m = 0
                for t in self.next[pc]:
                    from_far = ~self.ran.get((pc, t), 0)
                    r |= reads[t] & from_far
                    s |= stays[t] & from_far
                    m |= maybe[t] & from_far
                read, kept, passes = self.step[pc]
                if pc in self.calls:
                    inside, after, given, through = self.calls[pc]
                    known = 0
                    rules = LOCAL if pc in self.rules else ~LR
                    for t in inside:
                        given |= reads[t] & rules
                        known |= stays[t] & (LOCAL & (~D(0, 7) | gives[t]) if pc in self.rules else ~0)
                    m = 0 if pc in self.rules else m
                    through = through & (known if inside else ALL)
                    r, s = given | r & through, s & through
                if pc in self.apart:
                    read |= self.parts(pc, r | (s if last is None else s & last[pc]) | m)
                new = read | r & kept, s & kept | passes, unsure.get(pc, 0) | m & kept
                if pc in begins:
                    new = new[0] & (CORE(0, 3) | D(0, 7) | LR), new[1] & (LOCAL | LR), 0  # it saves the others, but has no use for what is in them
                if new != (reads[pc], stays[pc], maybe[pc]):
                    reads[pc], stays[pc], maybe[pc] = new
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
                            give(t, self.at(self.calls[pc][1], wanted[pc]) & (LOCAL & (~D(0, 7) | gives[t]) if pc in self.rules else ~LR))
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

    def parts(self, pc, behind):
        """What an instruction reads that works on each part for itself, when these are needed behind it"""
        to, sources, size, part = self.apart[pc]
        need = behind >> to & (1 << size) - 1
        need = sum((1 << part) - 1 << k for k in range(0, size, part) if need >> k & (1 << part) - 1)
        return functools.reduce(lambda m, f: m | need << f, sources, 0)

    def condition(self, raw, thumb):
        """The condition of an instruction itself, without that of an IT block"""
        h = struct.unpack(f"<{len(raw) // 2}H", raw)
        if not thumb:
            return h[1] >> 12 if h[1] >> 12 < 14 else None
        how = h[0] >> 8 & 15 if h[0] >> 12 == 13 else h[0] >> 6 & 15 if h[0] >> 11 == 30 and h[1] & 0xd000 == 0x8000 else 15
        return how if how < 14 else None

    def at(self, pc, wanted=None, always=False):
        """always: without what is needed only when the condition of the instructions right in front was true"""
        if always:
            return self.reads[pc] | self.maybe[pc] | self.stays[pc] & self.wanted[pc]
        behind = functools.reduce(lambda m, x: m | self.at(x[1]) & x[0], self.on[pc], 0) if pc in self.on else 0
        return behind | self.reads[pc] | self.maybe[pc] | self.between[pc] | (self.stays[pc] | self.held[pc]) & (self.wanted[pc] if wanted is None else wanted)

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


LIMIT = 1000000  # instructions of a piece
HEAP, STACK, HOME, BASE = 0x60000000, 0x7f000000, 0x7ff10000, 0x10000000
UC_CORE = [*(UC_ARM_REG_R0 + k for k in range(13)), UC_ARM_REG_LR, UC_ARM_REG_SP]
UC_D = [UC_ARM_REG_D0 + k for k in range(32)]
UC_ALL = (ctypes.c_int * 47)(*UC_CORE, *UC_D)  # all of them with one call
VALUES = struct.Struct("<15I32Q")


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
        self.values = ctypes.create_string_buffer(VALUES.size)
        self.at = (ctypes.c_void_p * 47)(*(ctypes.addressof(self.values) + (4 * k if k < 15 else 60 + 8 * (k - 15)) for k in range(47)))
        uc.hook_add(UC_HOOK_MEM_UNMAPPED, self.unmapped)
        uc.hook_add(UC_HOOK_BLOCK, self.block, None, BASE + text[0], BASE + text[1] - 1)

    def unmapped(self, uc, access, at, size, value, _):
        if access == UC_MEM_FETCH_UNMAPPED:
            self.gone = at  # a return
        if access == UC_MEM_FETCH_UNMAPPED or len(self.extra) > 400:  # libvpx has 320 loads in one piece, each in another page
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
        if not self.start <= at < self.end:
            uc.emu_stop()

    def run(self, start, thumb, end, state):
        """From start until it comes to a place in the text outside of start to end. end=None: to the first place in the text behind start."""
        uc = self.uc
        core, self.memory, numbers, upper, flags = state
        self.start, self.end = BASE + start, BASE + (start + 1 if end is None else end)
        for page in self.extra:
            uc.mem_unmap(page, 0x1000)
        self.extra = {}
        uc.mem_write(HEAP, self.memory)
        uc.mem_write(STACK - 0x800, self.memory[:0x1000])
        uc.mem_write(HOME, struct.pack("<16Q", *upper) + bytes(64))
        uc.reg_write(UC_ARM_REG_CPSR, 0x10 | thumb << 5 | (flags & 15) << 28 | (flags >> 8 & 15) << 16)  # first, as another mode has another stack
        VALUES.pack_into(self.values, 0, *core, *numbers, *upper)
        uclib.uc_reg_write_batch(uc._uch, UC_ALL, self.at, len(UC_ALL))
        uc.reg_write(UC_ARM_REG_FPSCR, 0x03000000 | (flags >> 4 & 15) << 28)
        self.gone = None
        single = end in (start + 2, start + 4)
        if end is not None and not single:
            uc.ctl_flush_tb()  # a piece that was translated for another run can go past the end of this one
        try:
            uc.emu_start(BASE + start | thumb, 0xfffffffe if end is None else BASE + end, 0, 1 if single else LIMIT)
        except UcError:
            if self.gone is None:
                raise
        cpsr = uc.reg_read(UC_ARM_REG_CPSR)
        out = Result()
        uclib.uc_reg_read_batch(uc._uch, UC_ALL, self.at, len(UC_ALL))
        values = VALUES.unpack_from(self.values)
        out.pc, out.core, out.d = (uc.reg_read(UC_ARM_REG_PC) if self.gone is None else self.gone) - BASE, values[:15], values[15:]
        out.flags, out.home = [cpsr >> 28, cpsr >> 16 & 15, uc.reg_read(UC_ARM_REG_FPSCR) >> 28], struct.unpack("<16Q", uc.mem_read(HOME, 128))
        out.memory = [bytes(uc.mem_read(HEAP, 0x4000)), *(bytes(uc.mem_read(page, 0x1000)) for page in sorted(self.extra))]
        out.stack = bytes(uc.mem_read(STACK - 0x800, 0x1000))
        return out


class Result:
    pass


@functools.lru_cache(64)
def state(seed):
    """Values for r0 to r12, lr and sp, the memory, d0 to d31 and the flags. All are different, so that one in the wrong place is seen."""
    rng = random.Random(seed)
    address = lambda: HEAP + 0x1000 + rng.randrange(0x200) * 16
    number = lambda: struct.unpack("<Q", struct.pack("<2f", *(rng.choice([1, 2, 3, 5, 0.5, 0.25, 7, 100]) * rng.choice([1, -1]) + k * 0.125 for k in range(2))))[0]
    core = [address() + 16 * k for k in range(14)] + [STACK]
    return core, struct.pack("<4096I", *(address() for _ in range(4096))), [number() + k for k in range(32)], rng.getrandbits(12)


def true(condition, flags):
    n, z, c, v = (flags >> k & 1 for k in (3, 2, 1, 0))
    return [z, c, n, v, c and not z, n == v, n == v and not z, 1][condition >> 1] != (condition & 1)


def differs(old, new, unit, insns, seeds=(2, 3, 4, 5)):
    """For each run: where the two go on, what has another value there, was the condition true. The new code has d16 to d31 in the thread's page. Every condition is true in half of the runs."""
    start, end, thumb, condition = unit
    found = []
    for turn, seed in enumerate(seeds):
        core, memory, d, flags = state(seed)
        if condition is not None and condition < 14:
            flags = next(f for f in (flags ^ k for k in range(16)) if true(condition, f) == (turn & 1))
        a = new.run(start, thumb, end, (core, memory, d[:16], d[16:], flags))
        # The new code can take more along than the piece. Under a condition it does so only when that was true
        limit = max(end, a.pc) if end is not None and a.pc in insns and a.pc < end + 256 else end if end is not None else a.pc
        b = old.run(start, thumb, limit, (core, memory, d[:16], d[16:], flags))
        if a.pc != b.pc:
            return [(start, PC, True)]
        out = sum(1 << k if k < 14 else SP for k in range(15) if a.core[k] != b.core[k])
        x = a.flags[0] ^ b.flags[0]
        out |= (N if x & 8 else 0) | (Z if x & 4 else 0) | (C if x & 2 else 0) | (V if x & 1 else 0) | (GE if a.flags[1] != b.flags[1] else 0) | (VFP if a.flags[2] != b.flags[2] else 0)
        for n in range(32):
            # What the translation left to the kernel runs here with real registers: the kernel takes them from the page
            x = (a.d[n] if n < 16 or a.home[n - 16] == d[n] else a.home[n - 16]) ^ b.d[n]
            out |= sum(1 << S0 + 8 * n + k for k in range(8) if x >> 8 * k & 255) if x else 0
        low = min(b.core[14], core[14]) - (STACK - 0x800)
        if a.memory != b.memory or a.stack[max(low, 0):] != b.stack[max(low, 0):]:
            out |= MEMORY
        found.append((a.pc, out, condition is None or condition > 13 or bool(turn & 1)))
    return found


def branch(code, new, pc, thumb):
    """Does the new instruction at pc lead away?"""
    if thumb:
        h = struct.unpack_from("<HH", new, pc)
        return h[0] & 0xf800 == 0xf000 and h[1] & 0x8000 != 0 and h[1] & 0x5000 in (0x1000, 0)
    return struct.unpack_from("<I", new, pc)[0] & 0x0f000000 == 0x0a000000


def calls(before, new, starts, walk, report, name):
    """The step in front of the translation, neon_patch_image.improved(), gives calls other targets and functions other code. Does somebody need a register behind such a call that the old function never changes and the new one can?"""
    old, errors = nt.Code(nt.Elf(before)), []
    old.follow(walk - starts, jumps=False)
    old.follow(starts)
    tables(old)
    old = Needed(old, starts)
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
    code = nt.Code(elf)
    code.follow(walk - starts, jumps=False)
    code.follow(starts)
    tables(code)
    needed = Needed(code, starts)
    errors = calls(first, needed, starts, walk, report, name) if first != original else []
    text = min(a for a, _ in elf.text), max(b for _, b in elf.text)
    changed = set()
    for pc, (thumb, w, _) in code.insns.items():
        size, o = 2 if thumb and w is None else 4, elf.offset(pc)
        if original[o:o + size] != translated[o:o + size]:
            changed.add(pc)
    if not changed:
        return errors, (0, 0, 0, 0)
    blocks = {}  # instruction in an IT block -> the address of the IT, that of the end, the condition
    for pc, (thumb, w, _) in code.insns.items():
        h = code.half(pc)
        if thumb and w is None and h & 0xff00 == 0xbf00 and h & 15:
            inside, at = [], pc + 2
            for _ in range(4 - ((h & -h & 15).bit_length() - 1)):
                inside.append(at)
                at += 2 if code.half(at) >> 11 < 0b11101 else 4
            blocks.update((p, (pc, at, h >> 4 & 15)) for p in inside)
            for p in inside[:-1]:
                if p in changed and branch(code, translated, elf.offset(p), True):
                    errors.append((p, p, INSIDE))
                    report(f"{name}: the jump at 0x{p:x} is inside an IT block, but not its last instruction")
            if any(p not in code.conditions for p in inside if p in code.insns):
                errors.append((pc, pc, "no condition"))
                report(f"{name}: the walk did not see that instructions behind 0x{pc:x} have a condition")
    old, new = Runner(original, text), Runner(translated, text)
    careful = Needed(code, starts, True)
    convention, failed, done, behind, stated = 0, [], 0, -1, []
    targets = {t for goes, _ in code.jumps.values() for t in goes}
    for pc in sorted(changed):
        if pc < behind:
            continue  # inside the piece that ran last
        thumb, w, _ = code.insns[pc]
        size = 2 if thumb and w is None else 4
        leaves = branch(code, translated, elf.offset(pc), thumb)
        if pc in blocks:
            unit = blocks[pc][0], blocks[pc][1], True, blocks[pc][2]
        else:
            unit = pc, None if leaves else pc + size, thumb, None if thumb else w >> 28
        try:
            runs = differs(old, new, unit, code.insns)
        except (UcError, KeyError) as e:
            failed.append((pc, f"{type(e).__name__} {e}"))
            continue
        done += 1
        to = runs[0][0]
        behind = to if leaves and to > pc and pc not in blocks and not any(p in code.jumps for p in range(pc, min(to, pc + 4096), 2)) else unit[1] or pc  # what the jump replaced
        # Who jumps into what the new jump replaced finds the old instructions, which are looked at one by one from there. But not if it is the jump itself that lies there
        inside = [p for p in range(pc + 2, behind, 2) if p in targets] if leaves and pc not in blocks else []
        if inside and inside[0] < pc + 4:
            errors.append((pc, inside[0], "a way into the jump"))
            report(f"{name}: somebody jumps to 0x{inside[0]:x}, into the jump at 0x{pc:x}")
        behind = min([behind, *inside])
        wrong = rests = 0
        for t, bad, sure in runs:
            if t not in code.insns:  # the piece ends with a return
                t = max((p for p in range(unit[0], behind, 2) if p in code.insns and p in code.jumps), default=pc)
            fault = bad & (needed.at(t, always=not sure) | MEMORY | PC | SP)
            wrong, to = wrong | fault, t if fault else to
            rests |= bad & careful.at(t) & ~UPPER
        if wrong:
            errors.append((pc, to, wrong))
            stated.append((pc, to, wrong))
        elif rests:
            convention += 1
    for pc, to, wrong in stated[:20]:
        report(f"{name}: behind the code at 0x{pc:x} there is something else in {said(wrong)}, needed at 0x{to:x}")
    for pc, why in failed[:5]:
        report(f"{name}: 0x{pc:x} did not run: {why}")
    listed = HARMLESS.get(name, {})
    return [e for e in errors if listed.get(e[0], ("",))[0] != said(e[2])], (len(changed), done, convention, len(failed))
