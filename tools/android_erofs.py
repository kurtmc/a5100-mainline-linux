#!/usr/bin/env python3
"""Make a compressed read-only EROFS image from an ext4 image, without root: android_erofs.py IN.img OUT.erofs [FOLDER [LIST]]

It is about half as large, which matters twice: the copy to the camera and every read from the card. debugfs reads the files, mkfs.erofs gets them as a tar stream with the owners and modes of the image.
FOLDER has files that are added or take the place of the image's files. They belong to root. An empty file whose name ends in ".gone" leaves out the file with the rest of its name. LIST has paths to leave out, if they are there."""
import os, subprocess, sys, tarfile, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from neon_patch_image import debugfs


def listing(image, folder):
    """The entries of one folder: name -> (inode, mode, uid, gid, size)"""
    out = {}
    for line in debugfs(image, [f'ls -p "{folder}"']).splitlines():
        f = line.split("/")
        if len(f) == 8 and f[1].isdigit() and f[5] not in (".", "..", "") and int(f[1]):
            out[f[5]] = int(f[1]), int(f[2], 8), int(f[3]), int(f[4]), int(f[6] or 0)
    return out


def main():
    image, out = sys.argv[1:3]
    extra = sys.argv[3] if len(sys.argv) > 3 else None
    unwanted = {l.strip() for l in open(sys.argv[4]) if l.startswith("/")} if len(sys.argv) > 4 else set()
    with tempfile.TemporaryDirectory(dir=os.path.dirname(os.path.abspath(out))) as t:
        debugfs(image, [f"rdump / {t}"])  # contents and links. The owners are not right without root, so they come from the image.
        # Every file gets the date of Android's own images, 1 January 2009. With 0 Java says that a file does not exist, and Google Play services then rejects its own parts.
        maker = subprocess.Popen(["mkfs.erofs", "--quiet", "--tar=f", "-zlz4hc,12", "-C", "16384", "-Eztailpacking,fragments", "-T1230768000", "--all-time", out + ".new"], stdin=subprocess.PIPE)
        with tarfile.open(fileobj=maker.stdin, mode="w|", format=tarfile.PAX_FORMAT, bufsize=1 << 20) as tar:
            count = {"files": 0, "folders": 0, "links": 0, "bytes": 0}

            def add(folder):
                entries = {n: (*e, t) for n, e in listing(image, folder or "/").items()} if os.path.isdir(t + folder) else {}
                for name in [n for n in entries if n == "lost+found" or f"{folder}/{n}" in unwanted]:
                    del entries[name]
                for name in os.listdir(extra + folder) if extra and os.path.isdir(extra + folder) else ():
                    if f"{folder}/{name}" in unwanted:
                        if any(files for _, _, files in os.walk(f"{extra}{folder}/{name}")) or not os.path.isdir(f"{extra}{folder}/{name}"):
                            sys.exit(f"{folder}/{name} is to be left out, but {extra} has files for it")
                        continue  # an empty folder of an earlier build
                    s = os.stat(f"{extra}{folder}/{name}")
                    if name.endswith(".gone"):
                        del entries[name[:-5]]
                    elif name not in entries or not os.path.isdir(f"{extra}{folder}/{name}"):
                        entries[name] = 0, s.st_mode, 0, 0, s.st_size, extra
                for name, (inode, mode, uid, gid, size, where) in sorted(entries.items()):
                    path = f"{folder}/{name}"
                    i = tarfile.TarInfo(path[1:])
                    i.mode, i.uid, i.gid = mode & 0o7777, uid, gid
                    kind, local = mode & 0o170000, where + path
                    if kind == 0o040000:
                        i.type = tarfile.DIRTYPE
                        tar.addfile(i)
                        count["folders"] += 1
                        add(path)
                    elif kind == 0o120000:
                        i.type, i.linkname = tarfile.SYMTYPE, os.readlink(local)
                        tar.addfile(i)
                        count["links"] += 1
                    elif kind == 0o100000:
                        i.size = os.path.getsize(local)
                        if i.size != size:
                            sys.exit(f"{path}: {i.size} bytes, the image says {size}")
                        with open(local, "rb") as f:
                            tar.addfile(i, f)
                        count["files"] += 1
                        count["bytes"] += size
                    else:
                        sys.exit(f"{path}: mode {mode:o} is not a file, folder or link")

            add("")
        maker.stdin.close()
        if maker.wait():
            sys.exit("mkfs.erofs failed")
    os.replace(out + ".new", out)  # never into the old file: it can be a link to one that others use too
    print(f"{count['files']} files, {count['folders']} folders, {count['links']} links, {count['bytes'] >> 20} MB became {os.path.getsize(out) >> 20} MB")


if __name__ == "__main__":
    main()
