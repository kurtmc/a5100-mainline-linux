#!/usr/bin/env python3
"""Check neon_translate.py: neon_translate_test.py [RUNS] [SEED] [FOLDER]. Builds a program of random runs of NEON instructions, runs it on a processor with NEON, and its translation on one without.
With an even SEED most instructions use d0 to d15 only, for which neon_direct.py has short code. If SEED is a multiple of 4, the addresses are odd as well, as in code that somebody wrote by hand.
neon_registers_test.py checks the way of values from d16 to d31 into lower registers.

neon_translate_test.py places IMAGE [PREFIX PROFILE ..] goes over all files of an image, with the arguments of neon_patch_image.py, and lists each place where the translation writes a register that the original still needs
(neon_places.py). The list has to be empty. The environment variable ONLY is a pattern for the names of the files, JOBS is how many run at once. It needs the packages unicorn and capstone."""
import os, random, re, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import neon_translate as nt


def places(job):
    """Translates one file of an image, or takes it from the last time, and looks for registers that the translation spoils."""
    path, source, _, seeds = job
    path, target, note = image.work(job)
    if target is None or path.endswith((".oat", ".odex")):
        return path, [], None, [note] if note else []
    with open(source, "rb") as f, open(target, "rb") as g:
        data, result, said = f.read(), g.read(), []
    try:
        errors, counts = neon_places.check(data, image.improved(path, data, bool(image.android_calls.APART.search(path))), result, seeds, said.append, path)
    except Exception as e:
        return path, [str(e)], None, [f"{path}: the check broke off: {type(e).__name__} {e}"]
    return path, errors, counts, said


if sys.argv[1:2] == ["places"]:
    import neon_patch_image as image, neon_places
    from concurrent.futures import ProcessPoolExecutor, as_completed
    os.makedirs(image.CACHE, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="places") as folder:
        jobs, others = image.unpacked(sys.argv[2], folder, sys.argv[3] if len(sys.argv) > 3 else "", sys.argv[4:])
        total, bad, wrong = [0] * 4, 0, 0
        with ProcessPoolExecutor(int(os.environ.get("JOBS", 14)), initializer=image.__dict__.update, initargs=({"OTHERS": others},)) as pool:
            for r in as_completed([pool.submit(places, j) for j in jobs if re.search(os.environ.get("ONLY", ""), j[0])]):
                path, errors, counts, said = r.result()
                bad, wrong, total = bad + len(errors), wrong + bool(errors), [a + b for a, b in zip(total, counts or [0] * 4)]
                for line in said:
                    print(line, flush=True)
    print(f"{len(jobs)} files: {total[0]} changed instructions, {total[1]} places run, {bad} errors in {wrong} files, {total[2]} places rest on the calling convention, {total[3]} did not run")
    sys.exit(bad > 0 or total[3] > 0)

count, seed = int(sys.argv[1]) if len(sys.argv) > 1 else 2000, int(sys.argv[2]) if len(sys.argv) > 2 else 1
rng = random.Random(seed)
SYS = f"{nt.PROJECT}/vendor/alpine/sysroot"


def aligned(w):
    """The address in r2 is a multiple of 4, or odd in code by hand. Alignment that an instruction asks for has to be there."""
    if w >> 24 != 0xf4:
        return True
    lanes = w >> 23 & 1
    size = w >> 10 & 3 if lanes else 2
    size = w >> 6 & 3 if lanes and size == 3 else size
    asks = w >> 4 & (1 if lanes and w >> 10 & 3 == 3 else 3 if lanes and size == 2 else 1 if lanes and size == 1 else 0 if lanes else 3)
    if asks and (HAND or not lanes or size != 2 or w & 0x300):
        return False
    return HAND or not lanes or size == 2 or w & 15 == 15


COMMON = [0xf2000d00, 0xf2200d00, 0xf3000d10, 0xf2000d10, 0xf2200d10, 0xf2000c10, 0xf2200c10, 0xf3000d00, 0xf2200110, 0xf2b00000, 0xf2b00400, 0xf2b00800, 0xf2800010, 0xf2800030, 0xf2800e10, 0xf2800f10, 0xf2800e30, 0xf2800410, 0xf2800c10, 0xf2800d10,
          0xf3b40c00, 0xf3bc0c00, 0xf3b90700, 0xf3b90780, 0xf3bb0600, 0xf3bb0680, 0xf3bb0700, 0xf3bb0780, 0xf2a00140, 0xf2a00540, 0xf2a00940, 0xf4000a00, 0xf4000700, 0xf4000200, 0xf4000600, 0xf4800000, 0xf4a00c00, 0xf4200a00, 0xf4200700, 0xee800b10, 0xee800b30, 0xeec00b10]
HAND = seed % 4 == 0


def candidate():
    if seed % 2 == 0 and rng.random() < 0.8:
        w = rng.choice(COMMON)
        free = 0x0100f10f | (0x40 if w >> 28 == 15 else 0) | (0xf0000 if w >> 25 == 0x79 and not w & 0x01800000 == 0x01800000 else 0) | (0x20 if w & 0xfff00f00 in (0xf2a00100, 0xf2a00500, 0xf2a00900) else 0)
        if w & 0xfe800090 == 0xf2800010:
            free = 0x0107f04f
        elif w >> 24 == 0xf4:
            return w | rng.getrandbits(32) & 0xf0f0 & (0xffff if w & 0x800000 or rng.random() < 0.3 else 0xffcf) | 2 << 16 | rng.choice([13, 15, 15, 3]) | (rng.randrange(4) << 10 | rng.choice([0, 0x200000]) if w == 0xf4800000 else 0)
        elif w >> 28 == 14:
            return w | rng.randrange(16) << 16 | rng.choice([2, 4, 5, 6, 12]) << 12 | rng.choice([0, 0, 0x200000])
        elif w & 0xffb00000 == 0xf2b00000 and not w & 0xf0:
            free |= 0xf0000
        elif w & 0xffb00000 == 0xf3b00000:
            free = 0xf04f | (0x80000 if w & 0xf00 == 0xc00 else 0)
        return w & ~free | rng.getrandbits(32) & free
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
    if HAND and w >> 28 == 14 and memory:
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
if seed % 2 == 0:
    said = subprocess.run(["llvm-mc", "-disassemble", "-show-encoding", "-triple=armv7a", "-mattr=+neon,+vfp4"], input="\n".join(" ".join(f"0x{b:02x}" for b in w.to_bytes(4, "little")) for w in sorted(set(words))), capture_output=True, text=True).stdout
    defined = {int.from_bytes(bytes(int(b, 16) for b in e.split(",")), "little") for e in re.findall(r"encoding: \[(.*?)\]", said)}
    words = [w for w in words if w in defined and aligned(w)]
runs, at = [], 0
while at < len(words) and len(runs) < count:
    n = rng.choice([1, 1, 2, 3, 5, 8])
    run = words[at:at + n]
    # The VFP loads need an address that is a multiple of 4, and those of 32 and 64 bits become VFP loads: a compiler takes .8 or .16 for other addresses.
    if any(w & 0x0e000f00 == 0x0c000b00 or not HAND and w >> 24 == 0xf4 and (w >> 10 & 3 if w >> 23 & 1 and w >> 10 & 3 != 3 else w >> 6 & 3) >= 2 for w in run):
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
    nt.BY_HAND = re.compile("^f[0-9]" if HAND else "^$")
    translated = nt.translate(data, [(elf.offset(table[k]), 0) for k in range(0, len(runs), 3)], move=False)  # nothing but the table points to the ARM ones
    open(f"{folder}/after", "wb").write(translated)
    os.chmod(f"{folder}/after", 0o755)
    if len(sys.argv) > 3:
        os.system(f"cp {folder}/before {folder}/after {sys.argv[3]}/")

    def run(cpu, name, *more):
        r = subprocess.run(["qemu-arm-static", *(["-E", "ODD=1"] if HAND else []), "-cpu", cpu, f"{folder}/{name}", "3", *more], capture_output=True, text=True, timeout=100)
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
