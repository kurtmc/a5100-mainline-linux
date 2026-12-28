#!/usr/bin/env python3
"""Make a compressed read-only EROFS image from an ext4 image, without root: android_erofs.py IN.img OUT.erofs [PREFIX]

It is about half as large, which matters twice: the copy to the camera and every read from the card. debugfs reads the files, mkfs.erofs gets them as a tar stream with the owners and modes of the image.
With PREFIX the files below that folder of the image are left out."""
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
    skip = sys.argv[3] if len(sys.argv) > 3 else None
    with tempfile.TemporaryDirectory(dir=os.path.dirname(os.path.abspath(out))) as t:
        debugfs(image, [f"rdump / {t}"])  # contents and links. The owners are not right without root, so they come from the image.
        maker = subprocess.Popen(["mkfs.erofs", "--quiet", "--tar=f", "-zlz4hc,12", "-C", "16384", "-Eztailpacking,fragments", "-T0", "--all-time", out], stdin=subprocess.PIPE)
        with tarfile.open(fileobj=maker.stdin, mode="w|", format=tarfile.PAX_FORMAT, bufsize=1 << 20) as tar:
            count = {"files": 0, "folders": 0, "links": 0, "bytes": 0}

            def add(folder):
                for name, (inode, mode, uid, gid, size) in sorted(listing(image, folder or "/").items()):
                    path = f"{folder}/{name}"
                    if path == skip or path == "/lost+found":
                        continue
                    i = tarfile.TarInfo(path[1:])
                    i.mode, i.uid, i.gid = mode & 0o7777, uid, gid
                    kind, local = mode & 0o170000, t + path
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
    print(f"{count['files']} files, {count['folders']} folders, {count['links']} links, {count['bytes'] >> 20} MB became {os.path.getsize(out) >> 20} MB")


if __name__ == "__main__":
    main()
