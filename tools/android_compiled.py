#!/usr/bin/env python3
"""Put apps that Android compiled into the files for the system image, so that no camera has to compile them: android_compiled.py CACHE [LEAVE_OUT...]

CACHE is a copy of /data/dalvik-cache/arm of an emulated machine, after "cmd package compile -m speed -f PACKAGE" there. The result is only good for the same system image: Android compares checksums and else ignores it."""
import os, shutil, sys
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "android", "compiled")
shutil.rmtree(OUT, ignore_errors=True)
count = size = 0
for name in sorted(os.listdir(sys.argv[1])):
    if not name.startswith("system@") or not name.endswith("@classes.dex") or any(x in name for x in sys.argv[2:]):
        continue
    *folder, apk, _ = name.split("@")
    to = os.path.join(OUT, *folder, "oat", "arm")
    os.makedirs(to, exist_ok=True)
    for end, new in ((".dex", ".odex"), (".vdex", ".vdex")):
        shutil.copyfile(os.path.join(sys.argv[1], name[:-4] + end), os.path.join(to, apk.removesuffix(".apk") + new))
        size += os.path.getsize(os.path.join(to, apk.removesuffix(".apk") + new))
    count += 1
print(f"{count} apps, {size >> 20} MB")
