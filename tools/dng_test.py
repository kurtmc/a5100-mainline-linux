#!/usr/bin/env python3
"""Checks the DNG files of mainline/initramfs/dng.h on a PC: tools/dng_test.c packs raw pictures as the camera's hardware does and gets them back, then every raw reader that is installed opens a colour chart with known colours.
LibRaw (dcraw_emu) develops it with the file's own white balance, matrix, black and curve. exiv2 reads the details. ImageMagick, if it can read DNG, and this program's own look at the two JPEG pictures in the file."""
import io, os, shutil, subprocess, sys, tempfile
import numpy as np
from PIL import Image
PROJECT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FACTS = {"Exif.Image.Model": "ILCE-5100", "Exif.Photo.ExposureTime": "1/50 s", "Exif.Photo.FNumber": "F5.6", "Exif.Photo.ISOSpeedRatings": "400", "Exif.Photo.FocalLength": "35.0 mm", "Exif.SubImage1.BlackLevel": "512", "Exif.SubImage1.WhiteLevel": "16352",
         "Exif.SubImage1.DefaultCropSize": "2232 1000", "Exif.Image.AsShotNeutral": "256/742 1/1 256/345", "Exif.Image.Orientation": "top, left"}


def ppm(name):
    data = open(name, "rb").read()
    kind, width, height, most, rest = data.split(maxsplit=4)
    size = int(width) * int(height) * 6
    return np.frombuffer(data[-size:], ">u2").reshape(int(height), int(width), 3).astype(float)


def fields(picture):
    """The middle of each of the 8 x 6 fields."""
    h, w = picture.shape[0] / 6, picture.shape[1] / 8
    return np.array([[np.median(picture[int((y + .3) * h):int((y + .7) * h), int((x + .3) * w):int((x + .7) * w)], (0, 1)) for x in range(8)] for y in range(6)]).reshape(48, 3)


def main():
    good = True

    def say(ok, what):
        nonlocal good
        good &= bool(ok)
        print("good" if ok else "BAD ", what)

    with tempfile.TemporaryDirectory(prefix="dng") as t:
        subprocess.run(["gcc", "-O2", "-Wall", "-Wno-unused-function", "-o", f"{t}/test", f"{PROJECT}/tools/dng_test.c"], check=True)
        r = subprocess.run([f"{t}/test"], capture_output=True, text=True)
        print(r.stdout.strip())
        say(r.returncode == 0, "raw pictures come back as they were packed")
        root = f"{PROJECT}/vendor/alpine/sysroot"
        if shutil.which("qemu-arm-static") and os.path.exists(root):  # the same with the camera's processor
            here = subprocess.run(["clang", "-print-resource-dir"], capture_output=True, text=True, check=True).stdout.strip()
            subprocess.run(["clang", "--target=armv7-alpine-linux-musleabihf", f"--sysroot={root}", "-resource-dir", f"{root}/usr/lib/llvm23/lib/clang/23", "-isystem", f"{here}/include", "-fuse-ld=lld", "-static", "-O2", "-marm", "-mcpu=cortex-a5",
                            "-rtlib=compiler-rt", "-unwindlib=none", "-Wno-unused-function", "-o", f"{t}/arm", f"{PROJECT}/tools/dng_test.c"], check=True)
            say(subprocess.run(["qemu-arm-static", "-cpu", "cortex-a15", f"{t}/arm"], stdout=subprocess.DEVNULL).returncode == 0, "the same on ARM")
        r = subprocess.run([f"{t}/test", f"{t}/chart.dng"], capture_output=True, text=True, check=True)
        want = np.array([line.split() for line in r.stdout.splitlines()], float) / 1000
        if shutil.which("dcraw_emu"):
            subprocess.run(["dcraw_emu", "-w", "-o", "1", "-4", "-q", "0", "-c", "0", f"{t}/chart.dng"], check=True, stdout=subprocess.DEVNULL)
            got = fields(ppm(f"{t}/chart.dng.ppm")) / 65535 / .9
            off = np.abs(got - want).max(1)
            say(off.max() < .02, f"LibRaw: the largest error of 48 colours is {off.max():.4f} of white, in field {off.argmax()}: {got[off.argmax()].round(3)} for {want[off.argmax()]}")
        if shutil.which("exiv2"):
            text = subprocess.run(["exiv2", "-q", "-pa", f"{t}/chart.dng"], capture_output=True, text=True).stdout
            has = {line.split()[0]: line.split(None, 3)[3].strip() for line in text.splitlines() if len(line.split(None, 3)) == 4}
            wrong = {k: has.get(k) for k, v in FACTS.items() if has.get(k) != v}
            say(not wrong, f"exiv2: {len(has)} details" + (f", wrong: {wrong}" if wrong else ""))
        if shutil.which("magick") and "DNG" in subprocess.run(["magick", "-list", "format"], capture_output=True, text=True).stdout:
            r = subprocess.run(["magick", f"dng:{t}/chart.dng", "-depth", "16", f"{t}/magick.ppm"], capture_output=True, text=True)
            if r.returncode:
                print("     ImageMagick has no reader for DNG here:", r.stderr.strip().splitlines()[0][:150] if r.stderr else "")
            else:
                m = fields(ppm(f"{t}/magick.ppm"))
                order = np.argsort(want[:8, 1])
                say((np.diff(m[order, 1]) > 0).all() and np.ptp(m[:8], axis=1).max() < .04 * 65535, "ImageMagick: the grey fields are grey and in order")
        data = open(f"{t}/chart.dng", "rb").read()
        sizes = []
        for name in ("Image", "SubImage2"):
            at, size = (int(has[f"Exif.{name}.{k}"]) for k in ("StripOffsets", "StripByteCounts"))
            try:
                sizes.append(Image.open(io.BytesIO(data[at:at + size])).convert("RGB").size)
            except OSError as e:
                sizes.append(str(e)[:60])
        say(sizes == [(240, 160), (960, 640)], f"JPEG pictures in the file: {sizes}")
    return not good


if __name__ == "__main__":
    sys.exit(main())
