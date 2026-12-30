"""Which function is at this address of a program file? Reads ELF files as Android has them: with .symtab, with .dynsym only, or with the packed .gnu_debugdata."""
import lzma, struct, subprocess
import numpy as np


class Elf:
    def __init__(self, data):
        if data[:5] != b"\x7fELF\x01":
            raise ValueError("no 32-bit ELF file")
        self.data = data
        phoff, shoff = struct.unpack_from("<II", data, 28)
        phsize, phnum, shsize, shnum, names = struct.unpack_from("<HHHHH", data, 42)
        self.loads = [(off, vaddr, size) for kind, off, vaddr, _, size, *_ in (struct.unpack_from("<8I", data, phoff + i * phsize) for i in range(phnum)) if kind == 1]
        sections = [struct.unpack_from("<10I", data, shoff + i * shsize) for i in range(shnum)] if shoff and shoff + shnum * shsize <= len(data) else []
        text = sections[names] if sections else None
        self.sections = {data[text[4] + s[0]:data.index(b"\0", text[4] + s[0])].decode(): s for s in sections}

    def symbols(self):
        """{address: (size, name)} of all functions"""
        found = {}
        packed = self.sections.get(".gnu_debugdata")
        if packed:
            found |= Elf(lzma.decompress(self.data[packed[4]:packed[4] + packed[5]])).symbols()
        for name in ".dynsym", ".symtab":
            s = self.sections.get(name)
            if not s or s[1] == 8:
                continue
            strings = self.sections[".dynstr" if name == ".dynsym" else ".strtab"][4]
            for at, value, size, info, _, section in struct.iter_unpack("<IIIBBH", self.data[s[4]:s[4] + s[5] // 16 * 16]):
                if info & 15 in (0, 2, 10) and section and value:
                    text = self.data[strings + at:self.data.index(b"\0", strings + at)]
                    if text[:1] != b"$" and b"_DYNAMIC" not in text and (size or info & 15 == 2) and (value & ~1 not in found or info & 15 == 2):
                        found[value & ~1] = size, text.decode(errors="replace")
        return found


class Table:
    """Names for offsets in a file"""

    def __init__(self, symbols, loads=()):
        self.starts = np.array(sorted(symbols), dtype=np.uint64)
        self.ends = np.array([a + (symbols[a][0] or 1 << 30) for a in map(int, self.starts)], dtype=np.uint64)
        self.names = [symbols[a][1] for a in map(int, self.starts)]
        self.loads = loads

    @classmethod
    def file(cls, data):
        try:
            e = Elf(data)
            return cls(e.symbols(), e.loads)
        except (ValueError, struct.error, lzma.LZMAError, KeyError):
            return cls({})

    def addresses(self, offsets):
        """Offsets in the file to the addresses that the symbols use"""
        out = np.array(offsets, dtype=np.int64)
        for off, vaddr, size in self.loads:
            out = np.where((offsets >= off) & (offsets < off + size), offsets - off + vaddr, out)
        return out.astype(np.uint64)

    def places(self, offsets):
        """For each offset the number of its function, or -1, and whether it is the function's first instruction"""
        a = self.addresses(np.asarray(offsets, dtype=np.int64))
        if not len(self.starts):
            return np.full(len(a), -1), np.zeros(len(a), bool)
        n = np.searchsorted(self.starts, a, side="right").astype(np.int64) - 1
        inside = (n >= 0) & (a < self.ends[np.maximum(n, 0)])
        return np.where(inside, n, -1), inside & (a == self.starts[np.maximum(n, 0)])


def readable(names):
    """C++ and Rust names as in the source, without their arguments"""
    out = subprocess.run(["c++filt", "-p"], input="\n".join(names), capture_output=True, text=True).stdout.split("\n")
    return out[:len(names)] if len(out) >= len(names) else list(names)
