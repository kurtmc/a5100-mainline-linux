#!/usr/bin/env python3
"""Make mainline/neon/known_code.h: the machine code of the NEON functions that the kernel knows (mainline/neon/known.h), from BoringSSL's sources.

neon_known.py make FOLDER        FOLDER has chacha-armv4-linux.S (gen/crypto/), sha1-armv4-large-linux.S (gen/bcm/), poly1305_arm_asm.S (crypto/poly1305/) and include/openssl/{asm_base,target,arm_arch}.h
neon_known.py find FILE..        which of these functions are in the libraries, APKs and images of files? "other": another version that the kernel does not know, with the number of words that are the same"""
import io, os, re, struct, subprocess, sys, tempfile, zipfile

HEADER = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "mainline/neon/known_code.h")
# Name here, source, function there, Thumb, and places in it: a word of code and the how many-th of its kind it is. The Thumb code's words have the first halfword on top, as in the kernel.
CHACHA = ("chacha-armv4-linux.S", "ChaCha20_ctr32_neon")
SHA1 = ("sha1-armv4-large-linux.S", "sha1_block_data_order_neon")
PLACES = {
    "chacha_arm": (*CHACHA, False, {"first": (0xf423228f, 0), "again": (0xf2208150, 1), "outer": (0xe89d03ff, 0), "done": (0xe28dd090, 0), "constants": (0xe24fee41, 0)}),
    "chacha_thumb": (*CHACHA, True, {"first": (0xf923228f, 0), "again": (0xef208150, 1), "outer": (0xe89d03ff, 0), "done": (0xb024, 0), "constants": (0xf2af3eac, 0)}),
    "poly1305_blocks": ("poly1305_arm_asm.S", "openssl_poly1305_neon2_blocks", False, {"first": (0xf421070d, 0), "done": (0xe1a00003, 0)}),
    "poly1305_multiply": ("poly1305_arm_asm.S", "openssl_poly1305_neon2_addmulmod", False, {"first": (0xf2800e7f, 0), "done": (0xe12fff1e, 0)}),
    "sha1_arm": (*SHA1, False, {"first": (0xf421020d, 0), "done": (0xe8bd9ff0, 0), "constants": (0xe24f8078, 0)}),
    "sha1_thumb": (*SHA1, True, {"first": (0xf921020d, 0), "done": (0xe8bd9ff0, 0), "constants": (0x0870, 0)}),  # the second half of the adr
}


def assemble(folder, source, function, thumb):
    with tempfile.TemporaryDirectory() as t:
        subprocess.run(["clang", "--target=armv7a-linux-androideabi24", *["-mthumb"] * thumb, f"-I{folder}/include", "-c", f"{folder}/{source}", "-o", f"{t}/o"], check=True)
        subprocess.run(["llvm-objcopy", "-O", "binary", "-j", ".text", f"{t}/o", f"{t}/text"], check=True)
        names = subprocess.run(["llvm-nm", "-n", f"{t}/o"], check=True, capture_output=True, text=True).stdout.split("\n")
        code = open(f"{t}/text", "rb").read()
    at = {n.split()[2]: int(n.split()[0], 16) & ~1 for n in names if len(n.split()) == 3 and n.split()[1] == "T"}
    begin = at.pop(function)
    return code[begin : min([a for a in at.values() if a > begin], default=len(code))]


def place(code, thumb, word, number):
    """Where in the code is this instruction?"""
    want = struct.pack("<HH", word >> 16, word & 0xffff) if thumb and word >> 16 else struct.pack("<H" if thumb else "<I", word)
    hits = [k for k in range(0, len(code), 2 if thumb else 4) if code.startswith(want, k)]
    if len(hits) <= number:
        sys.exit(f"no {word:08x} number {number} in the code")
    return hits[number]


def make(folder):
    out = ["/* SPDX-License-Identifier: Apache-2.0 */", "/*", " * Made by tools/neon_known.py from BoringSSL's sources: the code of functions that known.h does in one go. The kernel only compares with it, and never runs it.",
           " * ChaCha20_ctr32_neon and sha1_block_data_order_neon: by Andy Polyakov, CRYPTOGAMS. openssl_poly1305_neon2_*: public domain, by D. J. Bernstein and Peter Schwabe, SUPERCOP.",
           " * BoringSSL is Copyright The BoringSSL Authors and The OpenSSL Project Authors, under the Apache License 2.0 (https://www.apache.org/licenses/LICENSE-2.0), and so are these words of its code.", " */"]
    for name, (source, function, thumb, places) in PLACES.items():
        code = assemble(folder, source, function, thumb)
        assert len(code) % 4 == 0
        words = struct.unpack(f"<{len(code) // 4}I", code)
        out += ["", f"/* {function}{', Thumb' * thumb} */", f"static const u32 {name}[] = {{"]
        out += ["\t" + " ".join(f"0x{w:08x}," for w in words[k : k + 8]) for k in range(0, len(words), 8)] + ["};"]
        out += ["enum { " + ", ".join(f"{name.upper()}_{what.upper()} = {place(code, thumb, *p):#x}" for what, p in places.items()) + " };"]
    open(HEADER, "w").write("\n".join(out) + "\n")


def known():
    """Name -> code, and the word that is not compared"""
    text = open(HEADER).read()
    return {n: (b"".join(struct.pack("<I", int(w, 16)) for w in re.findall(r"0x[0-9a-f]{8}", body)), int((re.search(f"{n.upper()}_CONSTANTS = (0x[0-9a-f]+)", text) or [0, "-4"])[1], 16)) for n, body in re.findall(r"static const u32 (\w+)\[\] = \{(.*?)\};", text, re.S)}


def libraries(name, data):
    """Files inside of files: whatever is an ARM library"""
    if data[:4] == b"\x7fELF" and data[18] == 40:
        yield name, data
    elif data[:2] == b"PK":
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            for i in z.infolist():
                if i.file_size > 1000 and not i.filename.endswith((".dex", ".arsc", ".xml", ".png")):
                    yield from libraries(f"{name}!{i.filename}", z.read(i))


def find(files):
    for f in files:
        for name, data in libraries(os.path.basename(f), open(f, "rb").read()):
            for function, (code, skip) in known().items():
                said = None
                for k in range(0, len(code) - 32, 32):  # a piece of it, then all of it at the same distance
                    at = data.find(code[k : k + 32]) - k
                    if at >= 0 and (k + 32 <= skip or k > skip):
                        same = sum(data[at + j : at + j + 4] == code[j : j + 4] or j == skip for j in range(0, len(code), 4))
                        if said is None or same > said[0]:
                            said = same, at
                        if same == len(code) // 4:
                            break
                if said:
                    print(f"{name}: {function} {'known' if said[0] == len(code) // 4 else f'other, {said[0]} of {len(code) // 4} words'} at {said[1]:#x}")


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] not in ("make", "find"):
        sys.exit(__doc__)
    make(sys.argv[2]) if sys.argv[1] == "make" else find(sys.argv[2:])
