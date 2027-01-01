#!/usr/bin/env python3
"""Checks the DNG files of mainline/initramfs/dng.h on a PC: tools/dng_test.c packs raw pictures as the camera's hardware does and gets them back, then every raw reader that is installed opens a colour chart with known colours.
LibRaw (dcraw_emu) develops it with the file's own white balance, matrix, black and curve. exiv2 reads the details. ImageMagick, if it can read DNG, and this program's own look at the two JPEG pictures in the file.
At the end the camera program itself (deliver in serve.c) makes the files of a photo out of a file that takes the place of the camera's memory."""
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


RAW_AT, PICTURE, WIDTH, HEIGHT = 0x97800000, 0xa9800000, 6000, 4000
SERVE = '''
#include "registers.h"
#undef MEM
#define MEM "%s/memory"
#define main serve_main
#include "serve.c"
#undef main
int main(int argc, char **argv)
{
	struct exif e;
	struct live_wish w = { .raw = atoi(argv[1]), .lines = atoi(argv[2]), .quality = 85 };
	static struct live_shared nobody;	/* looks at Auto Review */

	exif_make(&e, 1798500000, &(struct facts){ .us = 20000, .iso = 400 });
	photo_used.white = (struct white){ 742, 345 };	/* the matrix makes these out of daylight, D65 */
	photo_used.beyond = atoi(argv[3]);
	w.half = atoi(argv[4]);
	shared = &nobody;
	queue.ring = atoi(argv[5]);
	picture_at = spot_at[queue.ring];
	return deliver(7, &e, &w, &(struct place){ .turn = 1, .at = spot_at[1] });	/* the first photo of a row again, or with "ring" the second of six */
}
'''


def deliver(t, say, want):
    """The three kinds of a photo."""
    big = {"ACROSS": 8, "LINES": 4024, "WIDE": 6000, "HIGH": 4000, "STRIDE": 3024}
    subprocess.run(["gcc", "-O2", "-w", *(f"-DRAW_{k}={v}" for k, v in big.items()), "-o", f"{t}/big", f"{PROJECT}/tools/dng_test.c"], check=True)
    subprocess.run([f"{t}/big", f"{t}/big.dng", f"{t}/big.raw"], check=True, stdout=subprocess.DEVNULL)
    def memory(raw, picture):  # empty except for these two pictures
        with open(f"{t}/memory", "wb") as f:
            f.seek(raw)
            f.write(open(f"{t}/big.raw", "rb").read())
            f.seek(picture)
            f.write(np.tile(np.array([128, 90, 128, 200], np.uint8), WIDTH * HEIGHT // 2).tobytes())
    os.makedirs(f"{t}/folder/raw")
    source = open(f"{PROJECT}/mainline/initramfs/serve.c").read()
    open(f"{t}/serve.c", "w").write(source.replace('"/dev/a5100"', f'"{t}/folder"'))
    open(f"{t}/deliver.c", "w").write(SERVE % t)
    command = next(line for line in open(f"{PROJECT}/tools/build_helpers.sh") if "clang --target" in line).replace('"$p/mainline/initramfs/$n.c" -o "$p/build/$n"', f'-iquote {t} -iquote "$p/mainline/initramfs" -I "$p/mainline/initramfs" {t}/deliver.c -o {t}/deliver')
    subprocess.run(["bash", "-c", f"p={PROJECT}; k=$p/vendor/mainline/linux-7.4; o=-O2; {command}"], check=True)
    for raw, lines, beyond, half, ring, jpeg in ((0, 0, 0, 0, 0, (6000, 4000)), (1, 0, 0, 0, 0, (3000, 2000)), (2, 3376, 384, 2, 0, (4240, 2384)), (0, 0, 0, 0, 1, (6000, 4000)), (1, 0, 0, 0, 1, (3000, 2000)), (2, 3376, 384, 2, 1, (4240, 2384))):
        memory(*((RAW_AT + 0xc00000, 0x9c000000) if ring else (RAW_AT, PICTURE)))
        open(f"{t}/folder/raw/1.dng", "w").write("of an older photo")
        r = subprocess.run(["qemu-arm-static", f"{t}/deliver", *map(str, (raw, lines, beyond, half, ring))], capture_output=True, text=True)
        found = sorted(os.listdir(f"{t}/folder") + os.listdir(f"{t}/folder/raw"))
        got = Image.open(f"{t}/folder/photo-1.jpg").size if "photo-1.jpg" in found else None
        good = r.returncode == 0 and got == jpeg and found == (["1.dng"] if raw else []) + ["photo-1.jpg", "raw"]
        if good and raw:
            text = subprocess.run(["exiv2", "-q", "-PEkv", f"{t}/folder/raw/1.dng"], capture_output=True, text=True).stdout
            has = dict(line.split(None, 1) for line in text.splitlines() if " " in line)
            found.append(tuple(int(has[f"Exif.SubImage2.Image{k}"]) for k in ("Width", "Length")) + tuple(int(has[f"Exif.Image.Image{k}"]) for k in ("Width", "Length")) + (has["Exif.Image.BaselineExposure"].strip(),))
            subprocess.run(["dcraw_emu", "-w", "-o", "1", "-4", "-q", "0", "-c", "0", f"{t}/folder/raw/1.dng"], check=True, stdout=subprocess.DEVNULL)
            shown = fields(ppm(f"{t}/folder/raw/1.dng.ppm")) / 65535 / .9
            brighter = np.median(shown[2:6] / want[2:6])
            off = np.abs(shown / brighter - want)[want.max(1) * brighter < 1].max()
            os.remove(f"{t}/folder/raw/1.dng.ppm")
            found.append(f"largest error {off:.4f}, {brighter:.2f} times as bright")
            good = found[-2] == jpeg + (240, (lines or 4000) // 25 + 7 & ~7, f"{beyond}/384") and off < .02
        say(good, f"serve.c with raw {raw}, lines {lines}, half {half}, ring {ring}: photo-1.jpg {got}, {found}" + ("" if good else f"\n{r.stdout}{r.stderr}"))
        if got:
            os.remove(f"{t}/folder/photo-1.jpg")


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
        if all(map(shutil.which, ("qemu-arm-static", "dcraw_emu", "exiv2"))):
            deliver(t, say, want)
    return not good


if __name__ == "__main__":
    sys.exit(main())
