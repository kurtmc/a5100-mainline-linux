#!/usr/bin/env python3
"""Compile the camera app as Android does it, so that the camera has not to: android_own_app.py MACHINE

MACHINE is a running emulated machine (android_card.sh try) with the files that build_android_files.sh made last. The result goes to build/android/compiled, and the next run of build_android_files.sh
puts it into the system image. Again after every change of the app: Android ignores compiled code of another version."""
import base64, hashlib, os, re, struct, subprocess, sys, zipfile

P = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
B = P + "/build/android"
OAT = B + "/compiled/system/app/A5100Camera/oat/arm"
APK = "/system/app/A5100Camera/A5100Camera.apk"
CACHE = "/data/dalvik-cache/arm/system@app@A5100Camera@A5100Camera.apk@classes."


def inside(command):
    return subprocess.run([sys.executable, P + "/tools/android_shell.py", sys.argv[1], "in", command], capture_output=True, text=True, timeout=90).stdout


def copy(path):
    """The console gives lines of at most 4096 characters, so it comes as many of them. The checksum tells whether one was lost."""
    want, data, size = re.search(r"[0-9a-f]{32}", inside("md5sum " + path))[0], b"", 96000
    while len(data) % size == 0:
        lines = [x for x in inside(f"dd if={path} bs={size} skip={len(data) // size} count=1 2>/dev/null | base64 -w 3200; echo").splitlines() if re.fullmatch(r"[A-Za-z0-9+/]{4,}=*", x)]
        if not lines:
            break
        data += base64.b64decode("".join(lines))
    if hashlib.md5(data).hexdigest() != want:
        sys.exit("bad copy of " + path)
    return data


if "package:" + APK not in inside("pm path local.a5100.camera"):
    sys.exit("the app there does not come from the system image: pm uninstall local.a5100.camera")
apk = hashlib.md5(open(f"{B}/system-files{APK}", "rb").read()).hexdigest()
code = zipfile.ZipFile(f"{B}/system-files{APK}").getinfo("classes.dex").CRC
if apk not in inside("md5sum " + APK):
    sys.exit("the machine has another version of the app than build/android/system-files")
inside(f"rm -f {CACHE}*")  # with a result from before, Android compiles the code of the old app out of the system image again
print(inside("cmd package compile -m speed -f local.a5100.camera; sync").strip().splitlines()[-1])
files = {end: copy(CACHE + there) for end, there in (("odex", "dex"), ("vdex", "vdex"))}
if struct.pack("<I", code) not in files["vdex"]:
    sys.exit("Android compiled another version of the app")
os.makedirs(OAT, exist_ok=True)
for end, data in files.items():
    with open(f"{OAT}/A5100Camera.{end}", "wb") as f:
        f.write(data)
    print(end, len(data))
with open(B + "/compiled-from", "w") as f:
    f.write(apk + "  -\n")
