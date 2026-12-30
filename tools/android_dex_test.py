#!/usr/bin/env python3
"""Does the Java code that android_dex.py made calculate the same as before, and does Android take it? android_dex_test.py

Runs Android's Java machine on this computer (dalvikvm32 under qemu-arm-static), with the image's own compiled libraries and with ours: tools/java/Check.java has to print the same. It does so with zygote's libcompiler_rt.so too (mainline/android/native_names.c). Then it loads every class of the a5100 app and says
whether the app's code and its ready classes were taken."""
import glob, os, re, shutil, socket, subprocess, sys, tempfile, threading
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_dex as dex, android_oat

SDK = os.path.expanduser("~/Android/Sdk/build-tools/35.0.1")
OURS, THEIRS = "/compiled/system/framework/boot.art", "/system/framework/boot.art:/system/framework/boot-framework.art"
APP = "/system/app/A5100Camera"


def build(work):
    subprocess.run(["javac", "-nowarn", "-Xlint:none", "-source", "8", "-target", "8", "-d", work + "/classes", *glob.glob(dex.P + "/tools/java/*.java")], check=True, stderr=subprocess.DEVNULL)
    subprocess.run([SDK + "/d8", "--release", "--min-api", "33", "--output", work + "/check.jar", *glob.glob(work + "/classes/*.class")], check=True)


def java(work, image, words, options=(), more=()):
    """What a Java program prints, and what Android's log says"""
    log, s = [], socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    os.makedirs(work + "/socket", exist_ok=True)
    if os.path.exists(work + "/socket/logdw"):
        os.remove(work + "/socket/logdw")
    s.bind(work + "/socket/logdw")
    s.settimeout(1)
    done = threading.Event()

    def listen():
        while True:
            try:
                log.append(s.recv(8192)[12:].replace(b"\0", b" ").decode(errors="replace"))
            except TimeoutError:
                if done.is_set():
                    return

    t = threading.Thread(target=listen)
    t.start()
    jars = ":".join(dex.libraries())
    with open(work + "/out", "w+") as f:
        code = dex.inside(dex.ART + "/bin/dalvikvm32", ["-Ximage:" + image, "-Xbootclasspath:" + jars, "-Xbootclasspath-locations:" + jars, *options, "-cp", "/x/check.jar", *words], work, f, more)
        f.seek(0)
        text = f.read()
    done.set()
    t.join()
    s.close()
    return code, text, "\n".join(log)


def main():
    bad = 0
    with tempfile.TemporaryDirectory(dir=dex.B) as work:
        build(work)
        results = [java(work, image, ["Check"]) for image in (THEIRS, OURS)]
        for (code, text, log), who in zip(results, ("Android's", "ours")):
            taken = "attempting to fall back" not in log.lower()
            print(f"{who}: ended with {code}, {len(text.splitlines())} parts, libraries {'taken' if taken else 'REJECTED: ' + ' '.join(re.findall('Error was: (.*)', log))[:500]}")
            bad += code != 0 or not taken or len(text.splitlines()) < 9
        same = results[0][1] == results[1][1]
        print("the results are the same" if same else f"DIFFERENT RESULTS\n{results[0][1]}\n{results[1][1]}")
        bad += not same

        with open(dex.P + "/mainline/android/native_names.c") as f:
            nowhere = re.findall(r'X\((\w+), "([^"]+)", .*"(Java_\w+)", "__', f.read())
        exist = {n for top, _, files in os.walk(dex.TREE) for x in files if x.endswith(".so") and os.path.exists(f"{top}/{x}") for n in [re.search(rb"|".join(k.encode() for *_, k in nowhere), open(f"{top}/{x}", "rb").read())] if n}
        ours = ["--overlay-src", dex.TREE + "/system/lib", "--overlay-src", dex.OUT + "/system/lib", "--ro-overlay", "/system/lib"]
        results = [java(work, OURS, ["Natives", "/data", *[f"{c.replace('/', '.')}.{n}" for n, c, _ in nowhere]], more=x) for x in ((), ours)]
        same = results[0][:2] == results[1][:2] and "watch true" in results[0][1] and results[0][1].count("UnsatisfiedLinkError: No implementation found") >= 16 and "native methods not registered" not in results[1][2]
        print(f"zygote's native methods: files and {len(nowhere)} errors {'are the same' if same else 'DIFFER: ' + results[0][1] + results[1][1] + results[1][2][-900:]}{', but SOME EXIST: ' + str(exist) if exist else ''}")
        bad += not same or bool(exist)

        app = work + "/A5100Camera"
        shutil.copytree(dex.OUT + APP, app)
        shutil.copy(dex.outside(f"{APP}/A5100Camera.apk"), app)
        names = [n[1:-1].replace("/", ".") for d in android_oat.dex_files(app + "/A5100Camera.apk") for n in android_oat.classes(d)]
        with open(work + "/names", "w") as f:
            f.write("\n".join(names))
        code, text, log = java(work, OURS, ["Load", "/x/A5100Camera/A5100Camera.apk", "/x/names"], ["-verbose:image,class,oat"])
        linked = len(re.findall(r"Loaded class L\S*a5100", log))
        code_taken, image_taken = "A5100Camera.odex is kOatUpToDate with filter speed" in log, "Adding image space took" in log
        print(f"a5100 app: {text.strip()}; code {'taken' if code_taken else 'REJECTED'}, ready classes {'taken' if image_taken else 'REJECTED'}, {linked} of {len(names)} classes put together at the start")
        bad += f"loaded {len(names)} failed 0" not in text or not code_taken or not image_taken or linked > len(names) // 10
    print("GOOD" if not bad else "BAD")
    sys.exit(bool(bad))


if __name__ == "__main__":
    main()
