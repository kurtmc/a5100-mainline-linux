#!/usr/bin/env python3
"""Compile Android's Java code for the camera on this computer: android_dex.py [-n] [NAME...]

Waydroid's image has compiled code for a few apps only. Settings, Files, Google's and all others are read by an interpreter there, and 19 of the 31 libraries that every app uses too.
This runs the image's own compiler (dex2oat32) under qemu-arm-static, with a small change (without_neon() below) because this processor has no NEON. It needs vendor/android/tree2, bubblewrap and qemu-arm-static.
- The libraries of all apps become one boot image. Zygote maps it, with its classes ready to use, and each app gets it from zygote.
- Each app and each part of the system server becomes an .odex (its code), a .vdex (which checks are done), and for some an .art (its classes, linked).
mainline/android/profile/PACKAGE.prof says what is used, android_profile.py records it. Then only that is compiled, and without a profile as much as Waydroid had compiled. The camera has 657 MB of memory: with everything
compiled a start read 26 % more from the card, because the additional code threw other files out of the memory.
The result goes to build/android/compiled, and build_android_files.sh puts it into the image and calls this script. What did not change comes from build/android/dex, so only the first run takes long (about 10 minutes).
NAME: only these, for a try (boot, services.jar, Settings.apk ...). All others must fit to the boot image, or Android ignores them. -n: say what is to be done."""
import concurrent.futures, glob, hashlib, os, re, shutil, subprocess, sys, tempfile, zipfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_oat

P = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
B = P + "/build/android"
TREE = os.path.realpath(P + "/vendor/android/tree2")
OWN = B + "/system-files"
GOOGLE = B + "/google-files"  # tools/android_google.py
PROFILES = P + "/mainline/android/profile"
KEEP = B + "/dex"
OUT = os.environ.get("OUT", B + "/compiled")
FILTER = os.environ.get("FILTER")  # for a try, instead of what app() chooses: "speed" compiles everything, 390 MB instead of 100. "verify" compiles nothing, for android_profile.py: only the interpreter counts what is used
ART = "/apex/com.android.art"
FRAMEWORK, WAS = "/system/framework/framework.jar", "/was.jar"  # android_java.py puts functions into the first one. Then the second is Android's own file, in inside()
READY = "Settings.apk", "DocumentsUI.apk", "Gallery2.apk", "A5100Camera.apk", "services.jar"  # these get an .art: it makes a start shorter and takes a few MB of memory in the process, so not for what always runs behind them
JOBS = int(os.environ.get("JOBS", 6))


def digest(*parts):
    h = hashlib.sha256()
    for p in parts:
        h.update(p if isinstance(p, bytes) else repr(p).encode())
        h.update(b"\0")
    return h.hexdigest()


def owner(path):
    """Whose file of the image it is: the name of that folder in inside(), and its place on this computer"""
    return next((x for x in (("/own", OWN), ("/google", GOOGLE)) if os.path.exists(x[1] + path)), ("", TREE))


def outside(path):
    """Where a file of the image is on this computer."""
    path = "/system" + path if path.startswith("/apex/") else path
    return owner(path)[1] + path


sums = {}


def file_sum(path):
    if path not in sums:
        with open(outside(path), "rb") as f:
            sums[path] = hashlib.file_digest(f, "sha256").hexdigest()
    return sums[path]


def without_neon(data, report=print):
    """libart-compiler.so without the two places that make NEON instructions: loops over several numbers at once (HLoopOptimization::ShouldVectorize says no), and the counting of bits (without a place for its
    numbers, Integer.bitCount() is called like any other function)."""
    data = bytearray(data)
    for at, old, new in ((0x151C40, "2de9f04f", "00207047"), (0x199B8C, "10b582b0", "704782b0")):
        if data[at:at + 4].hex() != old:
            raise ValueError("another libart-compiler.so than expected")
        data[at:at + 4] = bytes.fromhex(new)
    report("Android's compiler makes no NEON instructions")
    return bytes(data)


def compiler():
    """Makes the compiler ready. Returns what the results depend on."""
    data = without_neon(open(TREE + "/system/apex/com.android.art/lib/libart-compiler.so", "rb").read(), lambda _: None)
    os.makedirs(KEEP, exist_ok=True)
    name = f"{KEEP}/libart-compiler.so"
    if not os.path.exists(name) or open(name, "rb").read() != data:
        with open(name, "wb") as f:
            f.write(data)
    return digest(data, open(android_oat.__file__, "rb").read(), file_sum(ART + "/bin/dex2oat32"), file_sum(ART + "/lib/libart.so"))


def inside(program, words, work, log, more=()):
    """Run a program of the image. work is /x there. more: further words for bwrap."""
    os.makedirs(work + "/linkerconfig", exist_ok=True)
    os.makedirs(work + "/data", exist_ok=True)
    places = [ART + "/lib", "/system/lib", "/apex/com.android.runtime/lib/bionic", "/apex/com.android.i18n/lib", "/apex/com.android.conscrypt/lib", "/apex/com.android.os.statsd/lib"]
    others = "com_android_art", "com_android_i18n", "com_android_conscrypt", "com_android_neuralnetworks"
    with open(work + "/linkerconfig/ld.config.txt", "w") as f:  # all in one place, where Android has a list for each module
        f.write("dir.all = /system\ndir.all = /apex\n[all]\nadditional.namespaces = " + ",".join(others) + "\nnamespace.default.isolated = false\nnamespace.default.visible = true\n")
        f.write("".join(f"namespace.default.search.paths {'+' * bool(i)}= {x}\n" for i, x in enumerate(places)))
        f.write("".join(f"namespace.{n}.isolated = false\nnamespace.{n}.visible = true\nnamespace.{n}.links = default\nnamespace.{n}.link.default.allow_all_shared_libs = true\n" for n in others))
    with open(work + "/linkerconfig/apex.libraries.config.txt", "w") as f:
        f.write("jni com_android_i18n libicu_jni.so\n")
    box = ["bwrap", "--unshare-user", "--unshare-pid", "--die-with-parent", "--ro-bind", TREE + "/system", "/system", "--ro-bind", TREE + "/system/apex", "/apex", "--ro-bind", f"{KEEP}/libart-compiler.so", ART + "/lib/libart-compiler.so",
           "--ro-bind", shutil.which("qemu-arm-static"), "/qemu", "--dev", "/dev", "--proc", "/proc", "--tmpfs", "/tmp", "--bind", work, "/x", "--ro-bind", work + "/linkerconfig", "/linkerconfig", "--bind", work + "/data", "/data",
           "--ro-bind", PROFILES, "/profile", "--ro-bind", OWN, "/own", "--ro-bind", OUT, "/compiled", "--unsetenv", "LD_LIBRARY_PATH", *more]
    if os.path.isdir(GOOGLE):
        box += ["--ro-bind", GOOGLE, "/google"]
    if os.path.exists(OWN + FRAMEWORK):
        box += ["--ro-bind", OWN + FRAMEWORK, FRAMEWORK, "--ro-bind", TREE + FRAMEWORK, WAS]
    if os.path.isdir(work + "/socket"):  # android_dex_test.py reads Android's log there
        box += ["--bind", work + "/socket", "/dev/socket"]
    for k, v in (("ROOT", "/system"), ("DATA", "/data"), ("ART_ROOT", ART), ("I18N_ROOT", "/apex/com.android.i18n"), ("TZDATA_ROOT", "/apex/com.android.tzdata")):
        box += ["--setenv", "ANDROID_" + k, v]
    return subprocess.run(["nice", *box, "/qemu", "-cpu", "max", program, *words], stdout=log, stderr=subprocess.STDOUT).returncode


def context(oat):
    """The libraries that an app sees, as dex2oat wants to be told: without checksums, and each file once."""
    return re.sub(r":[^:\[\]]*!classes\d+\.dex", "", re.sub(r"\*\d+", "", oat.words["classpath"]))


def keep(names, key, make):
    """The files `names` that make(folder) makes, or those from the last time with the same key."""
    folder = f"{KEEP}/{key}"
    if not os.path.isdir(folder):
        with tempfile.TemporaryDirectory(dir=KEEP) as t:
            make(t)
            os.mkdir(t + "/result")
            for n in names(t):
                os.rename(f"{t}/{n}", f"{t}/result/{n}")
            os.rename(t + "/result", folder)
    return folder


COMMON = ["--instruction-set=arm", "--instruction-set-variant=cortex-a5", "--instruction-set-features=default", "--android-root=/system", "--runtime-arg", "-Xms64m", "--runtime-arg", "-Xmx512m",
          "--resolve-startup-const-strings=true", "--no-generate-debug-info", "--generate-mini-debug-info", "--force-determinism", "--no-watch-dog"]


def dex2oat(words, work, what, threads):
    with open(work + "/log", "w+") as log:
        code = inside(ART + "/bin/dex2oat32", [*COMMON, f"-j{threads}", *words], work, log)
        log.seek(0)
        if code:
            sys.exit(f"{what}: dex2oat ended with {code}\n{log.read()[-3000:]}")
    for name in os.listdir(work):
        if name.endswith((".oat", ".odex")):
            jars = [j for j in what.split() if name in ("r.odex", "boot-" + os.path.basename(j)[:-4] + ".oat") or name == "boot.oat" and "core-oj" in j]
            android_oat.fix(f"{work}/{name}", [outside(j) for j in jars])


def profile(name):
    """The profile of a package, if there is one: the word for the compiler, and what the result depends on."""
    path = f"{PROFILES}/{name}.prof"
    return (["--profile-file=/profile/" + os.path.basename(path)], hashlib.file_digest(open(path, "rb"), "sha256").hexdigest()) if os.path.exists(path) else ([], None)


def profman(words, work):
    with open(work + "/out", "w+") as log:
        code = inside(ART + "/bin/profman", words, work, log)
        log.seek(0)
        text = log.read()
    if code not in (0, 2):  # 2: the profile was empty
        sys.exit(f"profman ended with {code}\n{text[-2000:]}")
    return text


def files(places, own=True):
    """The words for profman. own=False: Android's own framework.jar. The profiles in mainline belong to that one"""
    return [x for p in places for x in ("--apk=" + (WAS if p == FRAMEWORK and not own and os.path.exists(OWN + p) else owner(p)[0] + p), "--dex-location=" + p)]


def lines(work, profile, places, own=True):
    """What a profile says about these files, as text"""
    return set(re.findall(r"^[HSP]*L\S+$", profman(["--dump-classes-and-methods", "--profile-file=" + profile, *files(places, own)], work), re.M))


def fitted(work):
    """boot.prof for the framework.jar of android_java.py: a profile names functions by their numbers, and those are other ones there. What stands in for a function counts as used, and what it stands in for, too."""
    *_, new = android_oat.dex_files(OWN + FRAMEWORK)
    names = "|".join({n.decode() for d in android_oat.dex_files(OWN + FRAMEWORK) for n in re.findall(rb"was\$(\w+)", d)})
    text = lines(work, "/profile/boot.prof", libraries(), own=False)
    text |= {re.sub(rf";->({names})\(", r";->was$\1(", l) for l in text if re.search(rf"Landroid/(app/ApplicationPackageManager|content/res/Resources(Impl)?);->({names})\(", l)}
    text |= {l for n in android_oat.classes(new) for l in (n, f"HSP{n}->*")}
    with open(work + "/text", "w") as f:
        f.write("\n".join(sorted(text)) + "\n")
    open(work + "/boot.prof", "w").close()
    profman(["--create-profile-from=/x/text", "--reference-profile-file=/x/boot.prof", "--output-profile-type=boot", *files(libraries())], work)


def libraries():
    """The jars that every app has (BOOTCLASSPATH), as the image's compiled system server knows them."""
    return android_oat.Oat(open(TREE + "/system/framework/oat/arm/services.odex", "rb").read()).words["bootclasspath"].split(":")


def boot(tool):
    jars = libraries()
    path = ":".join(jars)
    paths = ["--runtime-arg", "-Xbootclasspath:" + path, "--runtime-arg", "-Xbootclasspath-locations:" + path]
    profiles, key = profile("boot")
    fit = profiles and os.path.exists(OWN + FRAMEWORK)
    if fit:
        profiles = ["--profile-file=/x/boot.prof"]
    words = [x for j in jars for x in ("--dex-file=" + j, "--dex-location=" + j)] + paths + profiles + [
        "--image=/x/boot.art", "--oat-file=/x/boot.oat", "--oat-location=/system/framework/boot.oat", "--compiler-filter=" + (FILTER or "speed-profile"), "--base=0x70000000", "--dirty-image-objects=/system/etc/dirty-image-objects", "--abort-on-hard-verifier-error"]
    key = digest(tool, COMMON, words, key, [file_sum(j) for j in jars])
    return paths, keep(lambda t: [n for n in os.listdir(t) if n.startswith("boot") and n != "boot.prof"], key, lambda t: (fit and fitted(t), dex2oat(words, t, " ".join(jars), JOBS)))


def jobs():
    """All other Java code of the image: (its place there, where its compiled code is looked for, the libraries that it sees, how much of it Waydroid has compiled)"""
    unwanted = [l.strip() for l in open(P + "/mainline/android/system-remove.txt") if l.startswith("/")]
    for top, _, files in os.walk(TREE + "/system"):
        for n in sorted(files):
            inner = top[len(TREE):]
            if not n.endswith(".odex") or any(f"{inner}/".startswith(u + "/") for u in unwanted):
                continue
            if "@" in n:
                place = "/" + n.removesuffix("@classes.odex").replace("@", "/")
            else:
                base = f"{inner.removesuffix('/oat/arm')}/{n[:-5]}"
                place = next(base + e for e in (".apk", ".jar") if os.path.exists(TREE + base + e))
            words = android_oat.Oat(open(f"{top}/{n}", "rb").read())
            yield place, f"{inner}/{n[:-5]}", context(words), words.words["compiler-filter"]
    # the apps in Android's modules come without compiled code
    for top, _, files in os.walk(TREE + "/system/apex"):
        for n in sorted(files):
            place = "/apex" + top[len(TREE + "/system/apex"):] + "/" + n
            if n.endswith(".apk") and "classes.dex" in zipfile.ZipFile(f"{top}/{n}").namelist():
                window = "#".join(f"PCL[/system/system_ext/framework/androidx.window.{x}.jar]" for x in ("extensions", "sidecar"))  # its manifest asks for them, and Android rejects the code if they are not named
                yield place, "/system/framework/oat/arm/" + place[1:].replace("/", "@") + "@classes", "PCL[]" + "{%s}" % window * (n == "PermissionController.apk"), "verify"
    yield "/system/app/A5100Camera/A5100Camera.apk", "/system/app/A5100Camera/oat/arm/A5100Camera", "PCL[]", "speed"


def user(place):
    """Whose profile counts for a file: that of the app, or one for all parts of the system server"""
    name = os.path.basename(place)
    return "services" if name.startswith("service") or name in ("com.android.location.provider.jar", "org.lineageos.platform.jar") else name[:-4]


def all_of(place, work):
    """A profile that says that an app uses all its classes and functions when it starts"""
    names = [n for d in android_oat.dex_files(outside(place)) for n in android_oat.classes(d)]
    with open(work + "/all", "w") as f:
        f.write("".join(f"{n}\nHSP{n}->*\n" for n in names))
    open(work + "/all.prof", "w").close()
    with open(work + "/log", "w") as log:
        if inside(ART + "/bin/profman", ["--create-profile-from=/x/all", "--apk=/own" + place, "--dex-location=" + place, "--reference-profile-file=/x/all.prof"], work, log):
            sys.exit(place + ": no profile")


def app(job, tool, paths, image_key, out=None):
    place, target, libs, shipped = job
    whose = owner(place)[0]
    own = whose == "/own" and not os.path.exists(TREE + place)  # our app changes with each version, and it is small. Android's WebView is there, too, with another library, and it is not small
    profiles, profile_key = (["--profile-file=/x/all.prof"], None) if own else profile(user(place))
    filter_ = FILTER or ("speed-profile" if profiles else shipped)
    words = ["--dex-file=" + whose + place, "--dex-location=" + place, "--oat-location=" + target + ".odex", "--class-loader-context=" + libs, *paths, "--boot-image=/compiled/system/framework/boot.art",
             "--oat-file=/x/r.odex", "--output-vdex=/x/r.vdex", "--compiler-filter=" + filter_, "--compilation-reason=prebuilt", *profiles] + (["--app-image-file=/x/r.art"] if profiles and FILTER != "verify" and os.path.basename(place) in READY else [])
    needs = [file_sum(x) for x in (place, *re.findall(r"/[^:\[\]*#;]+", libs)) if os.path.exists(outside(x))]

    def make(t):
        if own:
            all_of(place, t)
        dex2oat(words, t, place, 2)

    folder = keep(lambda t: [n for n in ("r.odex", "r.vdex", "r.art") if os.path.exists(f"{t}/{n}")], digest(tool, COMMON, words, profile_key, needs, image_key), make)
    size = 0
    for n in os.listdir(folder):
        put(f"{folder}/{n}", (out or OUT) + target + n[1:])
        size += os.path.getsize(f"{folder}/{n}")
    return place, size


wanted = set()


def put(source, target):
    """A link, because these files are large. A new one gets the date of now: android_card.sh makes the image again if a file is newer than it."""
    wanted.add(target)
    if not os.path.exists(target) or not os.path.samefile(source, target):
        os.makedirs(os.path.dirname(target), exist_ok=True)
        if os.path.lexists(target):
            os.remove(target)
        os.utime(source)
        os.link(source, target)


def native_names():
    """Zygote's libcompiler_rt.so with mainline/android/native_names.c in it, and beside it the true one under another name."""
    lib, ndk = "/system/lib/libcompiler_rt.so", sorted(glob.glob(os.path.expanduser("~/Android/Sdk/ndk/28.*")))[-1] + "/toolchains/llvm/prebuilt/linux-x86_64/bin/clang"
    source, other = P + "/mainline/android/native_names.c", lib.replace("_rt", "_rx")

    def make(work):
        with open(TREE + lib, "rb") as f, open(work + "/libcompiler_rx.so", "wb") as g:
            g.write(f.read().replace(b"libcompiler_rt.so\0", b"libcompiler_rx.so\0"))
        subprocess.run([ndk, "--target=armv7a-linux-androideabi33", "-mcpu=cortex-a5", "-mfpu=vfpv4-d16", "-mfloat-abi=softfp", "-O2", "-Wall", "-Wno-unused-parameter", "-fPIC", "-fvisibility=hidden", "-shared", "-Wl,-s,--no-as-needed,-soname,libcompiler_rt.so",
                        "-o", work + "/libcompiler_rt.so", source, work + "/libcompiler_rx.so", "-llog"], check=True)
        os.chmod(work + "/libcompiler_rt.so", 0o644)

    folder = keep(lambda _: map(os.path.basename, (lib, other)), digest(open(source, "rb").read(), open(TREE + lib, "rb").read(), ndk), make)
    for x in lib, other:
        put(folder + "/" + os.path.basename(x), OUT + x)


def main():
    dry, only = "-n" in sys.argv, [a for a in sys.argv[1:] if a != "-n"]
    if os.path.islink(OUT):
        sys.exit(f"{OUT} is a link to another workspace's files, remove it")
    os.makedirs(PROFILES, exist_ok=True)
    tool = compiler()
    work = list(jobs())
    if dry:
        for w in work:
            print(*w)
        return
    os.makedirs(OUT, exist_ok=True)
    native_names()
    paths, image = boot(tool)
    for n in os.listdir(image):
        put(f"{image}/{n}", f"{OUT}/system/framework/arm/{n}")
    print("boot image", sum(os.path.getsize(f"{image}/{n}") for n in os.listdir(image)) >> 20, "MB", flush=True)
    work = [w for w in work if not only or os.path.basename(w[0]) in only]
    total = 0
    with concurrent.futures.ThreadPoolExecutor(max(1, JOBS // 2)) as pool:
        for f in concurrent.futures.as_completed([pool.submit(app, w, tool, paths, os.path.basename(image)) for w in sorted(work, key=lambda w: -os.path.getsize(outside(w[0])))]):
            place, size = f.result()
            total += size
            print(place, size >> 10, "KB", flush=True)
    if not only:
        for top, _, files in os.walk(OUT):
            for n in files:
                if f"{top}/{n}" not in wanted:
                    os.remove(f"{top}/{n}")
    print(len(work), "apps and libraries,", total >> 20, "MB")


if __name__ == "__main__":
    main()
