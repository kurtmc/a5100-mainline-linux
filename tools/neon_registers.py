"""Give the registers d16 to d31 of a function places among d0 to d7, for neon_translate.py.

Android's libraries are compiled for a processor with 32 doubleword registers, and this one has 16. But a function whose numbers travel in core registers (which is Android's convention) has no use for most of d0 to d7,
and like d16 to d31 they belong to nobody across a call. So the same instruction with another register number does the work, at full speed and in the same place.

A function here is everything that jumps connect. It keeps its registers if its flow is not known for certain, if values in d16 to d31 come in, go out or outlive a call, or if it leaves with a jump to an address in a
register while the library passes numbers in d0 to d7 (Skia's stages do that). Where nobody knows which function a call leads to, it can take or give back only numbers that somebody has put there."""
import collections, os, subprocess

# Masks here have two bits for each doubleword, one for each half: bit n is s<n> for the lower ones.
UPPER, FIRST, RESULTS, VOLATILE, SAVED = 0xffffffff << 32, 3, 0xff, 0xffff, 0xffff0000
LOOSE, ALL = VOLATILE | UPPER, (1 << 64) - 1  # what a call may change


def d(n, count=1):
    return ((1 << 2 * count) - 1) << 2 * n & (1 << 64) - 1


def s(n, count=1):
    return ((1 << count) - 1) << n & (1 << 64) - 1


def whole(mask):
    """All halves of the doublewords in the mask."""
    return (mask | mask >> 1) & 0x5555555555555555 | ((mask | mask >> 1) & 0x5555555555555555) << 1


def spread(mask):
    """From a mask of doublewords to one of halves."""
    out = 0
    while mask:
        k = mask & -mask
        out |= 3 * k * k
        mask ^= k
    return out


def vfp(w):
    """What a VFP instruction reads and writes: (read, written). None if it is none. The moves between NEON lanes and core registers are not here."""
    if w >> 28 == 15 or w & 0x0c000e00 != 0x0c000a00:
        return None
    double = w >> 8 & 1
    if double:
        reg, a, b, c = d, w >> 18 & 16 | w >> 12 & 15, w >> 3 & 16 | w >> 16 & 15, w >> 1 & 16 | w & 15
    else:
        reg, a, b, c = s, w >> 11 & 30 | w >> 22 & 1, w >> 15 & 30 | w >> 7 & 1, w << 1 & 30 | w >> 5 & 1
    if w & 0x0fe00000 == 0x0c400000:  # two core registers
        r = reg(c) if double else s(c, 2)
        return (r, 0) if w >> 20 & 1 else (0, r)
    if w & 0x0e000000 == 0x0c000000:
        r = reg(a) if w & 0x01200000 == 0x01000000 else d(a, (w & 0xff) // 2) if double else s(a, w & 0xff)
        return (0, r) if w >> 20 & 1 else (r, 0)
    if w >> 4 & 1:  # one core register
        if double:
            r = s(2 * b + (w >> 21 & 1))
        else:
            r = 0 if w >> 21 & 7 else s(b)  # or the status register
        return (r, 0) if w >> 20 & 1 else (0, r)
    what, how = w >> 20 & 0xb, w >> 16 & 15
    if what != 0xb:
        return reg(b) | reg(c) | (reg(a) if what in (0, 1, 9, 10) else 0), reg(a)  # 0, 1, 9 and 10 add to what is there
    sd, sm = s(w >> 11 & 30 | w >> 22 & 1), s(w << 1 & 30 | w >> 5 & 1)
    dd, dm = d(w >> 18 & 16 | w >> 12 & 15), d(w >> 1 & 16 | w & 15)
    if not w >> 6 & 1:
        return 0, reg(a)  # a constant
    if how == 7 and w >> 7 & 1:  # between the two sizes
        return (dm, sd) if double else (sm, dd)
    if how == 8:  # from an integer
        return sm, reg(a)
    if how in (12, 13):  # to an integer
        return reg(c), sd
    if how in (4, 5):  # compare
        return reg(a) | (0 if how == 5 else reg(c)), 0
    if how in (10, 11, 14, 15):  # fixed point
        return reg(a), reg(a)
    if how in (2, 3):  # half precision
        return sm | dm | sd | dd, sd
    return reg(c), reg(a)


def lane(i):
    """Does this instruction only put something into a part of its register? Then what was there before is not a value that it needs."""
    return i & 0x0f900f10 == 0x0e000b10 or i & 0xffb00000 == 0xf4a00000 and i & 0xc00 != 0xc00


class Registers:
    """(read, only kept, written) for each VFP or NEON instruction."""

    def __init__(self, uses, project):
        tool, source, header = f"{project}/build/neon/needs", f"{project}/tools/neon_needs.c", f"{project}/mainline/neon/neon.h"
        if not os.path.exists(tool) or os.path.getmtime(tool) < max(map(os.path.getmtime, (source, header))):
            subprocess.run(["gcc", "-O2", "-w", f"-I{project}/mainline/neon", source, "-lm", "-o", f"{tool}.{os.getpid()}"], check=True)
            os.replace(f"{tool}.{os.getpid()}", tool)
        self.of, words = {}, sorted(uses.of)
        said = subprocess.run([tool], input="\n".join(f"{w:x}" for w in words), capture_output=True, text=True, check=True).stdout.split("\n")
        for w, line in zip(words, said):
            known, looks, written, *_ = uses.of[w]
            if w >> 28 != 15 and w & 0x0f000f10 != 0x0e000b10:
                self.of[w] = vfp(w)[0], 0, vfp(w)[1]
            elif w >> 28 != 15:
                n = w >> 3 & 16 | w >> 16 & 15
                if w >> 20 & 1:
                    self.of[w] = d(n), 0, 0
                elif w >> 23 & 1:
                    self.of[w] = 0, 0, d(n, 1 + (w >> 21 & 1))
                else:
                    self.of[w] = (0, 0, s(2 * n + (w >> 21 & 1))) if not w & 0x00400060 else (0, d(n), d(n))
            elif not known:
                self.of[w] = None
            else:
                needs, kept = (int(x, 16) for x in line.split())
                if w & 0xffb00010 != 0xf2b00000:  # only VEXT has sources that it does not need
                    needs |= looks & ~written
                if not lane(w):
                    needs, kept = needs | kept, 0
                self.of[w] = spread(needs), spread(kept), spread(written)
        # Where a register is source and target, only the form with separate ones tells what the source is for. It does not exist for multiplications by one lane
        far = {w: canonical(w) for w in words if self.of[w] and w >> 28 == 15 and fields(w) != "dn"}
        self.of.update({w: tuple(moved(mask, c, w) for mask in self.of[c]) for w, c in far.items() if c != w})

    def __getitem__(self, w):
        if w not in self.of:
            r = vfp(w)
            self.of[w] = (r[0], 0, r[1]) if r else (0, 0, 0)
        return self.of[w]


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


class Function:
    def __init__(self):
        self.places, self.calls, self.tails, self.why, self.writes = set(), [], [], "", None


def handles(code, pc, r):
    """What the instruction at pc does with core register r, which is 12 or 14: "writes" it, or "none". Whatever could be a use counts as "reads"."""
    thumb, w, conditional = code.insns[pc]
    if thumb and w is None:
        h = code.half(pc)
        if h & 0xfc00 == 0x4400:
            to, source, what = h >> 4 & 8 | h & 7, h >> 3 & 15, h >> 8 & 3
            if what == 3:
                return "reads" if source == r else "none"
            return "reads" if source == r or to == r and what != 2 else "writes" if to == r and not conditional else "none"
        return "reads" if r == 14 and h & 0xff00 == 0xb500 else "none"
    places = [w >> k & 15 for k in (0, 8, 12, 16)]
    if w & 0x0c000e00 == 0x0c000a00 and w >> 25 & 1 and not w >> 4 & 1 or (w & 0xef000000 == 0xef000000 if thumb else w >> 25 == 0x79):
        return "none"  # no core register at all
    if thumb and w & 0xf8008000 == 0xf0008000:
        return "reads" if w & 0xffe0d000 == 0xf3808000 and w >> 16 & 15 == r else "none"  # MSR, else a jump
    if not thumb and w & 0x0e000000 == 0x0a000000 or not thumb and w >> 25 == 0x7d:
        return "none"
    if thumb and w & 0xfe400000 == 0xe8000000 or not thumb and w & 0x0e000000 == 0x08000000:  # many registers at once
        if w >> 16 & 15 == r or not w >> 20 & 1 and w >> r & 1:
            return "reads"
        return "writes" if w >> r & 1 and not conditional and (thumb or w >> 28 == 14) else "none"
    if r not in places:
        return "none"
    if conditional or not thumb and w >> 28 != 14:
        return "reads"
    if thumb:
        if w >> 8 & 15 == r and (w & 0xfe000000 == 0xea000000 or w & 0xfa008000 == 0xf0000000 or w & 0xfbf08000 == 0xf2400000):  # with a register or a constant
            others = [w & 15] if w >> 25 == 0x75 else []
            others += [] if w & 0xfbf08000 == 0xf2400000 else [w >> 16 & 15]
            return "reads" if r in others else "writes"
        if w >> 12 & 15 == r and w >> 16 & 15 != r and (w & 0xfff00000 == 0xf8d00000 or w & 0xfff00000 in (0xf8500000, 0xf8900000, 0xf8b00000, 0xf8100000, 0xf8300000) and (w & 0x800 or w & 15 != r)):
            return "writes"
    elif w >> 12 & 15 == r and w >> 16 & 15 != r and (w & 0x0e000000 == 0x02000000 and w & 0x01900000 != 0x01000000 or w & 0x0ff00000 == 0x03000000 or w & 0x0e100000 == 0x04100000 or w & 0x0e000010 == 0 and w & 15 != r and w & 0x01900000 != 0x01000000):
        return "writes"
    return "reads"


def names(code, pc, r):
    """Can the instruction at pc have core register r in it, and not only a number that looks like it? For those where handles() says "reads"."""
    thumb, w, _ = code.insns[pc]
    if thumb and w is None:
        return True
    rn, rt, rd, rm = (w >> k & 15 == r for k in (16, 12, 8, 0))
    if w & 0xfe400000 == 0xe8000000 if thumb else w & 0x0e000000 == 0x08000000:  # many registers at once
        return rn or bool(w >> r & 1)
    if w & 0x0c000e00 == 0x0c000a00:  # the VFP unit: an address, or one or two registers for a number
        return rn if not w >> 25 & 1 and w & 0x0fe00000 != 0x0c400000 else rn or rt
    if w & 0xff100000 == 0xf9000000 if thumb else w & 0xff100000 == 0xf4000000:  # NEON's loads and stores
        return rn or rm
    if thumb:
        if w & 0xfa008000 == 0xf0000000:
            return rd or rn and w & 0xfb700000 != 0xf2400000 and w & 0xfbf00000 != 0xf2c00000
        if w & 0xfe000000 == 0xf8000000:
            return rn or rt or rm and not w & 0x800800 and w >> 16 & 15 != 15
        if w & 0xfe400000 == 0xe8400000 and w & 0x01200000:
            return rn or rt or rd
        return rn or rt and w >> 25 != 0x75 or rd or rm
    if w & 0x0e000000 == 0x02000000:
        return rt or rn and w & 0x0fb00000 != 0x03000000
    if w & 0x0e000000 == 0x04000000:
        return rn or rt
    return rn or rt or rm or rd and bool(w & 0x90)


class Functions:
    """The functions of a program around the places in touched."""

    def __init__(self, code, touched, entries):
        self.code, self.entries, self.sources, self.of, self.all = code, entries, collections.defaultdict(list), {}, []
        for pc, (targets, _) in code.jumps.items():
            if targets and kind(code, pc) != "call":
                for t in targets:
                    self.sources[t].append(pc)
        self.calls = {pc for pc in code.insns if self.may_call(pc) and kind(code, pc) == "call"}
        for pc in touched:
            if pc not in self.of:
                self.grow(pc)

    def may_call(self, pc):
        thumb, w, _ = self.code.insns[pc]
        if thumb and w is None:
            return self.code.half(pc) & 0xff80 == 0x4780
        return pc in self.code.jumps or not thumb and w & 0x0ffffff0 == 0x012fff30

    def after(self, pc):
        """Where the program goes on behind pc without a jump, or None."""
        thumb, w, conditional = self.code.insns[pc]
        if not conditional and pc in self.code.jumps and self.code.jumps[pc][1]:
            return None
        a = pc + (2 if thumb and w is None else 4)
        return None if pc in self.calls and (a in self.entries or self.nothing(a)) else a  # a call that does not return, at the end of a function

    def nothing(self, pc):
        """Is there no code at pc, or only instructions that do nothing in front of data?"""
        for _ in range(3):
            if pc not in self.code.insns:
                return True
            thumb, w, _ = self.code.insns[pc]
            if not (thumb and w is None and self.code.half(pc) in (0xbf00, 0x46c0) or not thumb and w == 0xe320f000):
                return False
            pc += 2 if thumb else 4
        return False

    def grow(self, start):
        code, f, todo = self.code, Function(), [start]
        self.all.append(f)
        while todo:
            pc = todo.pop()
            if pc in f.places:
                continue
            if pc not in code.insns:
                f.why = f.why or "unknown code"
                continue
            f.places.add(pc)
            self.of[pc] = f
            a = self.after(pc)
            if a is not None:
                todo.append(a)
            if pc in self.calls:
                f.calls.append(pc)
            elif pc in code.jumps:
                targets, stops = code.jumps[pc]
                for t in targets:
                    if t in self.entries:
                        f.tails.append((pc, t))
                    else:
                        todo.append(t)
                k = kind(code, pc)
                if k == "lost":
                    f.why = f.why or "unknown jump"
                elif k == "away":
                    f.tails.append((pc, None))
            for b in (pc - 2, pc - 4):
                if b in code.insns and self.after(b) == pc:
                    todo.append(b)
            if pc not in self.entries:
                todo += self.sources[pc]


class Place:
    """One or more instructions in a row. all, strict, own: the registers that they (need, write), as Flow wants them; puts: what they write. leads: a call or a jump to another function. leaves: the function can end here."""

    def __init__(self, program, f, pc):
        functions, code = program.functions, program.code
        a = functions.after(pc)
        self.next, self.leads, self.leaves, self.alone = [a] if a in f.places else [], pc in functions.calls, False, pc in functions.calls or pc in functions.entries or pc in code.jumps
        if pc in code.jumps and pc not in functions.calls:
            targets = code.jumps[pc][0]
            self.next += [t for t in targets if t in f.places]
            away = any(t not in f.places for t in targets)
            self.leads, self.leaves = away or kind(code, pc) == "away", away or not targets
        read, kept, written = program.uses(pc)
        self.near = program.covered(pc)
        self.takes = (read | kept) & self.near
        read, kept = read & ~self.near, kept & ~self.near
        self.puts = written & LOOSE
        sure = 0 if program.maybe(pc) else ~0
        self.all = read | kept, written & ~kept & sure
        if program.words.get(pc) and program.registers[program.words[pc]] is None:
            read, written = 0, 15 << 2 * (number(program.words[pc], "d") & 30)  # the instructions for encryption, which run nowhere here
        self.strict = read, whole(written) & sure
        self.own = 0 if program.words.get(pc, 0) & 0x0e100000 == 0x0c000000 else read, self.strict[1]  # but not to store them

    def join(self, other):
        for k in "all", "strict", "own":
            (r, w), (s, x) = getattr(self, k), getattr(other, k)
            setattr(self, k, (r | s & ~w, w | x))
        self.puts |= other.puts
        self.next = other.next


class Flow:
    """Which registers have values that are still needed, in front of and behind each place of a function. A call changes d0 to d7, but not d16 to d31 here, so that values in them that outlive one are found.
    strict: an instruction that writes a part of a register gets nothing from the rest. own: only what the function's own calculations need."""

    def __init__(self, program, f, strict=False, own=False, places=None):
        """places: where to look. From program.places(f) come the first ones of the straight pieces of the function, which is enough for what goes in and out."""
        functions, code = program.functions, program.code
        places = self.places = places or program.places(f, False)
        given = self.given = program.given(f, places)
        self.before, users = dict.fromkeys(places, 0), collections.defaultdict(list)
        self.extra, flow = {}, {}
        for pc, place in places.items():
            for t in place.next:
                users[t].append(pc)
            if own:
                extra = program.taken_by(pc) if place.leads else 0
            elif pc in functions.calls:
                extra = program.wanted_by(pc, given)
            elif place.leaves:
                extra = program.wanted_behind(f, pc, given) | (program.wanted_by(pc, given) if place.leads else 0)
            else:
                extra = 0
            if place.leaves:
                extra &= ~place.near
            self.extra[pc] = extra
            read, written = place.own if own else place.strict if strict else place.all
            if pc in functions.calls:
                written = program.lost_by(pc)
            flow[pc] = extra | read, ~written
        todo, waiting, before = list(places)[::-1], set(places), self.before
        while todo:
            pc = todo.pop()
            waiting.discard(pc)
            read, kept = flow[pc]
            out = 0
            for t in places[pc].next:
                out |= before[t]
            new = read | out & kept
            if new != before[pc]:
                before[pc] = new
                for u in users[pc]:
                    if u not in waiting:
                        waiting.add(u)
                        todo.append(u)
        for pc, place in places.items() if not strict else ():  # what comes from right in front, under the same condition, is needed on this way only
            need = place.takes | (program.wanted_behind(f, pc, given) & place.near if place.leaves else 0)
            for q, w in program.chain(pc) if need else ():
                before[pc] |= need
                need, pc = need & ~w, q

    def behind(self, pc):
        out = 0
        for t in self.places[pc].next:
            out |= self.before[t]
        return out


def fields(i):
    """The fields of an instruction (ARM encoding) that name doubleword registers: "d", "n", "m"."""
    if i >> 25 == 0x79:
        if not i >> 23 & 1:
            return "dnm"
        if i >> 4 & 1:
            return "d" if not i >> 19 & 7 and not i >> 7 & 1 else "dm"
        if i >> 20 & 3 == 3:
            return "dnm" if not i >> 24 & 1 or i & 0xc00 == 0x800 else "dm"
        return "dn" if i >> 6 & 1 else "dnm"
    if i >> 24 == 0xf4:
        return "d"
    if i & 0x0c000f00 != 0x0c000b00:
        return "d" if i & 0x0fbf0fd0 == 0x0eb70ac0 else ""  # from single to double precision
    if i & 0x0fe00000 == 0x0c400000:
        return "m"
    if i & 0x0e000000 == 0x0c000000:
        return "d"
    if i >> 4 & 1:
        return "n"
    what, how = i >> 20 & 0xb, i >> 16 & 15
    if what != 0xb:
        return "dnm"
    if not i >> 6 & 1 or how in (5, 8, 10, 11, 14, 15):
        return "d"
    return "m" if how in (12, 13) or how == 7 and i >> 7 & 1 else "dm"


PLACES = {"d": (22, 12), "n": (7, 16), "m": (5, 0)}


def number(i, field):
    high, low = PLACES[field]
    return (i >> high & 1) << 4 | i >> low & 15


def renumbered(i, field, n):
    high, low = PLACES[field]
    return i & ~(1 << high | 15 << low) | n >> 4 << high | (n & 15) << low


def canonical(i):
    """The same instruction with its fields far apart, so that the registers of each one can be told."""
    for f, n in zip("dnm", (0, 8, 16)):
        if f in fields(i):
            i = renumbered(i, f, n)
    return i


def moved(mask, c, w):
    """The registers in mask, which c = canonical(w) uses, as w names them."""
    out = 0
    for f, n in zip("dnm", (0, 8, 16)):
        if f in fields(c):
            wide = 0xffffffff if f == "m" or len(fields(c)) == 1 else 0xffff
            out |= (mask >> 2 * n & wide) << 2 * number(w, f)
    return out & (1 << 64) - 1


class Program:
    """Moves values from d16 to d31 into free lower registers. changed: address -> the new instruction, in the ARM encoding."""

    def __init__(self, code, words, uses, missing, project, entries, doubtful=(), move=True):
        """words: address -> instruction in the ARM encoding, for every VFP and NEON instruction. missing says which ones this processor does not have."""
        self.code, self.words, self.may_move = code, words, move
        near = {canonical(i) for i in words.values()}
        self.registers = Registers(uses(set(words.values()) | near), project)
        self.touched = [pc for pc, i in words.items() if missing(i) or any(number(i, f) > 15 for f in fields(i))]
        self.functions = Functions(code, [*self.touched, *words], entries)  # those without NEON code, too: they get and give numbers
        self.wants, self.takes, self.results, self.brings, self.gives, self.hard, self.changed, self.shapes, self.lost, self.through = {}, {}, {}, {}, {}, False, {}, {}, {}, {}
        for f in self.functions.all:
            f.why = f.why or ("" if move else "not wanted")
            if not f.why and any(pc in doubtful for pc in f.places):
                f.why = "doubtful"
            if not f.why and any(pc in words and self.registers[words[pc]] is None for pc in f.places):
                f.why = "unknown instruction"
        self.contracts()
        self.reasons = collections.Counter()
        for f in dict.fromkeys(self.functions.of[pc] for pc in self.touched):
            if f.why:
                self.reasons[f.why] += 1
            else:
                self.move(f)

    def maybe(self, pc):
        """Does it depend on a condition whether the instruction at pc does something?"""
        thumb, w, conditional = self.code.insns[pc]
        return conditional or not thumb and w >> 28 < 14

    def chain(self, pc):
        """[(address, registers written)] of the instructions right in front of pc that depend on the same condition as pc, the last one first."""
        out, code = [], self.code
        if not self.maybe(pc) or pc not in self.words and (pc not in code.jumps or kind(code, pc) != "return"):
            return out
        thumb, how = code.insns[pc][0], self.condition(pc)
        ends = whole if pc in code.jumps else int  # who returns a number in s0 gives nothing in s1
        while pc not in code.leaders and len(out) < 12:
            pc = next((p for p in (pc - 2, pc - 4) if p in code.insns and self.functions.after(p) == pc), None)
            if pc is None or code.insns[pc][0] != thumb or pc in self.functions.calls or pc in code.jumps:
                break
            w, half = code.insns[pc][1], code.half(pc)
            if thumb and w is None and half & 0xff00 == 0xbf00 and half & 15:  # IT
                out.append((pc, 0))
                continue
            # Nothing that may change the flags: calculations with numbers, but not VMRS, and what a function does with the stack at its end
            stack = half & 0xff80 == 0xb000 or half & 0xff00 == 0xbc00 if w is None else w & 0xffff0000 == 0xe8bd0000 or w & 0xfbffff00 == 0xf10d0d00 if thumb else w & 0x0fff0000 == 0x08bd0000 or w & 0x0ffff000 == 0x028dd000
            if self.condition(pc) != how or not stack and (pc not in self.words or w & 0x0fff0fff == 0x0ef10a10):
                break
            out.append((pc, ends(self.uses(pc)[2])))
        return out

    def condition(self, pc):
        thumb, w, _ = self.code.insns[pc]
        return self.code.conditions.get(pc) if thumb else w >> 28

    def covered(self, pc):
        """What the instructions right in front of pc have written if they depend on the same condition: pc does not get that from further away."""
        out = 0
        for _, w in self.chain(pc):
            out |= w
        return out

    def uses(self, pc):
        i = self.words.get(pc)
        return (0, 0, 0) if i is None else self.registers[i] or ((1 << 64) - 1, 0, 0)

    def places(self, f, joined=True):
        out = {pc: Place(self, f, pc) for pc in sorted(f.places, reverse=True)}
        if joined:
            sources = collections.Counter(t for p in out.values() for t in p.next)
            for pc in list(out):
                p = out[pc]
                if not p.alone and len(p.next) == 1 and p.next[0] != pc and sources[p.next[0]] == 1 and not out[p.next[0]].alone:
                    p.join(out.pop(p.next[0]))
        return out

    def given(self, f, places):
        """In front of each place of f: which registers besides d8 to d15 can have a value that somebody has written, and shifted by 64, what the function itself has written since its last call or got when it was called.
        A call can only want these: there is code that reads a register without a value."""
        jumps, calls = self.code.jumps, self.functions.calls
        first = [pc for pc in f.places if pc in self.functions.entries]
        if f.writes is None:
            f.writes = any(p.puts for p in places.values())
        if not f.writes and not self.hard and not any(self.takes.get(pc) for pc in first) and not any(self.gives.get(t) for pc in f.calls + [pc for pc, _ in f.tails] for t in self.targets(pc, True)):
            return collections.defaultdict(int)
        given = dict.fromkeys(places, -1)
        # Who takes numbers there may also pass on some that he has no use for
        todo = [(pc, (0 if not self.takes.get(pc) else self.brings.get(pc, 0) if pc in self.called else VOLATILE if self.passes else 0) * (1 + (1 << 64))) for pc in first]
        while todo:
            pc, have = todo.pop()
            if given[pc] >= 0 and not have & ~given[pc]:
                continue
            have = given[pc] = max(given[pc], 0) | have
            if pc in calls:
                back = 0
                for t in self.targets(pc, True):
                    back |= self.gives.get(t, 0) if t else RESULTS if self.hard else 0
                have = have | back if self.maybe(pc) else back
            else:
                have |= places[pc].puts * (1 + (1 << 64))
            todo += [(t, have) for t in places[pc].next]
        return {pc: max(have, 0) for pc, have in given.items()}

    def wanted_by(self, pc, given):
        """What the function wants from outside that the call or the last jump at pc leads to."""
        out = 0
        for t in self.targets(pc):
            if t is None:
                out |= 0 if not self.passes else VOLATILE if pc not in self.functions.calls and not self.code.jumps[pc][0] else given[pc] >> 64 & VOLATILE
                continue
            wants = self.wants.get(t, 0)
            out |= wants & given[pc] | (wants & LOOSE if self.takes.get(t, 0) & self.brings.get(t, 0) else 0)
        return out

    def targets(self, pc, back=False):
        """The functions with calculations that the call or the jump at pc leads to. It can lead there through functions without any: the numbers stay where they are until the next call. back: those whose numbers can be
        there behind the call. None is a function that nobody knows."""
        out, code, functions = set(), self.code, self.functions
        for t in code.jumps[pc][0] if pc in code.jumps else ():
            if t in functions.of or t not in code.insns:
                out.add(t)
                continue
            if (t, back) not in self.through:
                found, todo, seen = set(), [t], {t}
                while todo:
                    at = todo.pop()
                    if at in functions.of:
                        found.add(at)
                        continue
                    if at not in code.insns:
                        continue
                    call = at in functions.calls
                    to = code.jumps[at][0] if at in code.jumps else ()
                    if (call or at in code.jumps) and not to and kind(code, at) in ("call", "away", "lost") and not (code.elf.plt and code.elf.plt <= at < code.elf.plt + 32 + 16 * (code.elf.dynamic.get(2, 0) // 8)):
                        found.add(None)
                    a = functions.after(at) if not call or back or self.maybe(at) else None
                    for x in (*to, *((a,) if a is not None else ())):
                        if x not in seen:
                            seen.add(x)
                            todo.append(x)
                self.through[t, back] = found
            out |= {x for x in self.through[t, back] if not self.by_hand(x)}  # code by hand gets such numbers only from its own kind
        return out or {None}

    def by_hand(self, t):
        """A function that takes numbers in d8 to d31, or has instructions for encryption, was written by hand."""
        return self.takes.get(t, 0) & ~VOLATILE or t in self.functions.of and self.functions.of[t].why == "unknown instruction"

    def lost_by(self, pc):
        """Which of d0 to d7 have other values behind the call at pc. A compiler expects nothing of them there, but people who write assembler know which ones their own functions leave alone."""
        targets = [t for t in (self.code.jumps[pc][0] if pc in self.code.jumps else ()) if t in self.code.insns]
        if self.maybe(pc):
            return 0
        if not targets or not self.by_hand(targets[0]):
            return VOLATILE
        t = targets[0]
        if t not in self.lost:
            f = Functions.__new__(Functions)
            f.__dict__.update(self.functions.__dict__, of={}, all=[])
            f.grow(t)
            self.lost[t] = 0
            for place in f.all[0].places:
                self.lost[t] |= whole(self.uses(place)[2]) & VOLATILE
        return self.lost[t]

    def taken_by(self, pc):
        """The registers with numbers that the function works with to which the call or the last jump at pc leads: only d0, except in assembler."""
        out = 0
        for t in self.targets(pc):
            out |= self.takes.get(t, 0)
        return out

    def reads_result(self, f):
        """Does the function read a number from d0 behind a call, without a sign of who has put it there? Then a function whose address nobody knows did it."""
        own = None
        for pc in f.calls if f.why != "unknown instruction" else ():
            targets = self.targets(pc, True)
            if f.strict.behind(pc) & FIRST and self.opaque(targets) and not any((f.strict.given[pc] | self.gives.get(t, 0)) & FIRST for t in targets if t):
                own = own or Flow(self, f, True, True, f.pieces)
                if own.behind(pc) & FIRST:
                    return True
        return False

    def opaque(self, targets):
        """Can one of these functions have a number from one that nobody knows?"""
        seen, todo = set(), list(targets)
        while todo:
            t = todo.pop()
            if t is None:
                return True
            f = self.functions.of.get(t)
            if f and f not in seen:
                seen.add(f)
                for pc in f.calls + [pc for pc, _ in f.tails]:
                    todo += self.targets(pc, True)
        return False

    def wanted_behind(self, f, pc, given):
        """What a caller can want at the end pc of f: only what somebody has written. What a call has left there is no result, unless a known caller reads it."""
        return self.results.get(f, 0) & given[pc] | (given[pc] >> 64 & VOLATILE if self.hard else 0) | SAVED

    def contracts(self):
        """Values that go from one function to another in these registers. A C compiler does that between the functions of one file that nobody else can call, and in functions that are marked for it. People who write
        assembler do as they like."""
        functions, code, jumps = self.functions, self.code, self.code.jumps
        self.called, users = {t for pc, (ts, _) in jumps.items() for t in ts}, collections.defaultdict(set)
        for f in functions.all:
            for pc in f.calls + [pc for pc, _ in f.tails]:
                for t in self.targets(pc) | self.targets(pc, True):
                    users[t].add(f)
        todo, self.passes, self.hard = list(functions.all), False, False
        for f in todo:
            f.pieces = self.places(f)
        while todo:
            again, everywhere = set(), False
            for f in todo:
                flow = f.strict = Flow(self, f, True, places=f.pieces)
                if flow.given:
                    given, out = flow.given, 0
                    for pc in f.pieces:
                        if pc not in jumps:
                            continue
                        targets = [t for t in self.targets(pc) if t and (t not in f.places or pc in functions.calls)]
                        for t in targets:
                            if given[pc] & ALL & ~self.brings.get(t, 0):
                                self.brings[t] = self.brings.get(t, 0) | given[pc] & ALL
                                again |= users[t] | ({functions.of[t]} if t in functions.of else set())
                        if pc not in functions.calls and (not jumps[pc][0] or any(t not in f.places for t in jumps[pc][0])):
                            out |= given[pc] & ALL
                            for t in self.targets(pc, True):
                                out |= self.gives.get(t, 0)
                    for pc in f.places & functions.entries:
                        if out & ~self.gives.get(pc, 0):
                            self.gives[pc] = self.gives.get(pc, 0) | out
                            again |= users[pc]
                own = None
                for pc in f.places & functions.entries:
                    v = flow.before[pc] & ~SAVED | self.wants.get(pc, 0)
                    if v & LOOSE and f.why != "unknown instruction":
                        own = own or Flow(self, f, True, True, f.pieces)
                        # A function that is only called through pointers. The first number is always in d0: a compiler can also read a register without a value, but not that one. A function that takes something in d8 to d31
                        # is written by hand
                        by_hand = own.before[pc] & ~VOLATILE
                        takes = own.before[pc] & (LOOSE if by_hand else FIRST)
                        if takes & ~self.takes.get(pc, 0):
                            self.takes[pc] = self.takes.get(pc, 0) | takes
                            again |= users[pc] | {f}
                        if takes and not by_hand and pc not in self.called and not self.passes:
                            self.passes = everywhere = True
                    if v != self.wants.get(pc, 0):
                        self.wants[pc] = v
                        again |= users[pc] | {f}
                back = [(flow.behind(pc) & ~SAVED, pc) for pc in f.calls] + [(self.results.get(f, 0), pc) for pc, _ in f.tails]
                for v, pc in back:
                    if not v:
                        continue
                    for t in self.targets(pc, True):
                        g = functions.of.get(t)
                        here = v & (flow.given[pc] | self.gives.get(t, 0))
                        if g and here & ~self.results.get(g, 0):
                            self.results[g] = self.results.get(g, 0) | here
                            again.add(g)
            todo = list(functions.all) if everywhere else list(again)
            if not todo and not self.hard and any(self.reads_result(f) for f in functions.all):
                self.hard, todo = True, list(functions.all)

    def needed(self, pc):
        f = self.functions.of.get(pc)
        return (1 << 64) - 1 if f is None or f.why else f.needed(pc)

    def reads_r12(self, pc):
        """Does somebody read r12 from pc on before it is written? Compiled code never does so at the beginning of a function or behind a call, but functions by hand give each other values in it."""
        todo, seen = [pc], set()
        while todo:
            at = todo.pop()
            if at in seen or at not in self.code.insns:
                continue
            seen.add(at)
            how, call = handles(self.code, at, 12), at in self.functions.calls
            if how == "reads" and names(self.code, at, 12):
                return True
            k = kind(self.code, at) if call or at in self.code.jumps else ""
            if how == "writes" or k in ("lost", "away"):
                continue
            if call and self.takes_r12(at) or k == "return" and self.functions.of.get(at) in self.gives_r12:
                return True
            if k not in ("call", "return") or self.maybe(at):
                todo += self.next(at)
        return False

    def takes_r12(self, pc):
        """Does the function that is called at pc get a value in r12?"""
        for t in self.code.jumps[pc][0] if pc in self.code.jumps else ():
            if t not in self.asks_r12:
                self.asks_r12[t] = False  # for one that calls itself
                self.asks_r12[t] = self.reads_r12(t)
            if self.asks_r12[t]:
                return True
        return False

    def look_for_r12(self, by_hand):
        """gives_r12: the functions behind whose end somebody reads r12. In those by hand that counts for every end and every call."""
        self.asks_r12, self.gives_r12, before = {}, set(), None
        while before != len(self.gives_r12):
            before = len(self.gives_r12)
            for pc in self.functions.calls:
                behind = self.functions.after(pc)
                if behind is not None and pc in self.code.jumps and self.reads_r12(behind):
                    self.targets(pc, True)
                    for t in self.code.jumps[pc][0]:
                        self.gives_r12 |= {self.functions.of[x] for x in ({t} if t in self.functions.of else self.through.get((t, True), ())) if x in self.functions.of}
            for f in list(self.gives_r12):
                self.gives_r12 |= {self.functions.of[t] for _, t in f.tails if t in self.functions.of}
        self.found_r12, self.hand = len(self.gives_r12), by_hand
        self.gives_r12 |= by_hand

    def free(self, pc):
        """Which of r12 and r14 have values that nobody needs any more at pc. The search ends after some instructions, and then the register counts as needed."""
        out = set()
        if not self.may_move:
            return out
        for r in (12, 14):
            todo, seen = [pc], set()
            while todo and len(seen) < 60:
                at = todo.pop()
                if at in seen:
                    continue
                if at not in self.code.insns:
                    break
                seen.add(at)
                how = handles(self.code, at, r)
                k = kind(self.code, at) if at in self.code.jumps or at in self.functions.calls else ""
                if how == "reads" or k == "lost" or k == "away":
                    break
                if r == 12 and (k == "call" and (self.functions.of.get(at) in self.hand or self.takes_r12(at)) or k == "return" and self.functions.of.get(at) in self.gives_r12):
                    break
                if how == "writes" or k == "call" and not self.maybe(at) or k == "return" and not self.maybe(at) and (r == 12 or self.code.insns[at][1] is not None or self.code.half(at) >> 8 == 0xbd):
                    continue
                if k == "return" and r == 14 and not (self.code.insns[at][1] is not None or self.code.half(at) >> 8 == 0xbd):
                    break  # bx lr
                todo += self.next(at)
            else:
                if not todo:
                    out.add(r)
        return out

    def next(self, pc):
        """Where the program can be behind pc."""
        thumb, w, conditional = self.code.insns[pc]
        out, stops = [], False
        if pc in self.code.jumps and pc not in self.functions.calls:
            targets, stops = self.code.jumps[pc]
            out += targets
        elif pc in self.code.jumps:
            stops = self.code.jumps[pc][1]
        if not stops or conditional:
            out.append(pc + (2 if thumb and w is None else 4))
        return out

    def shape(self, i):
        """[(field, offset, read, written)] of the doublewords that an instruction names, and the fields whose first number must be even."""
        c = canonical(i)
        if c not in self.shapes:
            r, k, w = self.registers[c]
            out, even = [], set()
            for f, first in zip("dnm", (0, 8, 16)):
                if f not in fields(c):
                    continue
                for o in range(16 if f == "m" or len(fields(c)) == 1 else 8):  # vldm can name 16
                    bits = d(first + o)
                    if (r | k | w) & bits:
                        out.append((f, o, bool((r | k) & bits), bool(w & bits)))
                        if o == 1 and not (c >> 24 == 0xf4 or c & 0xffb00c00 == 0xf3b00800 and f == "n" or c >> 28 != 15 and c & 0x0f000f10 != 0x0e000b10):
                            even.add(f)
            self.shapes[c] = out, even
        return self.shapes[c]

    def move(self, f):
        places = self.places(f, False)
        flow, strict, words, code = Flow(self, f, places=places), Flow(self, f, True, places=places), self.words, self.code
        parent, offset = {}, {}

        def find(x):
            """The representative of a value, and how much higher its register is."""
            path = []
            while parent.setdefault(x, x) != x:
                path.append(x)
                x = parent[x]
            total = 0
            for y in reversed(path):
                total += offset[y]
                parent[y], offset[y] = x, total
            return x, total

        fixed, even = [], []

        def tie(a, b, by=0):
            """The register of b is that of a plus by."""
            (ra, oa), (rb, ob) = find(a), find(b)
            if ra == rb:
                if oa + by != ob:
                    fixed.append(a)
            else:
                parent[rb], offset[rb] = ra, oa + by - ob
        upper = lambda mask: [n for n in range(16, 32) if mask >> 2 * n & 3]
        depth = collections.Counter()
        for pc in f.places:
            for t in code.jumps[pc][0] if pc in code.jumps and pc not in self.functions.calls else ():
                if t <= pc and t in f.places:
                    depth[t] += 1
                    depth[pc + 1] -= 1
        level, levels, order = 0, {}, sorted(f.places)
        edges = sorted(depth)
        k = 0
        for pc in order:
            while k < len(edges) and edges[k] <= pc:
                level += depth[edges[k]]
                k += 1
            levels[pc] = min(level, 4)
        weight = collections.Counter()
        behind = {}
        for pc in order:
            out = behind[pc] = flow.behind(pc)
            before = flow.before[pc]
            r, kept, w = self.uses(pc)
            whole = 0 if self.maybe(pc) else w & ~kept
            for n in upper(before):
                if (whole >> 2 * n & 3) != 3 and (out | w) >> 2 * n & 3:
                    tie((pc, 0, n), (pc, 1, n))
            for n in upper(out):
                for t in places[pc].next:
                    if flow.before[t] >> 2 * n & 3:
                        tie((pc, 1, n), (t, 0, n))
            for n in upper(strict.extra[pc]):
                fixed.append((pc, 0, n))
                fixed.append((pc, 1, n))
            if pc in self.functions.calls:
                for n in upper(strict.behind(pc)):
                    fixed.append((pc, 1, n))
            if pc in self.functions.entries:
                for n in upper(strict.before[pc]):
                    fixed.append((pc, 0, n))
            i = words.get(pc)
            if i is None or not (r | kept | w) >> 32:
                continue
            shape, twos = self.shape(i)
            for field in {x[0] for x in shape}:
                first, base = number(i, field), None
                if first < 16:
                    continue
                for g, o, reads, writes in shape:
                    if g == field:
                        nodes = [(pc, side, first + o) for side, on in enumerate((reads, writes)) if on]
                        if len(nodes) == 2:
                            tie(*nodes)
                        if first + o > 31:
                            fixed.append(nodes[0])
                        if base is None:
                            base = nodes[0], o
                            weight[nodes[0]] += 8 ** levels[pc]
                        else:
                            tie(base[0], nodes[0], o - base[1])
                if field in twos:
                    even.append((base[0], base[1]))
        f.needed = behind.get
        if not parent:
            return
        # Groups of values that move together
        members, bad, odd, heavy = collections.defaultdict(set), {find(x)[0] for x in fixed}, collections.defaultdict(set), collections.Counter()
        for x in list(parent):
            root, o = find(x)
            members[root].add(o)
        for x, o in even:
            root, by = find(x)
            odd[root].add(by - o & 1)
        for x, n in weight.items():
            heavy[find(x)[0]] += n
        taken = collections.defaultdict(int)  # (group, offset) -> the lower registers that are in use meanwhile
        beside = collections.defaultdict(set)
        for pc in order:
            w = self.uses(pc)[2]
            both = behind[pc] | w
            up = {find((pc, 1, n)) for n in upper(both)}
            low = both & 0xffffffff
            for a in up:
                taken[a] |= low
                if len(up) > 1:
                    beside[a[0]].update((a[1], b[0], b[1]) for b in up if b != a)
        reach = 8 if f.calls else 16  # what a handler of exceptions finds in d8 to d15 is not known here
        place = {}
        for root in sorted(members, key=lambda g: -heavy[g] / len(members[g])):
            if root in bad or len(odd[root]) > 1:
                continue
            offsets, start = members[root], min(members[root])
            for base in range(-start, reach - max(offsets)):
                if odd[root] and base & 1 not in odd[root]:
                    continue
                if any(taken[root, o] >> 2 * (base + o) & 3 for o in offsets):
                    continue
                if any(b in place and place[b] + ob == base + oa for oa, b, ob in beside[root]):
                    continue
                place[root] = base
                break
        def needed(pc):
            """The halves of the registers that have values somebody needs behind pc, with the new numbers."""
            out = behind[pc] & 0xffffffff
            for n in upper(behind[pc]):
                root, by = find((pc, 1, n))
                out |= (behind[pc] >> 2 * n & 3) << 2 * (place[root] + by if root in place else n)
            return out
        f.needed = needed
        # The new instructions
        for pc in order:
            i = words.get(pc)
            if i is None:
                continue
            new = i
            shape, _ = self.shape(i)
            for field in {x[0] for x in shape}:
                first = number(i, field)
                if first < 16:
                    continue
                o, side = next((o, 0 if reads else 1) for g, o, reads, writes in shape if g == field)
                root, by = find((pc, side, first + o))
                if root in place:
                    new = renumbered(new, field, place[root] + by - o)
            if new != i:
                self.changed[pc] = new
        self.reasons["moved" if len(place) == len(members) else "moved in part" if place else "no room"] += 1
