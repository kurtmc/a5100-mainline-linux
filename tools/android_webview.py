#!/usr/bin/env python3
"""LineageOS's WebView without NEON in its checksums: android_webview.py IN.apk OUT.apk

The library in there takes NEON for granted. Its SHA-1, SHA-256 and SHA-512 lie next to functions that do the same without NEON, so the NEON ones get a jump to those as their first instruction. Without it the camera's
kernel imitates some 900 instructions for each 64 bytes, and Google's sign-in page, which takes the SHA-256 of all its scripts, is not there after the 90 s that it is given. Nothing else in the file changes but the checksum of the library.
The result is tried in the processor of the package unicorn, against Python's hashlib."""
import hashlib, math, os, struct, sys, zipfile, zlib
import unicorn, unicorn.arm_const as arm

LIBRARY = "lib/armeabi-v7a/libwebviewchromium.so"
FUNCTIONS = {  # where the NEON function begins, the plain one, and the first two instructions of both
    "sha1": (0xba5a60, 0xba5500, (0xe92d5ff0, 0xe0812302), (0xe92d5ff0, 0xe0812302)),
    "sha256": (0xba7870, 0xba6a80, (0xe92d5ff0, 0xe24db050), (0xe0812302, 0xe92d4ff7)),
    "sha512": (0xba8e20, 0xba8960, (0xf57ff05f, 0xe0812382), (0xe0812382, 0xe92d5ff0)),
}


def root(p, bits):
    """The first bits behind the point of the square root of p: that is what SHA-2 begins with"""
    return math.isqrt(p << 2 * bits) & ((1 << bits) - 1)


def digest(library, name, text):
    """The checksum of text by the function at the NEON one's address. The VFP unit of this processor is off, so a NEON instruction ends it"""
    word, block = ("Q", 128) if name == "sha512" else ("I", 64)
    size = struct.calcsize(word)
    state = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0] if name == "sha1" else [root(p, 8 * size) for p in (2, 3, 5, 7, 11, 13, 17, 19)]
    data = text + b"\x80" + bytes(-(len(text) + 1 + 2 * size) % block) + (8 * len(text)).to_bytes(2 * size, "big")
    m = unicorn.Uc(unicorn.UC_ARCH_ARM, unicorn.UC_MODE_ARM)
    neon, code, room, end = FUNCTIONS[name][0], 0xba0000, 0x10000000, 0x10100000
    m.mem_map(code, 0x10000)
    m.mem_write(code, bytes(library[code:code + 0x10000]))
    m.mem_map(room, end - room)
    m.mem_write(room, struct.pack(f"<{len(state)}{word}", *state))
    m.mem_write(room + 0x1000, data)
    for register, x in (arm.UC_ARM_REG_R0, room), (arm.UC_ARM_REG_R1, room + 0x1000), (arm.UC_ARM_REG_R2, len(data) // block), (arm.UC_ARM_REG_SP, end - 0x1000), (arm.UC_ARM_REG_LR, end - 4):
        m.reg_write(register, x)
    m.emu_start(neon, end - 4)
    return struct.pack(f">{len(state)}{word}", *struct.unpack(f"<{len(state)}{word}", m.mem_read(room, len(state) * size)))


def patched(library):
    library = bytearray(library)
    for name, (neon, plain, *begins) in FUNCTIONS.items():
        for at, words in zip((neon, plain), begins):
            if struct.unpack_from("<2I", library, at) != words:
                sys.exit(f"{name} is not at {at:#x}: this is another WebView, look for the places again")
        library[neon:neon + 4] = struct.pack("<I", 0xea000000 | (plain - neon - 8 >> 2) & 0xffffff)
    for name in FUNCTIONS:
        for text in b"", b"abc", os.urandom(5000):
            if digest(library, name, text) != hashlib.new(name, text).digest():
                sys.exit(f"{name} is wrong")
    return bytes(library)


if __name__ == "__main__":
    source, target = sys.argv[1:]
    data = bytearray(open(source, "rb").read())
    with zipfile.ZipFile(source) as z:
        i = z.getinfo(LIBRARY)
        old = z.read(i)
    if i.compress_type:
        sys.exit("the library is compressed")
    names, extra = struct.unpack_from("<HH", data, i.header_offset + 26)
    at = i.header_offset + 30 + names + extra
    new = patched(old)
    data[at:at + len(new)] = new
    crc = struct.pack("<I", zlib.crc32(new))
    if data[i.header_offset + 14:i.header_offset + 18] != bytes(4):  # zeros: it is only in the list at the end
        data[i.header_offset + 14:i.header_offset + 18] = crc
    end = data.rfind(b"PK\5\6")
    entry = struct.unpack_from("<I", data, end + 16)[0]
    while data[entry + 46:entry + 46 + len(LIBRARY)] != LIBRARY.encode():
        entry += 46 + sum(struct.unpack_from("<3H", data, entry + 28))
    data[entry + 16:entry + 20] = crc
    with open(target, "wb") as f:
        f.write(data)
    with zipfile.ZipFile(target) as z:
        if z.read(LIBRARY) != new:
            sys.exit("the new file cannot be read")
    print(f"{target}: {', '.join(FUNCTIONS)} without NEON")
