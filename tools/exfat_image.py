#!/usr/bin/env python3
"""Look into the image of an exFAT memory card, and fill one, without root and without the kernel's exFAT driver.

exfat_image.py IMAGE new SIZE            an empty card, for example 6G, with the 128 KB blocks that cards have. Needs mkfs.exfat
exfat_image.py IMAGE put SOURCE [NAME]   a file, or a folder with all that is in it, to the place NAME (default: the root)
exfat_image.py IMAGE ls [NAME]           size and name of every file. "?" stands before a name that the card's list of used blocks disagrees with
exfat_image.py IMAGE get NAME FILE       one file out of the card
exfat_image.py IMAGE state               clean, or not switched off properly
Writing is only for tests: a new folder has one block, 128 KB, which is enough for 1300 files. exfatfsck -n IMAGE checks what this program wrote."""
import datetime, os, struct, subprocess, sys

ENTRY = 32
FOLDER = 0x10


class Card:
    def __init__(self, path, write=False):
        self.f = open(path, "r+b" if write else "rb")
        b = self.f.read(512)
        if b[3:11] != b"EXFAT   ":
            raise ValueError(f"{path} is not exFAT")
        self.fat, _, heap, self.count, root = struct.unpack_from("<5I", b, 80)
        self.flags = struct.unpack_from("<H", b, 106)[0]
        self.sector = 1 << b[108]
        self.block = self.sector << b[109]
        self.heap = heap * self.sector
        self.root = {"name": "", "folder": True, "first": root, "size": None, "chain": True}
        used = next(e for e in self.entries(self.root) if e[0] == 0x81)
        self.used_first, used_size = struct.unpack_from("<IQ", used, 20)
        self.used = bytearray(self.content({"first": self.used_first, "size": used_size, "chain": True}))

    def at(self, block):
        return self.heap + (block - 2) * self.block

    def blocks(self, file):
        """The blocks of a file or folder, in order."""
        n = file["first"]
        if not n:
            return
        if not file["chain"]:
            yield from range(n, n + -(-file["size"] // self.block))
            return
        seen = set()
        while 2 <= n < self.count + 2 and n not in seen:
            seen.add(n)
            yield n
            self.f.seek(self.fat * self.sector + 4 * n)
            n = struct.unpack("<I", self.f.read(4))[0]

    def content(self, file):
        out = bytearray()
        for n in self.blocks(file):
            self.f.seek(self.at(n))
            out += self.f.read(self.block)
        return bytes(out if file["size"] is None else out[:file["size"]])

    def entries(self, folder):
        data = self.content(folder)
        for i in range(0, len(data), ENTRY):
            if not data[i]:
                return
            yield data[i:i + ENTRY]

    def list(self, folder):
        """The files and folders in a folder."""
        found, file, name = [], None, ""
        for e in self.entries(folder):
            if e[0] == 0x85:
                file, name = {"folder": bool(e[4] & FOLDER)}, ""
            elif e[0] == 0xC0 and file:
                length = e[3]
                file.update(chain=not e[1] & 2, valid=struct.unpack_from("<Q", e, 8)[0], first=struct.unpack_from("<I", e, 20)[0], size=struct.unpack_from("<Q", e, 24)[0])
            elif e[0] == 0xC1 and file:
                name += e[2:].decode("utf-16le")
                if len(name) >= length:
                    file["name"] = name[:length]
                    found.append(file)
                    file = None
        return found

    def find(self, path):
        file = self.root
        for part in filter(None, path.split("/")):
            file = next((f for f in self.list(file) if f["name"].upper() == part.upper()), None) if file["folder"] else None
            if not file:
                raise FileNotFoundError(path)
        return file

    def walk(self, folder=None, path=""):
        for f in self.list(folder or self.root):
            yield path + f["name"], f
            if f["folder"]:
                yield from self.walk(f, f"{path}{f['name']}/")

    def marked(self, file):
        """Are all blocks of the file in the card's list of used blocks?"""
        return all(self.used[(n - 2) >> 3] >> ((n - 2) & 7) & 1 for n in self.blocks(file))

    # Writing

    def space(self, blocks):
        """Free blocks in one piece, now used."""
        run = 0
        for n in range(self.count):
            run = 0 if self.used[n >> 3] >> (n & 7) & 1 else run + 1
            if run == blocks:
                for k in range(n - blocks + 1, n + 1):
                    self.used[k >> 3] |= 1 << (k & 7)
                self.f.seek(self.at(self.used_first))
                self.f.write(self.used)
                return n - blocks + 3
        raise OSError("the card is full")

    def add(self, folder, name, size, attributes):
        """A new file or folder without contents. Returns it."""
        first = self.space(-(-size // self.block)) if size else 0
        t = datetime.datetime.now(datetime.timezone.utc)
        stamp = (t.year - 1980) << 25 | t.month << 21 | t.day << 16 | t.hour << 11 | t.minute << 5 | t.second // 2
        parts = [name[i:i + 15].encode("utf-16le").ljust(30, b"\0") for i in range(0, len(name), 15)]
        hashed = 0
        for b in name.upper().encode("utf-16le"):
            hashed = ((hashed << 15 | hashed >> 1) + b) & 0xFFFF
        e = bytearray(struct.pack("<BBHHHIII2B3B7x", 0x85, 1 + len(parts), 0, attributes, 0, stamp, stamp, stamp, 0, 0, 0x80, 0x80, 0x80))
        e += struct.pack("<BBBBHHQIIQ", 0xC0, 3 if size else 1, 0, len(name), hashed, 0, size, 0, first, size)
        for p in parts:
            e += b"\xc1\0" + p
        total = 0
        for i, b in enumerate(e):
            if i not in (2, 3):
                total = ((total << 15 | total >> 1) + b) & 0xFFFF
        struct.pack_into("<H", e, 2, total)
        free = sum(1 for _ in self.entries(folder)) * ENTRY
        if free + len(e) > self.block:
            raise OSError("this folder is full")
        self.f.seek(self.at(folder["first"]) + free)
        self.f.write(e)
        return {"name": name, "folder": bool(attributes & FOLDER), "first": first, "size": size, "chain": False}

    def folder(self, path):
        """The folder with this path, made if it is not there."""
        at = self.root
        for part in filter(None, path.split("/")):
            next_one = next((f for f in self.list(at) if f["name"].upper() == part.upper()), None)
            if not next_one:
                next_one = self.add(at, part, self.block, FOLDER)
                self.f.seek(self.at(next_one["first"]))
                self.f.write(bytes(self.block))
            at = next_one
        return at

    def put(self, source, path):
        if os.path.isdir(source):
            self.folder(path)
            for name in sorted(os.listdir(source)):
                self.put(f"{source}/{name}", f"{path}/{name}")
            return
        folder, name = os.path.split(path.strip("/"))
        with open(source, "rb") as f:
            size = os.path.getsize(source)
            if any(e["name"].upper() == name.upper() for e in self.list(self.folder(folder))):
                raise FileExistsError(path)
            new = self.add(self.folder(folder), name, size, 0x20)
            at = 0
            while at < size:  # a hole stays a hole, so the image needs no more room than the file
                try:
                    at = f.seek(at, os.SEEK_DATA)
                except OSError:
                    break
                end = f.seek(at, os.SEEK_HOLE)
                f.seek(at)
                self.f.seek(self.at(new["first"]) + at)
                while at < end:
                    part = f.read(min(1 << 20, end - at))
                    self.f.write(part)
                    at += len(part)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    image, what, args = sys.argv[1], sys.argv[2], sys.argv[3:]
    if what == "new":
        subprocess.run(["truncate", "-s", args[0], image], check=True)
        subprocess.run(["mkfs.exfat", "-s", "256", image], check=True, stdout=subprocess.DEVNULL)
    elif what == "put":
        card = Card(image, True)
        card.put(args[0], args[1] if len(args) > 1 else ("" if os.path.isdir(args[0]) else os.path.basename(args[0])))
        card.f.close()
    elif what == "ls":
        card = Card(image)
        at = args[0].strip("/") if args else ""
        for path, f in card.walk(card.find(at), at and at + "/"):
            print(f"{'' if card.marked(f) else '? '}{f['size']:>12} {path}{'/' if f['folder'] else ''}")
    elif what == "get":
        card = Card(image)
        with open(args[1], "wb") as out:
            out.write(card.content(card.find(args[0])))
    elif what == "state":
        print("not switched off properly" if Card(image).flags & 2 else "clean")
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
