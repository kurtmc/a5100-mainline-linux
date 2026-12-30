#!/usr/bin/env python3
"""Put mainline/android/memory.c and malloc.c into Android's C library, and memory.c into its linker: android_memory.py IN OUT. android_memory.py mistakes TREE shows what malloc notices with and without malloc.c. android_memory.py test [TREE] compares the functions of memory.c with plain loops, and tries malloc with the libraries of the system image whose files lie in TREE.

The code goes into the place of the versions of memcpy and others for the Cortex-A7, A9, A53, A55, Krait and Kryo. The library takes the ones for the A15 on processors that it does not know."""
import os, resource, shutil, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_hooks, neon_translate as nt

SOURCE = f"{nt.PROJECT}/mainline/android/memory.c"
CODE = ["-mllvm", "-post-RA-scheduler=0"]
SOURCES = {SOURCE: ["-marm", "-O2", *CODE], f"{nt.PROJECT}/mainline/android/malloc.c": ["-mthumb", "-Os", "-fpic", *CODE]}
FLAGS = ["--target=armv7a-linux-androideabi33", "-mcpu=cortex-a5", "-mfpu=vfpv3-d16", "-Wall", "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables"]
FIRST, LAST = "__memcpy_a7", "__memcpy_kryo"
LINKER = "__dl_"  # so begin all names in the linker, which has a C library of its own
JUMPS = {"__memcpy_a15": "a5_memcpy", "memmove_a15": "a5_memmove", "memset_a15": "a5_memset", "memcmp": "a5_memcmp", "memchr": "a5_memchr"}  # for calls inside the library
LINKER_JUMPS = {"_Z23calculate_gnu_hash_neonPKc": "a5_gnu_hash"}
MALLOC = ("malloc", "calloc", "realloc", "free", "mallopt")  # programs get new_malloc and so on under these names, and those know the library's own ones as old_malloc
# What other libraries get under these names. As in Android, memcpy allows that the target lies over the source.
EXPORTS = {**{n: f"new_{n}" for n in MALLOC}, "memcpy": "a5_memmove", "memmove": "a5_memmove", "memset": "a5_memset", "memcmp": "a5_memcmp", "memchr": "a5_memchr",
           **{f"__aeabi_{n}{k}": f for n, f in (("memcpy", "a5_memmove"), ("memmove", "a5_memmove"), ("memset", "a5_aeabi_memset"), ("memclr", "a5_memclr")) for k in ("", 4, 8)}}
VARIANT = b"/dev/cpu_variant:arm\0"
WITHOUT = os.environ.get("WITHOUT", "").split()  # "malloc" and "memcpy" leave these out, each for itself. The stock of malloc needs the property ro.a5100.malloc=1, too: malloc.c says why.


def heads_of(data):
    """The headers of the sections."""
    off, count = struct.unpack_from("<I", data, 32)[0], struct.unpack_from("<H", data, 48)[0]
    return [struct.unpack_from("<10I", data, off + 40 * k) for k in range(count)]


class Symbols:
    """The table that says all names in the library, and what it has between start and end."""
    def __init__(self, data, start, end):
        heads = heads_of(data)
        head = next(h for h in heads if h[1] == 2)
        self.strings, self.at, self.dead = heads[head[6]][4], {}, []
        for off in range(head[4], head[4] + head[5], 16):
            name, value, size, info, _, section = struct.unpack_from("<IIIBBH", data, off)
            name = data[self.strings + name:data.index(b"\0", self.strings + name)].decode()
            if section and start <= value & ~1 < end:
                self.dead.append((off, name))
            elif section and info & 15 in (1, 2):
                self.at[name] = value, info & 15, size

    def replace(self, out, new):
        """new: (name, value, size, type) of everything that is there now. Local names must not be left over, and the profiler and the translator want to know the new ones."""
        room = sorted((len(n), n) for _, n in self.dead if n[:1] != "$")
        marks = {n[:2]: out.index(n.encode() + b"\0", self.strings) - self.strings for _, n in self.dead if n[:1] == "$"}
        section = struct.unpack_from("<H", out, self.dead[0][0] + 14)[0]
        for (off, _), (name, value, size, kind) in zip(self.dead, sorted(new, key=lambda n: -len(n[0])), strict=False):
            if name[0] == "$":
                at = marks[name[:2]]
            else:
                length, old = room.pop()
                assert len(name) <= length, name
                at = out.index(b"\0" + old.encode() + b"\0", self.strings) + 1 - self.strings
                out[self.strings + at:self.strings + at + length] = name.encode().ljust(length, b"\0")
            struct.pack_into("<IIIBBH", out, off, at, value, size, kind, 0, section)
        if len(new) > len(self.dead):
            sys.exit("too many names")
        for off, _ in self.dead[len(new):]:
            struct.pack_into("<IIIBBH", out, off, 0, 0, 0, 0, 0, 0)


def linked(start, known, folder, sources):
    """The code for this address and its symbols."""
    objects = []
    for k, (source, flags) in enumerate(sources.items()):
        objects.append(f"{folder}/{k}.o")
        subprocess.run([f"{android_hooks.NDK}/clang", *FLAGS, *flags, "-c", source, "-o", objects[-1]], check=True)
    said = [l.split() for l in subprocess.run(["llvm-nm", *objects], capture_output=True, text=True, check=True).stdout.splitlines()]
    wanted = {f[1] for f in said if len(f) == 2 and f[0] == "U"} - {f[2] for f in said if len(f) == 3}

    def link(moved):
        with open(f"{folder}/names.s", "w") as f:
            f.write(".syntax unified\n")
            for n in wanted:
                value, kind, _ = known[n.removeprefix("old_")]
                f.write(f".globl {n}\n.type {n}, {'%function' if kind == 2 else '%object'}\n.set {n}, 0x{value + moved:x}\n")
        subprocess.run([f"{android_hooks.NDK}/clang", "--target=armv7a-linux-androideabi33", "-c", f"{folder}/names.s", "-o", f"{folder}/names.o"], check=True)
        with open(f"{folder}/link.ld", "w") as f:
            f.write(f"SECTIONS {{ . = 0x{start + moved:x}; .text : {{ *(.text .text.* .rodata .rodata.*) }} /DISCARD/ : {{ *(.ARM.ex*) *(.comment) *(.note*) }} }}")
        subprocess.run(["ld.lld", "--pic-veneer", "-T", f"{folder}/link.ld", "-e", "0", "-o", f"{folder}/all.elf", *objects, f"{folder}/names.o"], check=True)
        subprocess.run(["llvm-objcopy", "-O", "binary", "-j", ".text", f"{folder}/all.elf", f"{folder}/all.bin"], check=True)
        return open(f"{folder}/all.bin", "rb").read()
    if link(0x10000000) != link(0):
        sys.exit("the code only works at one address")
    data = open(f"{folder}/all.elf", "rb").read()
    return open(f"{folder}/all.bin", "rb").read(), [(data[s + n:data.index(b"\0", s + n)].decode().replace("__ThumbV7PILongThunk_", "to_"), v, size, info & 15) for s, (n, v, size, info, _, section) in symbols_of(data) if section not in (0, 0xfff1)]


def symbols_of(data):
    heads = heads_of(data)
    head = next(h for h in heads if h[1] == 2)
    return [(heads[head[6]][4], s) for s in struct.iter_unpack("<IIIBBH", data[head[4]:head[4] + head[5]]) if s[0]]


def patched(data, report=print, without=WITHOUT, always=False):
    """always: the stock of malloc is on without the property."""
    elf = nt.Elf(data)
    linker = LINKER if LINKER.encode() + FIRST.encode() in data else ""
    malloc, memcpy = "malloc" not in without and not linker, "memcpy" not in without
    if not malloc and not memcpy:
        return data
    known = android_hooks.names(elf)
    start = known[linker + FIRST] & ~1
    end = min(v for v in known.values() if v > known[linker + LAST]) & ~1
    symbols = Symbols(data, start, end)
    with tempfile.TemporaryDirectory(prefix="memory") as t:
        code, names = linked(start, symbols.at, t, {f: [*o, *(["-DALWAYS"] if always else [])] for f, o in SOURCES.items() if malloc or f == SOURCE})
    if len(code) > end - start:
        sys.exit(f"{len(code)} bytes, there is room for {end - start}")
    new = {n: (v, size) for n, v, size, _ in names if n[0] != "$"}
    out = bytearray(data)
    out[elf.offset(start):elf.offset(end)] = code.ljust(end - start, b"\0")
    symbols.replace(out, [(linker + n, *x) for n, *x in names if not (linker and n[0] == "$")])  # the linker's marks for code and data have other names
    for _, off, va, _, size, *_ in (h for h in elf.ph if h[0] == 0x70000001):  # no rules for exceptions from the old code
        for k in range(0, size, 8):
            at = va + k + nt.sext(struct.unpack_from("<I", data, off + k)[0], 31)
            if start <= at < end:
                struct.pack_into("<I", out, off + k + 4, 1)
    for old, name in {**JUMPS, **(LINKER_JUMPS if linker else {})}.items() if memcpy else ():
        at, to = known[linker + old], new[name][0]
        jump = nt.arm_branch(at, to) if not at & 1 else struct.pack("<HH", 0x4778, 0x46c0) + nt.arm_branch((at & ~1) + 4, to)  # bx pc; nop: from Thumb to ARM
        assert not at & 2 and not to & 3, old
        out[elf.offset(at & ~1):elf.offset(at & ~1) + len(jump)] = jump
    # Without this file the library takes the versions for the A15, and those for the others are gone.
    assert data.count(VARIANT) == 1
    out[data.index(VARIANT)] = 0
    if not linker:
        if malloc:
            at, _, size = symbols.at["pthread_exit"]  # there jemalloc's data of the thread end
            calls = [pc for pc in range(at & ~1, (at & ~1) + size, 2) if data[elf.offset(pc):elf.offset(pc) + 4] == android_hooks.call(pc, known["_Z21pthread_key_clean_allv"])]
            assert len(calls) == 1
            out[elf.offset(calls[0]):elf.offset(calls[0]) + 4] = nt.thumb_branch(calls[0], new["leave"][0] & ~1, link=True)
        exports = {n: f for n, f in EXPORTS.items() if (malloc if n in MALLOC else memcpy)}
        exported, size = next((h[4], h[5]) for h in heads_of(data) if h[1] == 11)
        strings, left = elf.offset(elf.dynamic[5]), set(exports)
        for off in range(exported, exported + size, 16):
            name, _, _, info, _, section = struct.unpack_from("<IIIBBH", data, off)
            name = data[strings + name:data.index(b"\0", strings + name)].decode()
            if name in exports and section:
                struct.pack_into("<IIB", out, off + 4, *new[exports[name]], info & 0xf0 | 2)  # some were functions that choose a version
                left.discard(name)
        assert not left, left
    report(f"{' and '.join([*(['memcpy, memset and others'] if memcpy else []), *(['malloc'] if malloc else [])])}: {len(code)} of {end - start} bytes")
    return bytes(out)


TEST = r"""
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
void *a5_memcpy(void *, const void *, size_t), *a5_memmove(void *, const void *, size_t), *a5_memset(void *, int, size_t), a5_memclr(void *, size_t), a5_aeabi_memset(void *, size_t, int), *a5_memchr(const void *, int, size_t);
int a5_memcmp(const void *, const void *, size_t);
struct hash { unsigned int hash, length; } a5_gnu_hash(const char *);
static unsigned char a[4096], b[4096], c[4096];
static unsigned int seed = 1, bad, n;
static unsigned int some(void) { return (seed = seed * 1103515245 + 12345) >> 16; }
static void fresh(void) { for (int i = 0; i < 4096; i++) a[i] = b[i] = c[i] = some(); }
static int differ(const unsigned char *x, const unsigned char *y) { for (int i = 0; i < 4096; i++) if (x[i] != y[i]) return 1; return 0; }
static void check(int wrong, const char *what) { n++; if (wrong && bad++ < 5) printf("%s\n", what); }
static void set(unsigned char *at, int size, int v, int how)
{
	void *r = at;
	for (int i = 0; i < size; i++) b[at - a + i] = v;
	if (how == 0) r = a5_memset(at, v, size); else if (how == 1) a5_aeabi_memset(at, size, v); else a5_memclr(at, size);
	check(r != at || differ(a, b), "memset");
}
static void search(const unsigned char *at, int size, int v)
{
	const unsigned char *r = NULL;
	for (int i = size - 1; i >= 0; i--) if (at[i] == (unsigned char)v) r = at + i;
	check(a5_memchr(at, v, size) != r, "memchr");
}
static void compare(const unsigned char *x, const unsigned char *y, int size)
{
	int r = 0, got = a5_memcmp(x, y, size);
	for (int i = size - 1; i >= 0; i--) if (x[i] != y[i]) r = x[i] - y[i];
	check((got > 0) != (r > 0) || (got < 0) != (r < 0), "memcmp");
}
static void hash(const unsigned char *at)
{
	struct hash r = a5_gnu_hash((const char *)at);
	unsigned int h = 5381, k = 0;
	for (; at[k]; k++) h = h * 33 + at[k];
	check(r.hash != h || r.length != k, "hash");
}
int main(void)
{
	for (int size = 0; size < 300; size++)
		for (int d = 0; d < 8; d++) {
			for (int s = 0; s < 8; s++) {	/* apart */
				fresh();
				void *r = a5_memcpy(a + 1000 + d, a + 2000 + s, size);
				for (int i = 0; i < size; i++) b[1000 + d + i] = c[2000 + s + i];
				check(r != a + 1000 + d || differ(a, b), "memcpy");
			}
			fresh();
			set(a + 1000 + 4 * d + d % 4, size, 0x1ab, 0); set(a + 1700 + 3 * d, size, -1, 1); set(a + 2300 + 5 * d, size, 0, 2); set(a + 3000 + 8 * d, size, 5, 0);
		}
	for (int size = 0; size < 200; size++)
		for (int d = 0; d < 4; d++)
			for (int by = -80; by <= 80; by++) {	/* one over the other */
				fresh();
				void *r = a5_memmove(a + 1000 + d + by, a + 1000 + d, size);
				for (int i = 0; i < size; i++) b[1000 + d + by + i] = c[1000 + d + i];
				check(r != a + 1000 + d + by || differ(a, b), "memmove");
			}
	/* at both ends of a page between two that nobody may touch */
	unsigned char *page = mmap(NULL, 3 * 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) + 4096, *other = mmap(NULL, 3 * 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) + 4096;
	mprotect(page, 4096, PROT_READ | PROT_WRITE); mprotect(other, 4096, PROT_READ | PROT_WRITE);
	for (int size = 0; size < 150; size++)
		for (int end = 0; end < 2; end++) {
			unsigned char *x = end ? page + 4096 - size : page, *y = end ? other + 4096 - size : other;
			a5_memset(x, 7, size); a5_memmove(y, x, size); a5_memcpy(y, x, size);
			compare(x, y, size); search(x, size, 9); search(x, size, 7);
			for (int i = 0; i < size; i++) {
				x[i] = 0x80; compare(x, y, size); compare(y, x, size); search(x, size, 0x180); search(x + i, size - i, 0x80);
				x[size - 1] = 6; compare(x, y, size); y[i] = 0x81; compare(x, y, size); compare(y, x, size); x[i] = y[i] = 7; x[size - 1] = 7;
			}
		}
	for (int size = 0; size < 200; size++)
		for (int i = 0; i < 40; i++) {	/* a name that ends with the page, and one somewhere before it */
			for (int k = 1; k <= size; k++) page[4095 - k] = some() % 255 + 1;
			page[4095] = 0; hash(page + 4095 - size);
			page[4095 - some() % (size + 1)] = 0; hash(page + 4095 - size);
		}
	for (int i = 0; i < 300000; i++) {	/* any place, few different bytes */
		int size = some() % (i % 8 ? 40 : 700), x = some() % 16, y = some() % 16;
		if (i % 100 == 0) for (int k = 0; k < 4096; k++) a[k] = b[k] = some() % 3 * 127;
		if (i % 3) memcpy(b + 2000 + y, a + 1000 + x, size);
		if (size && i % 3 == 1) b[2000 + y + some() % size] ^= 1 << some() % 8;
		compare(a + 1000 + x, b + 2000 + y, size); search(a + 1000 + x, size, some() % 5 * 127);
	}
	printf("%u cases, %u bad\n", n, bad);
	return bad != 0;
}
"""


def test():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))  # a crash must not leave a dump with the environment in the project
    with tempfile.TemporaryDirectory(prefix="memory") as t:
        open(f"{t}/t.c", "w").write(TEST)
        r = f"{nt.PROJECT}/vendor/alpine/sysroot"
        here = subprocess.run(["clang", "-print-resource-dir"], capture_output=True, text=True, check=True).stdout.strip()
        subprocess.run(["clang", "--target=armv7-alpine-linux-musleabihf", f"--sysroot={r}", "-resource-dir", f"{r}/usr/lib/llvm23/lib/clang/23", "-isystem", f"{here}/include", "-fuse-ld=lld", "-static", "-O2", "-marm",
                        "-mcpu=cortex-a5", "-mfpu=vfpv3-d16", "-fno-builtin", "-rtlib=compiler-rt", "-unwindlib=none", "-o", f"{t}/t", f"{t}/t.c", SOURCE], check=True)
        return subprocess.run(["qemu-arm-static", "-cpu", "cortex-a15", f"{t}/t"]).returncode


def root(folder, tree, program, change):
    """A small Android in folder with the C library of tree, whose files go through change(), and the program."""
    os.makedirs(f"{folder}/system/lib")
    os.makedirs(f"{folder}/system/bin")
    apex = f"{tree}/system/apex/com.android.runtime"
    for source, target in ((f"{apex}/bin/linker", "bin/linker"), (f"{apex}/lib/bionic/libc.so", "lib/libc.so")):
        with open(source, "rb") as f, open(f"{folder}/system/{target}", "wb") as g:
            g.write(change(f.read()))
    os.chmod(f"{folder}/system/bin/linker", 0o755)
    shutil.copy(f"{apex}/lib/bionic/libdl.so", f"{folder}/system/lib")
    subprocess.run([f"{android_hooks.NDK}/clang", "--target=armv7a-linux-androideabi33", "-O1", "-fno-builtin", "-Wall", "-o", f"{folder}/t", f"{nt.PROJECT}/mainline/android/{program}", "-ldl"], check=True)
    # Android's library wants a process number below 65536, so the program gets its own
    return ["timeout", "120", "unshare", "-Urpf", "--kill-child", "qemu-arm-static", "-cpu", "cortex-a15", "-L", folder, f"{folder}/t"]


def test_malloc(tree, runs=9):
    """Runs malloc_test.c with the patched libraries of a system image, whose files lie in tree.
    About one run in a hundred stops after round 0, 2 or 4 (exit 124), with Android's own malloc too: a child waits for a lock of je_extent_mutex_pool that another thread held during the fork."""
    with tempfile.TemporaryDirectory(prefix="malloc") as t:
        command = root(t, tree, "malloc_test.c", lambda d: patched(d, always=True))
        bad = 0
        for seed in range(1, runs + 1):
            r = subprocess.run([*command, str(seed), str(seed % 7 + 1), "3000"], capture_output=True, text=True)
            good = r.returncode == 0 and r.stdout.endswith("ok\n")
            bad += not good
            print(f"malloc, seed {seed}, {seed % 7 + 1} threads: {'right' if good else f'NOT GOOD, exit {r.returncode}: {r.stdout[-300:]} {r.stderr[-300:]}'}")
        return bad


def mistakes(tree):
    """What Android's malloc and ours do with the usual mistakes of a program."""
    said = {}
    for name, change in ("Android's", lambda d: d), ("the stock off", lambda d: patched(d, lambda _: None)), ("the stock on", lambda d: patched(d, lambda _: None, always=True)):
        with tempfile.TemporaryDirectory(prefix="malloc") as t:
            for line in subprocess.run(root(t, tree, "malloc_mistakes.c", change), capture_output=True, text=True).stdout.splitlines():
                what, _, answer = line.partition(": ")
                said.setdefault(what, []).append(f"{name}: {answer}")
    for what, answers in said.items():
        print(f"{what:46} {'  '.join(f'{a:42}' for a in answers)}")


if __name__ == "__main__":
    if sys.argv[1:2] == ["test"]:
        sys.exit(test() or len(sys.argv) > 2 and test_malloc(sys.argv[2]) != 0)
    if sys.argv[1:2] == ["mistakes"]:
        sys.exit(mistakes(sys.argv[2]))
    with open(sys.argv[1], "rb") as f:
        d = patched(f.read())
    with open(sys.argv[2], "wb") as f:
        f.write(d)
