#!/usr/bin/env python3
"""Check neon_translate.py: neon_translate_test.py [RUNS] [SEED]. Builds a program of random runs of NEON instructions, runs it on a processor with NEON, and its translation on one without."""
import os, random, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import neon_translate as nt

count, seed = int(sys.argv[1]) if len(sys.argv) > 1 else 2000, int(sys.argv[2]) if len(sys.argv) > 2 else 1
rng = random.Random(seed)
SYS = f"{nt.PROJECT}/vendor/alpine/sysroot"


def candidate():
    kind, i = rng.randrange(20), rng.getrandbits(32)
    if kind < 11:
        return 0xf2000000 | i & 0x1ffffff
    if kind < 15:
        rm = rng.choice([13, 15, 15, 3])
        return 0xf4000000 | i & 0xe0ffc0 | 2 << 16 | rm
    if kind < 16:
        return 0xee000b10 | i & 0xff00e0 | rng.choice([2, 4, 5, 6, 12]) << 12
    if kind < 17:
        return 0xec400b30 | i & 0x10000f | rng.choice([(4, 5), (6, 12), (5, 4)])[0] << 12 | rng.choice([3, 6, 12]) << 16
    if kind < 18:
        return rng.choice([0xedd20b00, 0xedc20b00, 0xed520b00, 0xecd20b00, 0xecf20b00, 0xece20b00, 0xed720b00]) | (i & 0xf) << 12 | rng.randrange(1, 5) * 2
    return 0xee000b00 | i & 0xff00ef


def usable(w, uses):
    known, rd, wd, rr, wr, real, memory = uses.of[w]
    if not known or not nt.wants(w) or (rr | wr) & 0xef83 or (w >> 28 == 15 and w & 0x0f000010 == 0x04000010 and w & 0xc00 == 0xc00):
        return False
    if wr & 4 and not memory:
        return False  # r2 is the address for loads and stores
    vd, vm = (w >> 18 & 16) | (w >> 12 & 15), (w >> 1 & 16) | (w & 15)
    if w & 0xffb30c10 == 0xf3b20000 and w >> 7 & 7 in (1, 2, 3) and vd == vm:
        return False  # VTRN, VUZP, VZIP of a register with itself: no defined result
    if w & 0x0fe00fd0 == 0x0c400b10 and w >> 12 & 15 == w >> 16 & 15:
        return False
    return True


words = [candidate() for _ in range(count * 16)]
uses = nt.Uses(set(words))
words = [w for w in words if usable(w, uses)]
runs, at = [], 0
while at < len(words) and len(runs) < count:
    n = rng.choice([1, 1, 2, 3, 5, 8])
    run = words[at:at + n]
    if any(w & 0x0e000f00 == 0x0c000b00 for w in run):  # the VFP loads need an address that is a multiple of 4
        run = [w for w in run if w >> 24 != 0xf4 or w & 15 == 15]
    if run:
        runs.append(run)
    at += n
asm = [".syntax unified", ".text"]
for k, run in enumerate(runs):
    thumb = k % 3 != 0
    asm += [".thumb" if thumb else ".arm", ".p2align 2", f".type f{k}, %function", f"f{k}:"]
    for w in run:
        if thumb and w >> 28 == 15:
            w = 0xef000000 | (w >> 24 & 1) << 28 | w & 0xffffff if w & 0xfe000000 == 0xf2000000 else 0xf9000000 | w & 0xffffff
        asm.append(f".inst{'.w' if thumb else ''} 0x{w:08x}")
    asm.append("bx lr")
asm += [".data", ".p2align 2", ".global runs", "runs:"] + [f".word f{k}" for k in range(len(runs))] + [".section .rodata", ".global run_count", "run_count:", f".word {len(runs)}"]
with tempfile.TemporaryDirectory(prefix="neon") as folder:
    open(f"{folder}/runs.s", "w").write("\n".join(asm) + "\n")
    include = subprocess.run(["clang", "-print-resource-dir"], capture_output=True, text=True).stdout.strip() + "/include"
    subprocess.run(["clang", "--target=armv7-alpine-linux-musleabihf", f"--sysroot={SYS}", f"-resource-dir={SYS}/usr/lib/llvm23/lib/clang/23", "-isystem", include, "-fuse-ld=lld", "-static", "-O1", "-mthumb",
                    "-mcpu=cortex-a5", "-mfpu=vfpv4-d16", "-rtlib=compiler-rt", "-unwindlib=none", "-o", f"{folder}/before", f"{nt.NEON}/test_runs.c", f"{folder}/runs.s"], check=True)
    data = open(f"{folder}/before", "rb").read()
    table = {}
    for line in subprocess.run(["llvm-nm", f"{folder}/before"], capture_output=True, text=True, check=True).stdout.split("\n"):
        f = line.split()
        if len(f) == 3 and f[2][0] == "f" and f[2][1:].isdigit():
            table[int(f[2][1:])] = int(f[0], 16) & ~1
    elf = nt.Elf(data)
    translated = nt.translate(data, [(elf.offset(table[k]), 0) for k in range(0, len(runs), 3)])  # nothing but the table points to the ARM ones
    open(f"{folder}/after", "wb").write(translated)
    os.chmod(f"{folder}/after", 0o755)
    if len(sys.argv) > 3:
        os.system(f"cp {folder}/before {folder}/after {sys.argv[3]}/")

    def run(cpu, name, *more):
        r = subprocess.run(["qemu-arm-static", "-cpu", cpu, f"{folder}/{name}", "3", *more], capture_output=True, text=True, timeout=100)
        return r.stdout.split("\n"), r.returncode
    a, code_a = run("cortex-a15", "before")
    b, code_b = run("cortex-a15,neon=off,vfp-d32=off", "after")
    bad = {}
    for name, out, code in (("original", a, code_a), ("translation", b, code_b)):
        if code:
            last = next((x for x in reversed(out) if x and x[0].isdigit()), "0 0")
            print(f"the {name} stopped after run {last.split()[0]}: {[x for x in out if x.startswith('signal')]}")
    for x, y in zip(a, b):
        if x != y and x[:1].isdigit() and y[:1].isdigit():
            bad.setdefault(int(x.split()[0]), 0)
    def same_but_tiny(u, v):
        """Do two lines of registers differ only in numbers that are too small for NEON, which makes them zero? The translation keeps them in VMAX and VMIN."""
        (n, x), (m, y) = u.split(), v.split()
        lanes = [(int(x[k:k + 8], 16), int(y[k:k + 8], 16)) for k in range(0, len(x), 8)]
        return n == m and n[0] == "d" and all(p == q or (p & 0x7fffffff == 0 and q & 0x7f800000 == 0) for p, q in lanes)

    tiny, report = 0, []
    for k in list(bad):
        x, y = run("cortex-a15", "before", str(k))[0], run("cortex-a15,neon=off,vfp-d32=off", "after", str(k))[0]
        differ = [(u, v) for u, v in zip(x, y) if u != v and u.startswith("  ")]
        if differ and all(same_but_tiny(u, v) for u, v in differ):
            tiny += 1
            del bad[k]
        elif len(report) < 24:
            report += [f"BAD run {k} {'Thumb' if k % 3 else 'ARM'} " + " ".join(f"{w:08x}" for w in runs[k])] + [f"    {u.strip()} translated {v.strip()}" for u, v in differ[:6]]
    print(f"{len(runs)} runs of {sum(map(len, runs))} instructions, {len(a) - 1} comparisons, {len(bad)} runs BAD, {tiny} differ in tiny numbers, exit codes {code_a} {code_b}, lines {len(a)} {len(b)}")
    print("\n".join(report), end="")
    sys.exit(bool(bad) or code_a != 0 or code_b != 0)
