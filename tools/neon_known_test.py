#!/usr/bin/env python3
"""Build mainline/neon/test_known.c with BoringSSL's own code, and run it on a processor with NEON (QEMU's): neon_known_test.py FOLDER OUT [SEED COUNT THREADS]

FOLDER is that of tools/neon_known.py, and has crypto/poly1305/poly1305_arm.cc, poly1305_tests.txt, crypto/cipher/test/chacha20_poly1305_tests.txt and crypto/chacha/chacha_test.cc, too. OUT gets the program test_known and its vectors, for a machine without NEON. The line SUM has to be the same there."""
import os, re, subprocess, sys

P = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SHIM = """typedef unsigned char uint8_t; typedef unsigned uint32_t; typedef __SIZE_TYPE__ size_t; typedef __UINTPTR_TYPE__ uintptr_t; typedef uint8_t poly1305_state[512];
#define OPENSSL_POLY1305_NEON
#define BSSL_NAMESPACE_BEGIN
#define BSSL_NAMESPACE_END
#define assert(x)
#define OPENSSL_memcpy __builtin_memcpy
extern "C" { struct alignas(16) fe1305x2 { uint32_t v[12]; };
void openssl_poly1305_neon2_addmulmod(fe1305x2 *r, const fe1305x2 *x, const fe1305x2 *y, const fe1305x2 *c); int openssl_poly1305_neon2_blocks(fe1305x2 *h, const fe1305x2 *precomp, const unsigned char *in, unsigned int inlen);
static inline uint32_t CRYPTO_load_u32_le(const void *p) { uint32_t a; __builtin_memcpy(&a, p, 4); return a; }
static inline void CRYPTO_store_u32_le(void *p, uint32_t a) { __builtin_memcpy(p, &a, 4); }
static inline void *align_pointer(void *p, size_t n) { return (void *)(((uintptr_t)p + n - 1) & -n); }
"""


def value(text):
    return text[1:-1].encode().hex() or "-" if text.startswith('"') else text or "-"


def vectors(folder):
    """One line for each of BoringSSL's vectors, see test_known.c"""
    array = lambda name: "".join(re.findall(r"0x([0-9a-f]{2})", re.search(rf"k{name}\[[0-9]*\] = \{{(.*?)\}};", chacha, re.S)[1]))
    chacha = open(f"{folder}/chacha_test.cc").read()
    yield f"C {array('Key')} {array('Nonce')} 2a000000 {array('Input')} {array('Output')}"
    yield f"C {array('Key')} {array('Nonce')} ffffffff {array('Input')} {array('OverflowOutput')}" if re.search(r"kOverflowCounter = (0xffffffff|UINT32_MAX)", chacha) else "#"
    for block in re.split(r"\n\s*\n", open(f"{folder}/poly1305_tests.txt").read()):
        v = dict(re.findall(r"^(\w+) = (.*)$", block, re.M))
        if v:
            yield f"P {v['Key']} {value(v['Input'])} {v['MAC']}"
    for block in re.split(r"\n\s*\n", open(f"{folder}/chacha20_poly1305_tests.txt").read()):
        v = dict(re.findall(r"^(\w+): ?(.*)$", block, re.M))
        if v and not {"NO_SEAL", "FAILS", "TAG_LEN"} & set(v):
            yield "A " + " ".join(value(v[k]) for k in ("KEY", "NONCE", "AD", "IN", "CT", "TAG"))


def main():
    folder, out = sys.argv[1:3]
    os.makedirs(out, exist_ok=True)
    open(f"{out}/vectors", "w").write("\n".join(vectors(folder)) + "\n")
    with open(f"{folder}/poly1305_arm.cc") as f, open(f"{out}/poly1305_arm.cc", "w") as g:
        g.write(SHIM + re.sub(r"^#include.*$", "", f.read(), flags=re.M) + "}\n")
    sysroot = f"{P}/vendor/alpine/sysroot"
    machine = ["--target=armv7-alpine-linux-musleabihf", f"--sysroot={sysroot}", "-marm", "-mcpu=cortex-a5", "-mfpu=vfpv4-d16"]
    own = subprocess.run(["clang", "-print-resource-dir"], capture_output=True, text=True).stdout.strip()
    objects = [f"{out}/poly.o", f"{out}/mac.o"]
    for name, more in (("arm", []), ("thumb", ["-mthumb"])):
        for source in ("chacha-armv4-linux", "sha1-armv4-large-linux"):
            subprocess.run(["clang", "--target=armv7a-linux-androideabi24", *more, f"-I{folder}/include", "-c", f"{folder}/{source}.S", "-o", f"{out}/{name}-{source}.o"], check=True)
            if more:
                subprocess.run(["llvm-objcopy", "--prefix-symbols=t_", f"{out}/{name}-{source}.o"], check=True)
            objects += [f"{out}/{name}-{source}.o"]
    subprocess.run(["clang", "--target=armv7a-linux-androideabi24", f"-I{folder}/include", "-c", f"{folder}/poly1305_arm_asm.S", "-o", f"{out}/poly.o"], check=True)
    subprocess.run(["clang", *machine, "-O1", "-fno-exceptions", "-fno-rtti", "-nostdinc", "-c", f"{out}/poly1305_arm.cc", "-o", f"{out}/mac.o"], check=True)
    subprocess.run(["clang", *machine, f"-resource-dir={sysroot}/usr/lib/llvm23/lib/clang/23", "-isystem", f"{own}/include", "-fuse-ld=lld", "-static", "-O1", "-rtlib=compiler-rt", "-unwindlib=none", "-Wall", "-Wno-psabi", "-Wno-parentheses", "-Wno-pointer-to-int-cast",
                    "-o", f"{out}/test_known", f"{P}/mainline/neon/test_known.c", *objects], check=True)
    sys.exit(subprocess.run(["qemu-arm-static", "-cpu", "cortex-a15", f"{out}/test_known", f"{out}/vectors", *(sys.argv[3:6] or ["1", "300", "4"]), "0"]).returncode)


if __name__ == "__main__":
    main() if len(sys.argv) in (3, 6) else sys.exit(__doc__)
