#!/usr/bin/env python3
"""Put mainline/android/memory.c into Android's C library: android_memory.py IN.so OUT.so. android_memory.py test compares it with plain loops.

The code goes into the place of the versions for the Cortex-A7 and A9, which an A5 never uses. The library takes the ones for the A15 on processors that it does not know, and these jump to the new code."""
import os, resource, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_hooks, neon_translate as nt

SOURCE = f"{nt.PROJECT}/mainline/android/memory.c"
FLAGS = ["--target=armv7a-linux-androideabi33", "-mcpu=cortex-a5", "-mfpu=vfpv3-d16", "-marm", "-O2", "-Wall", "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables"]
NEW = {"__memcpy_a15": "a5_memcpy", "memmove_a15": "a5_memmove", "memset_a15": "a5_memset"}
FIRST, BEHIND = "__memcpy_a7", "stpcpy_a9"


def patched(data, report=print):
    elf = nt.Elf(data)
    known = android_hooks.names(elf)
    start, end = known[FIRST] & ~1, known[BEHIND] & ~1
    with tempfile.TemporaryDirectory(prefix="memory") as t:
        subprocess.run([f"{android_hooks.NDK}/clang", *FLAGS, "-c", SOURCE, "-o", f"{t}/m.o"], check=True)
        with open(f"{t}/link.ld", "w") as f:
            f.write(f"SECTIONS {{ . = 0x{start:x}; .text : {{ *(.text .text.* .rodata .rodata.*) }} /DISCARD/ : {{ *(.ARM.ex*) *(.comment) *(.note*) }} }}")
        subprocess.run(["ld.lld", "-T", f"{t}/link.ld", "-e", "0", "-o", f"{t}/m.elf", f"{t}/m.o"], check=True)
        subprocess.run(["llvm-objcopy", "-O", "binary", "-j", ".text", f"{t}/m.elf", f"{t}/m.bin"], check=True)
        code = open(f"{t}/m.bin", "rb").read()
        places = {f[2]: int(f[0], 16) for f in (l.split() for l in subprocess.run(["llvm-nm", f"{t}/m.elf"], capture_output=True, text=True, check=True).stdout.splitlines()) if len(f) == 3}
    if len(code) > end - start:
        sys.exit(f"{len(code)} bytes, there is room for {end - start}")
    out = bytearray(data)
    out[elf.offset(start):elf.offset(start) + len(code)] = code
    for old, new in NEW.items():
        at = known[old]
        assert not at & 3, old
        struct.pack_into("<I", out, elf.offset(at), 0xEA000000 | (places[new] - at - 8 >> 2) & 0xFFFFFF)  # b
    report(f"memcpy, memmove and memset: {len(code)} of {end - start} bytes")
    return bytes(out)


TEST = r"""
#include <stdio.h>
#include <string.h>
void *a5_memcpy(void *, const void *, size_t), *a5_memmove(void *, const void *, size_t), *a5_memset(void *, int, size_t);
static unsigned char a[4096], b[4096], c[4096];
static unsigned int seed = 1;
static void fresh(void) { for (int i = 0; i < 4096; i++) a[i] = b[i] = c[i] = (seed = seed * 1103515245 + 12345) >> 16; }
static int differ(const unsigned char *x, const unsigned char *y) { for (int i = 0; i < 4096; i++) if (x[i] != y[i]) return 1; return 0; }
int main(void)
{
	unsigned int bad = 0, n = 0;
	for (int size = 0; size < 300; size++)
		for (int d = 0; d < 8; d++) {
			for (int s = 0; s < 8; s++, n++) {	/* apart */
				fresh();
				if (a5_memcpy(a + 1000 + d, a + 2000 + s, size) != a + 1000 + d) bad++;
				for (int i = 0; i < size; i++) b[1000 + d + i] = c[2000 + s + i];
				bad += differ(a, b);
			}
			for (int v = 0; v < 512; v += 171, n++) {
				fresh();
				if (a5_memset(a + 1000 + d, v, size) != a + 1000 + d) bad++;
				for (int i = 0; i < size; i++) b[1000 + d + i] = v;
				bad += differ(a, b);
			}
		}
	for (int size = 0; size < 200; size++)
		for (int d = 0; d < 4; d++)
			for (int by = -80; by <= 80; by++, n++) {	/* one over the other */
				fresh();
				if (a5_memmove(a + 1000 + d + by, a + 1000 + d, size) != a + 1000 + d + by) bad++;
				for (int i = 0; i < size; i++) b[1000 + d + by + i] = c[1000 + d + i];
				bad += differ(a, b);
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


if __name__ == "__main__":
    if sys.argv[1:] == ["test"]:
        sys.exit(test())
    with open(sys.argv[1], "rb") as f:
        d = patched(f.read())
    with open(sys.argv[2], "wb") as f:
        f.write(d)
