#!/usr/bin/env python3
"""Find out which classes and functions Android uses, so that android_dex.py can put them first: android_profile.py MACHINE [-n] | android_profile.py APK=DUMP

MACHINE is a running emulated machine (android_card.sh try). Its files should be made with FILTER=verify android_dex.py, so that nothing in it is compiled: Android counts the functions that its interpreter runs, and of compiled apps only the classes.
For the libraries and the system server it also needs these lines in android.prop: dalvik.vm.extra-opts=-Xps-profile-boot-class-path -Xps-profile-aot-code and dalvik.vm.profilesystemserver=true. (dalvik.vm.profilebootclasspath=true would make zygote compile everything again at each start.) Do there first what should be fast: start the apps, open their pages.
The result goes to mainline/android/profile, together with what is there already (-n: without it). MACHINE -: only what Android's makers found out: boot.prof for the libraries of all apps, services.prof for the system server, and one for each app.
APK=DUMP: Android makes no profile of some apps (Files, Gallery). `am dumpheap PACKAGE FILE` in the machine says at least which classes such an app has loaded. APK is its place in the image, DUMP the file, packed with gzip. All functions of these classes count as used."""
import base64, gzip, hashlib, os, re, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_dex as dex, android_oat

MACHINE = sys.argv[1]
SERVER = "services"


def inside(command, seconds=120):
    return subprocess.run([sys.executable, dex.P + "/tools/android_shell.py", MACHINE, "in", command, str(seconds)], capture_output=True, text=True, timeout=seconds + 60).stdout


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


def profman(words, work):
    with open(work + "/out", "w+") as log:
        code = dex.inside(dex.ART + "/bin/profman", words, work, log)
        log.seek(0)
        text = log.read()
    if code not in (0, 2):  # 2: the profile was empty
        sys.exit(f"profman ended with {code}\n{text[-2000:]}")
    return text


def files(places):
    return [x for p in places for x in ("--apk=" + ("/own" if os.path.exists(dex.OWN + p) else "") + p, "--dex-location=" + p)]


def lines(work, profile, places):
    """What a profile says about these files, as text"""
    return set(re.findall(r"^[HSP]*L\S+$", profman(["--dump-classes-and-methods", "--profile-file=" + profile, *files(places)], work), re.M))


def parents(dex):
    """The classes of a dex file, as in Lcom/android/Name;, each with its superclass and its interfaces"""
    word = lambda at: struct.unpack_from("<I", dex, at)[0]

    def name(i):
        at = word(word(60) + 4 * word(word(68) + 4 * i))
        while dex[at] & 128:
            at += 1
        return dex[at + 1:dex.index(0, at)].decode()
    for at in range(word(100), word(100) + 32 * word(96), 32):
        more = word(at + 12)
        yield name(word(at)), [name(i) for i in ([word(at + 8)] if word(at + 8) != 0xffffffff else []) + (list(struct.unpack_from(f"<{word(more)}H", dex, more + 4)) if more else [])]


def start(ran, place):
    """Android notes the classes and the functions of a start 5 s after an app began. The emulated machine is so slow that nothing has happened then. So all that ran counts as part of the start, with its
    classes and what these are made from: a class can only be ready if they are, too."""
    up = dict(x for d in android_oat.dex_files(dex.outside(place)) for x in parents(d))
    todo, classes = [re.sub(r"^[HSP]*|->.*", "", l) for l in ran], set()
    while todo:
        n = todo.pop()
        if n in up and n not in classes:
            classes.add(n)
            todo += up[n]
    return classes | {"HSP" + l[l.index("L"):] for l in ran if "->" in l}


def loaded(dump):
    """The classes in a heap dump, as in Lcom/android/Name;"""
    data = gzip.open(dump).read()
    at = data.index(b"\0") + 13  # behind the version, the size of a number and the time
    size, names, classes = struct.unpack_from(">I", data, at - 12)[0], {}, []
    while at < len(data):
        kind, _, length = struct.unpack_from(">BII", data, at)
        at += 9
        if kind == 1:
            names[data[at:at + size]] = data[at + size:at + length].decode(errors="replace")
        elif kind == 2:
            classes.append(data[at + 8 + size:at + 8 + 2 * size])
        at += length
    return {f"L{names[c].replace('.', '/')};" for c in classes if c in names}


def record():
    """The apps of the machine, and the profiles that it has now"""
    apps = dict(re.findall(r"package:(\S+\.apk)=(\S+)", inside("pm list packages -f").replace("\r", "")))
    inside("for p in $(ls /proc | grep -E '^[0-9]+$'); do case $(readlink /proc/$p/exe) in */app_process*) kill -USR1 $p;; esac; done; sleep 20")  # each one writes its profile now
    found = {}
    for size, path in re.findall(r"^\s*(\d+)\s+(/data/misc/profiles/cur/0/\S+/\S+\.prof)", inside("find /data/misc/profiles/cur/0 -name '*.prof' | while read f; do stat -c '%s %n' $f; done").replace("\r", ""), re.M):
        if int(size) > 100:
            found.setdefault(path.split("/")[6], []).append(copy(path))
    print({k: [len(x) for x in v] for k, v in found.items()})
    return apps, found


def main():
    dex.compiler()
    os.makedirs(dex.OUT, exist_ok=True)
    os.makedirs(dex.PROFILES, exist_ok=True)
    place, _, dump = MACHINE.partition("=")
    apps, found = record() if MACHINE != "-" and not dump else ({}, {})
    owner = {v: k for k, v in apps.items()}
    libraries, server = dex.libraries(), [j[0] for j in dex.jobs() if dex.user(j[0]) == SERVER]
    with tempfile.TemporaryDirectory(dir=dex.B) as work:
        used = {place: start({f"HSP{c}->*" for c in loaded(dump) & {c for d in android_oat.dex_files(dex.outside(place)) for c in android_oat.classes(d)}}, place)} if dump else {"boot": set(), SERVER: set()}
        for package, datas in found.items():
            for data in datas:
                with open(work + "/p", "wb") as f:
                    f.write(data)
                used["boot"] |= lines(work, "/x/p", libraries)
                if package == "android":
                    used[SERVER] |= lines(work, "/x/p", server)
                elif package in owner and owner[package] not in libraries and os.path.exists(dex.outside(owner[package])):
                    used.setdefault(owner[package], set()).update(start(lines(work, "/x/p", [owner[package]]), owner[package]))
        for name, want in used.items():
            places = dict(boot=libraries).get(name, server if name == SERVER else [name])
            short = os.path.splitext(os.path.basename(name))[0]
            result = f"{dex.PROFILES}/{short}.prof"
            old = lines(work, f"/profile/{short}.prof", places) if os.path.exists(result) and "-n" not in sys.argv else set()
            if name == "boot":  # what Google and LineageOS found out for their phones, and what zygote loads for all
                for p in ("/apex/com.android.art/etc/boot-image.prof", "/system/etc/boot-image.prof"):
                    old |= lines(work, p, libraries)
                old |= {"L" + l.strip().replace(".", "/") + ";" for l in open(dex.TREE + "/system/etc/preloaded-classes") if l[0] not in "#\n["}
            if name == SERVER:
                old |= lines(work, "/system/framework/services.jar.prof", server)
            if not want | old:
                continue
            with open(work + "/text", "w") as f:
                f.write("\n".join(sorted(want | old)) + "\n")
            open(work + "/new.prof", "w").close()
            profman(["--create-profile-from=/x/text", "--reference-profile-file=/x/new.prof", *(["--output-profile-type=boot"] if name == "boot" else []), *files(places)], work)
            os.replace(work + "/new.prof", result)
            print(f"{short}: {len(want)} lines from here, {len(want | old)} with the older ones, {os.path.getsize(result)} bytes")


if __name__ == "__main__":
    main()
