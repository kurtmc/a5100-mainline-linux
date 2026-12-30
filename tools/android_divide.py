#!/usr/bin/env python3
"""Put the division of mainline/android/divide.c into an Android library or program: android_divide.py IN OUT. android_divide.py test shows that the results are right.

The compiler built the same functions into every library, so they are found by their bytes, and the new ones are shorter than the old."""
import functools, hashlib, os, re, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_hooks, neon_translate as nt

SOURCE = f"{nt.PROJECT}/mainline/android/divide.c"
FLAGS = ["--target=armv7a-linux-androideabi33", "-mcpu=cortex-a5", "-mfpu=vfpv3-d16", "-marm", "-Os", "-Wall", "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
         "-fomit-frame-pointer", "-mllvm", "-post-RA-scheduler=0"]
# name: (how it begins, size, branches to other functions, SHA-256 with 0 in place of these)
OLD = {"udivsi3": ("010051e30b00003a1eff2f01010050e1", 464, (64,), "1ba60fd2cbe93ce515d61b9a39ed27a312e6fc5026072ef7e31ab57c147edde3"),
       "udivmodsi4": ("010051e37300003a6f00000a010050e1", 480, (476,), "cf45b981218cd98b0b16b3d26245aaf092e401abc28d23b0b11f79173d85b2da"),
       "udivmoddi4": ("f04f2de904d04de228509de50380a0e1", 720, (312, 432), "69885285f510cc6dc39b4c8f48d3fe687d4a29d0320d19f3037af2fb6f66e4ea"),
       "uidivmod": ("04e02de504d04de20d20a0e1", 28, (12,), "74509d5129c0471e23e470f974d1ba8cb0c2502aaafb2efee7980350df249caf")}  # calls udivmodsi4


@functools.cache
def code():
    """{name: code}, and where in udivmodsi4 the function begins that gives the rest in a register."""
    with tempfile.TemporaryDirectory(prefix="divide") as t:
        subprocess.run([f"{android_hooks.NDK}/clang", *FLAGS, "-c", SOURCE, "-o", f"{t}/d.o"], check=True)
        made = {}
        for name in ("udivsi3", "udivmodsi4", "udivmoddi4"):  # each for itself: they only call what is in the same section
            with open(f"{t}/link.ld", "w") as f:
                f.write(f"SECTIONS {{ . = 0x10000; .text : {{ *(.{name}) }} /DISCARD/ : {{ *(.udiv*) *(.ARM.ex*) *(.comment) *(.note*) }} }}")
            subprocess.run(["ld.lld", "-T", f"{t}/link.ld", "-e", "0", "-o", f"{t}/{name}", f"{t}/d.o"], check=True)
            subprocess.run(["llvm-objcopy", "-O", "binary", "-j", ".text", f"{t}/{name}", f"{t}/{name}.bin"], check=True)
            made[name] = open(f"{t}/{name}.bin", "rb").read()
            assert len(made[name]) <= OLD[name][1], f"{name}: {len(made[name])} bytes"
        inner = next(int(l.split()[0], 16) for l in subprocess.run(["llvm-nm", f"{t}/udivmodsi4"], capture_output=True, text=True, check=True).stdout.splitlines() if l.endswith(" new_uidivmod"))
    return made, inner - 0x10000


def patched(data, report=print):
    """The file with the new functions, or None if it has none of the old ones."""
    out, found, (new, inner) = None, {}, code()
    for name, (begin, size, branches, digest) in OLD.items():
        begin, at = bytes.fromhex(begin), -1
        while (at := data.find(begin, at + 1)) >= 0:
            if at & 3:
                continue
            old = bytearray(data[at:at + size])
            for k in branches:
                old[k:k + 4] = bytes(4)
            if hashlib.sha256(old).hexdigest() != digest:
                continue
            if name == "uidivmod":
                to = at + 12 + 8 + 4 * nt.sext(struct.unpack_from("<I", data, at + 12)[0] & 0xffffff, 24)
                if to not in found.get("udivmodsi4", ()):
                    continue
                text = nt.arm_branch(at, to + inner)
            else:
                text = new[name].ljust(size, b"\0")
            out = out or bytearray(data)
            out[at:at + len(text)] = text
            found.setdefault(name, []).append(at)
    if out is None:
        return None
    report("division: " + ", ".join(f"{len(v)} {k}" for k, v in found.items()))
    return bytes(out)


# For every divisor b: z is never too big, and what two steps leave of any a is less than 2 * b. With e = 2^32 - z * b, the first step leaves less than b + e, and the second less than b + (b + e) * e / 2^32.
PROOF = r"""
#include <stdint.h>
#include <stdio.h>
#include <pthread.h>
const uint8_t table[256] = { [128] = TABLE };
static void *run(void *part)
{
	for (uint64_t b = (uintptr_t)part ? (uintptr_t)part : 5; b < 1ull << 32; b += 5) {
		int s = __builtin_clz(b);
		uint32_t z = (uint32_t)table[(uint32_t)(b << s) >> 24] << 24 >> (31 - s);
		for (int i = 0; i < 2; i++) z += (uint64_t)z * (uint32_t)-(z * (uint32_t)b) >> 32;
		uint64_t e = (1ull << 32) - z * b;
		if (z * b > 1ull << 32 || (unsigned __int128)(b + e) * e > (unsigned __int128)b << 32) { printf("not proved for %llu\n", (unsigned long long)b); return part + 1; }
	}
	return NULL;
}
uint64_t new_udivmoddi4(uint64_t, uint64_t, uint64_t *);
static uint64_t x[4] = { 1, 2, 3, 4 };
static uint64_t some(void) { uint64_t t = x[0] ^ x[0] << 23; x[0] = x[1]; x[1] = t ^ t >> 17 ^ x[1] ^ x[1] >> 26; return x[1] + x[0]; }
static int wrong(uint64_t a, uint64_t b) { uint64_t r, q = new_udivmoddi4(a, b, &r); if (q == a / b && r == a % b) return 0; printf("%llx / %llx = %llx, rest %llx\n", (long long)a, (long long)b, (long long)q, (long long)r); return 1; }
int main(void)
{
	pthread_t t[5]; void *bad; int all = 0;
	for (uintptr_t k = 0; k < 5; k++) pthread_create(&t[k], NULL, run, (void *)k);
	for (int k = 0; k < 5; k++) { pthread_join(t[k], &bad); all += bad != NULL; }
	if (!all) puts("32 bits: proved for every divisor");
	for (long i = 0; i < 300000000 && all < 5; i++) {
		uint64_t a = some(), b = some(), how = some();
		a >>= how & 63; b >>= how >> 6 & 63; b += !b;
		if (how >> 12 & 1) a = a / b * b - (how >> 13 & 1);	/* where the result changes */
		if (how >> 14 & 1) b |= -1ull << (how >> 15 & 31);
		all += wrong(a, b);
	}
	if (!all) puts("64 bits: 300 million pairs are right");
	return all != 0;
}
"""

TEST = r"""
#include <stdint.h>
#include <stdio.h>
uint32_t new_udivsi3(uint32_t, uint32_t), new_udivmodsi4(uint32_t, uint32_t, uint32_t *);
uint64_t new_uidivmod(uint32_t, uint32_t), new_udivmoddi4(uint64_t, uint64_t, uint64_t *);
static uint32_t seed = 1; static long n; static int bad;
static uint32_t some(void) { seed ^= seed << 13; seed ^= seed >> 17; return seed ^= seed << 5; }
static void pair(uint32_t a, uint32_t b)
{
	uint32_t q = b ? a / b : 0, r = a - q * b, r1 = ~r;	/* the processor's own instruction */
	uint64_t both = new_uidivmod(a, b);
	register uint32_t r4 asm("r4") = a; asm volatile("" : "+r"(r4));
	n++;
	if (new_udivsi3(a, b) != q || new_udivmodsi4(a, b, &r1) != q || r1 != r || (uint32_t)both != q || both >> 32 != r) if (bad++ < 5) printf("%u / %u\n", a, b);
}
static void wide(uint64_t a, uint64_t b)
{
	uint64_t r = 0, q = new_udivmoddi4(a, b, &r);
	n++;
	if (q != a / b || r != a % b || new_udivmoddi4(a, b, 0) != q) if (bad++ < 5) printf("%llx / %llx\n", a, b);
}
int main(void)
{
	static uint64_t edge[400]; int k = 0;
	for (int i = 0; i < 64; i++) for (int d = -2; d < 3; d++) edge[k++] = (1ull << i) + d;
	for (uint64_t x = 3; k < 400; x = x * 5 + 7) edge[k++] = x;
	for (int i = 0; i < k; i++) for (int j = 0; j < k; j++) { pair(edge[i], edge[j]); pair(edge[i] * edge[j], edge[j]); pair(edge[i] * edge[j] - 1, edge[j]); if (edge[j]) { wide(edge[i], edge[j]); wide(edge[i] * edge[j], edge[j]); wide(edge[i] * edge[j] - 1, edge[j]); } }
	for (int i = 0; i < 6000000; i++) {
		uint32_t how = some(); uint64_t a = (uint64_t)some() << 32 | some(), b = (uint64_t)some() << 32 | some();
		pair(some() >> (how & 31), some() >> (how >> 5 & 31));
		if (i % 4 == 0 && (b >>= how >> 10 & 63)) wide(a >> (how >> 16 & 63), b);
	}
	printf("%ld divisions, %d bad\n", n, bad);
	return bad != 0;
}
"""


def test():
    table = ", ".join(re.findall(r"\d+", " ".join(re.findall(r"\.byte([\d, \t]+)", open(SOURCE).read()))))
    assert table.count(",") == 127
    with tempfile.TemporaryDirectory(prefix="divide") as t:
        open(f"{t}/p.c", "w").write(PROOF.replace("TABLE", table))
        open(f"{t}/t.c", "w").write(TEST)
        subprocess.run(["clang", "-O2", "-pthread", "-w", "-o", f"{t}/p", f"{t}/p.c", SOURCE], check=True)
        good = subprocess.run(["nice", f"{t}/p"]).returncode == 0
        r = f"{nt.PROJECT}/vendor/alpine/sysroot"
        here = subprocess.run(["clang", "-print-resource-dir"], capture_output=True, text=True, check=True).stdout.strip()
        subprocess.run([f"{android_hooks.NDK}/clang", *FLAGS, "-c", SOURCE, "-o", f"{t}/d.o"], check=True)
        subprocess.run(["clang", "--target=armv7-alpine-linux-musleabihf", f"--sysroot={r}", "-resource-dir", f"{r}/usr/lib/llvm23/lib/clang/23", "-isystem", f"{here}/include", "-fuse-ld=lld", "-static", "-O2", "-marm", "-w",
                        "-mcpu=cortex-a15", "-mfpu=vfpv3-d16", "-Wl,--no-warn-mismatch", "-rtlib=compiler-rt", "-unwindlib=none", "-o", f"{t}/t", f"{t}/t.c", f"{t}/d.o"], check=True)
        return not (subprocess.run(["qemu-arm-static", "-cpu", "cortex-a15", f"{t}/t"]).returncode == 0 and good)


if __name__ == "__main__":
    if sys.argv[1:] == ["test"]:
        sys.exit(test())
    with open(sys.argv[1], "rb") as f:
        d = patched(f.read())
    if d is None:
        sys.exit("nothing to replace")
    with open(sys.argv[2], "wb") as f:
        f.write(d)
    os.chmod(sys.argv[2], os.stat(sys.argv[1]).st_mode)
