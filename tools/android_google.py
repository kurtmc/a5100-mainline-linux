#!/usr/bin/env python3
"""Google's part of Android as one more image for the memory card: android_google.py PHOTOS.apk OUT.erofs

mainline/android/boot.sh lays it over the system image, which stays as it is. So a camera has Google Photos while google.erofs is on its card, and does not have it without.
mainline/android/google-files.txt says which files of the GAPPS image (vendor/android/gapps/system.img) go into it. Nothing in it answers for the user: Google Photos asks for its permissions itself.
Google's files stay as they are, to the last byte: after the image is made, each one is read back and compared with where it came from. The programs in them use NEON, so the camera's kernel has to imitate it (mainline/neon).
The compiled Java code beside them is made here, as for all other apps (android_dex.py). Without it Android compiles each of these apps at the first start, before the home screen comes.
Of Play services and the Play Store only the functions that run often are compiled (mainline/android/profile/GmsCore.prof and Phonesky.prof). The rest of them is only checked."""
import concurrent.futures, filecmp, hashlib, os, shutil, subprocess, sys, tarfile, tempfile, zipfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_dex as dex
from neon_patch_image import debugfs

A = dex.P + "/mainline/android"
IMAGE = dex.P + "/vendor/android/gapps/system.img"
COMPILED = dex.B + "/google-compiled"
PHOTOS = "/system/product/app/Photos"
GOOGLE = "3d7a1223019aa39d9ea0e3436ab7c0896bfb4fb679f4de5fe7c23f326c8f994a"  # who signed Google Photos
HTTP, WINDOW = "/system/framework/org.apache.http.legacy.jar", ["/system/system_ext/framework/androidx.window.%s.jar" % x for x in ("extensions", "sidecar")]
APPS = {  # the libraries that each app's manifest asks for, in Android's order. Android rejects the compiled code if they are other ones
    "/system/product/priv-app/GmsCore/GmsCore.apk": [HTTP, "/system/framework/com.android.media.remotedisplay.jar", "/system/framework/com.android.location.provider.jar", *WINDOW],
    "/system/product/priv-app/GmsCore/m/independent/AndroidPlatformServices.apk": WINDOW,
    "/system/product/priv-app/Phonesky/Phonesky.apk": [HTTP, *WINDOW],
    "/system/system_ext/priv-app/GoogleServicesFramework/GoogleServicesFramework.apk": [HTTP],
    PHOTOS + "/Photos.apk": [HTTP, *WINDOW]}


def tree(top):
    """The files below a folder: their place in the image and here"""
    return {f"{d[len(top):]}/{n}": f"{d}/{n}" for d, _, names in os.walk(top) for n in names}


def collect(photos):
    """Puts all files as they come from Google into dex.GOOGLE"""
    tools = max((d for d in os.scandir(os.path.expanduser("~/Android/Sdk/build-tools"))), key=lambda d: [int(x) for x in d.name.split(".")]).path
    said = subprocess.run([tools + "/apksigner", "verify", "--print-certs", photos], capture_output=True, text=True)
    if said.returncode or GOOGLE not in said.stdout:
        sys.exit(f"{photos} is not signed by the owner of Google Photos\n{said.stdout[-500:]}{said.stderr[-500:]}")
    os.makedirs(dex.GOOGLE, exist_ok=True)
    for x in os.scandir(dex.GOOGLE):
        shutil.rmtree(x.path)
    wanted = [l.strip() for l in open(A + "/google-files.txt") if l.startswith("/")]
    for w in wanted:
        os.makedirs(dex.GOOGLE + os.path.dirname(w), exist_ok=True)
    debugfs(IMAGE, [f'rdump "{w}" "{dex.GOOGLE}{os.path.dirname(w)}"' for w in wanted])
    if missing := [w for w in wanted if not os.path.exists(dex.GOOGLE + w)]:
        sys.exit(f"not in the GAPPS image: {missing}")
    for d, _, _ in [x for x in os.walk(dex.GOOGLE) if x[0].endswith("/oat")]:  # belongs to the boot image of the GAPPS image
        shutil.rmtree(d)
    # The libraries of an app on the system image have to lie beside it: Android unpacks only those of apps that somebody installed.
    os.makedirs(f"{dex.GOOGLE}{PHOTOS}/lib/arm")
    shutil.copyfile(photos, f"{dex.GOOGLE}{PHOTOS}/Photos.apk")
    with zipfile.ZipFile(photos) as z:
        for n in z.namelist():
            if n.startswith("lib/armeabi-v7a/"):
                with open(f"{dex.GOOGLE}{PHOTOS}/lib/arm/{os.path.basename(n)}", "wb") as f:
                    f.write(z.read(n))


def compiled():
    tool = dex.compiler()
    paths, image = dex.boot(tool)
    if not filecmp.cmp(image + "/boot.oat", dex.OUT + "/system/framework/arm/boot.oat", shallow=False):
        sys.exit("run android_dex.py first: this boot image is not the one of the system image")
    jobs = [(place, f"{os.path.dirname(place)}/oat/arm/{os.path.basename(place)[:-4]}", "PCL[]{" + "#".join(f"PCL[{l}]" for l in libs) + "}", "verify") for place, libs in APPS.items()]
    with concurrent.futures.ThreadPoolExecutor(max(1, dex.JOBS // 2)) as pool:
        for place, size in pool.map(lambda j: dex.app(j, tool, paths, os.path.basename(image), COMPILED), jobs):
            print(place, size >> 10, "KB", flush=True)


def main():
    photos, out = sys.argv[1:3]
    collect(photos)
    compiled()
    files = {**tree(dex.GOOGLE), **tree(COMPILED)}
    with tempfile.TemporaryDirectory(dir=os.path.dirname(os.path.abspath(out))) as t:
        maker = subprocess.Popen(["mkfs.erofs", "--quiet", "--tar=f", "-zlz4hc,12", "-C", "16384", "-Eztailpacking,fragments", "-T1230768000", "--all-time", out + ".new"], stdin=subprocess.PIPE)
        with tarfile.open(fileobj=maker.stdin, mode="w|", format=tarfile.PAX_FORMAT, bufsize=1 << 20) as tar:
            made = set()
            for place in sorted(files):
                parts = place.split("/")[1:]
                for d in ("/".join(parts[:i]) for i in range(1, len(parts))):
                    if d not in made:
                        made.add(d)
                        entry = tarfile.TarInfo(d)
                        entry.type, entry.mode = tarfile.DIRTYPE, 0o755
                        tar.addfile(entry)
                entry = tarfile.TarInfo(place[1:])
                entry.mode, entry.size = 0o644, os.path.getsize(files[place])
                with open(files[place], "rb") as f:
                    tar.addfile(entry, f)
        maker.stdin.close()
        if maker.wait():
            sys.exit("mkfs.erofs failed")
        subprocess.run(["fsck.erofs", f"--extract={t}/back", "--no-preserve", out + ".new"], check=True, stdout=subprocess.DEVNULL)
        back, digest = tree(t + "/back"), lambda f: hashlib.file_digest(open(f, "rb"), "sha256").digest()
        if back.keys() != files.keys() or any(digest(back[p]) != digest(files[p]) for p in files):
            sys.exit("the image does not have the files that went into it")
        os.replace(out + ".new", out)
        print(f"{len(files)} files, all read back the same, {sum(map(os.path.getsize, files.values())) >> 20} MB became {os.path.getsize(out) >> 20} MB")


if __name__ == "__main__":
    main()
