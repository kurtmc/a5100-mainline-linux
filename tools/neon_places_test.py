#!/usr/bin/env python3
"""Is what neon_places.py says about needed registers true? neon_places_test.py LIBRARY [RUNS]: runs every function of a small library (neon_conditions.s, compiled), spoils one register or flag at one instruction and looks whether something else comes out: other memory, or another value in a register that the convention keeps or returns. Then the register must be in the list for that instruction. Prints those that are missing."""
import random, sys
from unicorn import UcError
import neon_places as places, neon_translate as nt

data, runs = open(sys.argv[1], "rb").read(), int(sys.argv[2]) if len(sys.argv) > 2 else 20
elf = nt.Elf(data)
starts, code = elf.seeds(), nt.Code(elf)
code.follow(starts)
needed = places.Needed(code, starts)
text = min(a for a, _ in elf.text), max(b for _, b in elf.text)
runner, missing, spoilt, seen = places.Runner(data, text), {}, 0, 0
names = [k for k in range(13)] + [places.S0 + 8 * n for n in range(32)] + [(places.N, 3), (places.Z, 2), (places.C, 1), (places.V, 0)]


def step(pc, thumb, state):
    """One instruction, or one IT block"""
    size = 2 if thumb and code.insns[pc][1] is None else 4
    if thumb and size == 2 and code.half(pc) & 0xff00 == 0xbf00 and code.half(pc) & 15:
        end = pc + 2
        while end in code.conditions:
            end += 2 if code.insns[end][1] is None else 4
        size = end - pc
    r = runner.run(pc, thumb, pc + size, state)
    return r.pc, (list(r.core), r.memory[0], list(r.d[:16]), list(r.d[16:]), r.flags[0] | r.flags[2] << 4 | r.flags[1] << 8), r


def result(pc, thumb, state):
    for _ in range(400):
        if pc == back:
            return state[0][:1] + state[0][4:12] + state[2][8:], state[1]
        if pc not in code.insns:
            return None  # a call of another library
        pc, state, _ = step(pc, thumb, state)
    return None


for start, thumb in sorted(starts):
    for seed in range(runs):
        rng, pc = random.Random(seed), start
        core, memory, d, flags = places.state(seed)
        if seed & 1:  # numbers instead of addresses
            core = [rng.choice([0, 1, 5, 64, 0xffffffff, 0x3fe00000, 0x3ff80000, 0x40490fdb, 0xc0080000, 0x7ff00000]) for _ in range(4)] + core[4:]
        first = state = list(core), memory, d[:16], d[16:], flags
        back = core[13] - places.BASE
        try:
            right = result(start, thumb, state)
            if right is None:
                continue
            for _ in range(rng.randrange(40)):  # to some instruction on the way
                there, after, _ = step(pc, thumb, state)
                if there not in code.insns:
                    break
                pc, state = there, after
            for name in names:
                bit = name[0] if isinstance(name, tuple) else 1 << name if name < 13 else 255 << name
                if needed.at(pc) & bit:
                    seen += 1
                    continue
                core, memory, low, high, flags = [*state[0]], state[1], [*state[2]], [*state[3]], state[4]
                if isinstance(name, tuple):
                    flags ^= 1 << name[1]
                elif name < 13:
                    core[name] ^= 0x40
                else:
                    n = (name - places.S0) // 8
                    (low if n < 16 else high)[n % 16] ^= 0x0101010101010101
                spoilt += 1
                if result(pc, thumb, (core, memory, low, high, flags)) != right and result(start, thumb, first) == right:  # else the library has kept something from the run before
                    missing.setdefault(pc, set()).add(places.said(bit))
        except UcError:
            continue
for pc, what in sorted(missing.items()):
    print(f"0x{pc:x}: {' '.join(sorted(what))} is needed, but not in the list")
print(f"{len(missing)} places with a register missing; {spoilt} runs with a spoilt one, {seen} left out as the list has them")
sys.exit(bool(missing))
