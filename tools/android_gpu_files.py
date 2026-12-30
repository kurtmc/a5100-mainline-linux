#!/usr/bin/env python3
"""What Android needs to draw with the graphics chip, as one small image for the card: android_gpu_files.py LIBRARIES OUT.erofs [PROFILE...]

LIBRARIES is a folder with libEGL_mesa.so, libGLESv1_CM_mesa.so, libGLESv2_mesa.so and libgallium_dri.so (mainline/mesa/README.md). mainline/android/boot.sh lays the files over those of the
system and vendor images when the driver of the chip is there. libhwui.so and surfaceflinger are the ones of LineageOS, translated to code without NEON but without the functions of
mainline/android/hwui_cpu.cc and renderengine_cpu.cc, which draw with the processor, and with those of hwui_matrix.cc and hwui_tree.cc. hwui_pixels.cc is for pictures that apps still draw with the processor. libjpeg.so is only newer than in the system image: the profile of a run with the chip found more NEON in it."""
import collections, os, shutil, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_fixes, android_hooks, neon_translate, neon_patch_image as image

SYSTEM = ("/system/lib/libhwui.so", "/system/bin/surfaceflinger", "/system/lib/libjpeg.so")
SKIA = {SYSTEM[0]: ["hwui_matrix.cc", "hwui_pixels.cc", "hwui_tree.cc", "hwui_ripple.cc", "hwui_queue.cc"], SYSTEM[1]: ["hwui_matrix.cc"]}  # both have a copy of Skia


def main():
    libraries, out, profiles = sys.argv[1], sys.argv[2], sys.argv[3:]
    p = neon_translate.PROJECT
    seeds = collections.defaultdict(set)
    for f in (line.split() for q in profiles for line in open(q)):
        if len(f) == 6: seeds[f[5]].add((int(f[2], 16), int(f[3] == "t")))
    os.makedirs(image.CACHE, exist_ok=True)
    image.OTHERS = image.shared(f"{p}/vendor/android/img/system.img")
    with tempfile.TemporaryDirectory(prefix="gpu", dir=os.path.dirname(os.path.abspath(out))) as folder:
        for path in SYSTEM:
            to = f"{folder}/tree{path}"
            os.makedirs(os.path.dirname(to), exist_ok=True)
            image.debugfs(f"{p}/vendor/android/img/system.img", [f"dump {path} {to}"])
            data = open(to, "rb").read()
            if path in android_fixes.FIXES: data = android_fixes.FIXES[path](data)
            if path in SKIA: data = android_hooks.hooked(data, *(f"{p}/mainline/android/{x}" for x in SKIA[path]))
            open(to, "wb").write(data)
            _, target, note = image.work((path, to, f"{folder}/new", sorted(seeds.get(path, ()))))
            if not target: sys.exit(f"{path}: {note}")
            shutil.move(target, to)
            print(path, note)
        for name in os.listdir(libraries):
            to = f"{folder}/tree/vendor/lib/" + ("" if name == "libgallium_dri.so" else "egl/") + name
            os.makedirs(os.path.dirname(to), exist_ok=True)
            shutil.copyfile(f"{libraries}/{name}", to)
        for path in ("lib/hw/gralloc.default.so", "lib/hw/hwcomposer.waydroid.so", "bin/hw/a5100-camera"):  # newer than on the card, perhaps
            to = f"{folder}/tree/vendor/{path}"
            os.makedirs(os.path.dirname(to), exist_ok=True)
            shutil.copyfile(f"{p}/build/android/vendor-files/{path}", to)
        for d, _, files in os.walk(f"{folder}/tree"):
            for name in files: os.chmod(os.path.join(d, name), 0o755)
        subprocess.run(["mkfs.erofs", "--quiet", "--all-root", "-zlz4hc,12", "-C", "16384", "-Eztailpacking", "-T0", f"{out}.new", f"{folder}/tree"], check=True)
    os.replace(f"{out}.new", out)
    print(out, os.path.getsize(out), "bytes")


if __name__ == "__main__":
    main()
