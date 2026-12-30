#!/usr/bin/env python3
"""Translate every ARM program and library in an Android image (ext4) with neon_translate.py: neon_patch_image.py IN.img OUT.img [PREFIX PROFILE...]

PROFILE is what the kernel shows in /sys/kernel/debug/neon/profile, PREFIX is where the image is mounted in the paths there ("" for the system image, "/vendor" for the vendor image).
The other images in the folder of IN.img must be there too: a call may only go straight to a function when no other library has one of that name (android_calls.py).
Works without root: debugfs reads the files from the image and puts the new ones in with the same owner, mode and labels. Compiled Java code (.odex, .oat) goes through neon_oat.py."""
import collections, hashlib, json, os, re, shutil, subprocess, sys, tempfile, time
from concurrent.futures import ProcessPoolExecutor, as_completed
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_calls, android_crypto, android_divide, android_fixes, android_hooks, android_jpeg, android_layer, android_memory, neon_oat, neon_places, neon_translate

DEBUGFS = next(p for p in ("/usr/sbin/debugfs", "/usr/bin/debugfs", "/sbin/debugfs") if os.path.exists(p))


C_LIBRARIES = ("/system/apex/com.android.runtime/lib/bionic/libc.so", "/system/lib/bootstrap/libc.so", "/system/apex/com.android.runtime/bin/linker", "/system/bin/bootstrap/linker")  # these get faster memory functions, see android_memory.py
HOOKS = {"/system/lib/libhwui.so": "hwui_cpu.cc", "/system/bin/surfaceflinger": "renderengine_cpu.cc", "/system/lib/libaudioutils.so": "audio.cc",
         "/system/apex/com.android.art/lib/libart.so": "art.cc"}  # libraries that get functions of mainline/android before the translation


def debugfs(image, commands, write=False):
    r = subprocess.run([DEBUGFS, *(["-w"] if write else []), "-f", "-", image], input="\n".join(commands) + "\n", capture_output=True, text=True, errors="replace")
    return r.stdout


MADE_BY = ("tools/neon_translate.py", "tools/neon_registers.py", "tools/neon_direct.py", "tools/neon_needs.c", "mainline/neon/neon.h", "mainline/neon/uses.cc",
           "tools/android_hooks.py", "tools/android_calls.py", "tools/android_crypto.py", "tools/android_divide.py", "mainline/android/divide.c", "tools/android_layer.py", "mainline/android/layer.c", "tools/android_jpeg.py", "mainline/android/jpeg.cc")
TOOL = hashlib.sha256(b"".join(open(f"{neon_translate.PROJECT}/{f}", "rb").read() for f in MADE_BY)).digest()
CACHE = f"{neon_translate.PROJECT}/build/neon/cache"
WITHOUT = android_memory.WITHOUT  # words in the environment variable WITHOUT leave out: "malloc", "memcpy" (android_memory.py), "divide" (android_divide.py)


def shared(source):
    """The names of functions that more than one file has, in this image and the others in its folder."""
    images = sorted(os.path.join(os.path.dirname(os.path.abspath(source)), n) for n in os.listdir(os.path.dirname(os.path.abspath(source))) if n.endswith(".img"))
    key = hashlib.sha256(TOOL + repr([(os.path.basename(i), os.path.getsize(i), os.path.getmtime(i)) for i in images]).encode()).hexdigest()
    kept = f"{CACHE}/{key}.names"
    if not os.path.exists(kept):
        with tempfile.TemporaryDirectory(prefix="names") as folder:
            for n, i in enumerate(images):
                os.mkdir(f"{folder}/{n}")
                debugfs(i, [f"rdump / {folder}/{n}"])
            names = android_calls.shared([folder])
        with open(kept, "w") as f:
            f.write("\n".join(sorted(names)))
    return set(open(kept).read().split("\n"))


OTHERS = set()  # what shared() says


def improved(path, data, apart):
    """The file with the changes that need no more room and that every file can get. They come before the translation, because that adds code. apart: shared() has not looked at this file."""
    new = android_layer.patched(data, lambda _: None) if path == "/system/bin/surfaceflinger" else android_jpeg.plain(data, lambda _: None) if path == android_jpeg.PATH else data
    new = "divide" not in WITHOUT and android_divide.patched(new, lambda _: None) or new
    new = android_crypto.patched(new, lambda _: None) or new
    new = bytearray(new if apart else android_calls.patched(new, OTHERS, lambda _: None))
    if new != data and b"FIPS integrity test\0" in data:
        elf = neon_translate.Elf(data)
        code = neon_translate.Code(elf)
        code.follow(elf.seeds())
        neon_translate.resealed(elf, code, new)
    return bytes(new)


CHECKED_BY = hashlib.sha256(TOOL + open(f"{neon_translate.PROJECT}/tools/neon_places.py", "rb").read()).digest()


def checked(path, data, seeds, result):
    """Does each changed place of the new file give what the original gives (neon_places.py)? Returns the counts, or None if something is wrong, and what is to be said. Takes minutes for a large file, so the answer is kept
    under the checksum of the file and of the check."""
    kept = f"{CACHE}/{hashlib.sha256(CHECKED_BY + repr((path, seeds, sorted(OTHERS))).encode() + hashlib.sha256(data).digest() + result).hexdigest()}.checked"
    if not os.path.exists(kept):
        said, counts = [], None
        try:
            errors, counts = neon_places.check(data, improved(path, data, bool(android_calls.APART.search(path))), result, seeds, said.append, path)
            if errors or counts[3]:
                said, counts = [*said, f"{path}: {len(errors)} places are wrong, {counts[3]} did not run"], None
        except Exception as e:
            said.append(f"{path}: the check broke off: {type(e).__name__} {e}")
        with open(f"{kept}.{os.getpid()}", "w") as f:
            json.dump([counts, said], f)
        os.replace(f"{kept}.{os.getpid()}", kept)
    with open(kept) as f:
        return json.load(f)


def work(job):
    """Translate one file, or take the result from the last time, and check it. A file with a wrong place does not come out of here."""
    path, target, note = translated(job)
    if target and not path.endswith((".odex", ".oat")):
        with open(job[1], "rb") as f, open(target, "rb") as g:
            counts, said = checked(path, f.read(), job[3], g.read())
        if counts is None:
            os.remove(target)
            return path, None, "WRONG " + "\n".join(said)
    return path, target, note


def translated(job):
    """Translate one file, or take the result from the last time."""
    path, source, target, seeds = job
    notes, data = [], open(source, "rb").read()
    if path.endswith((".odex", ".oat")):
        result, count = neon_oat.changed(data)
        if not count["instructions"]:
            return path, None, ""
        with open(target, "wb") as f:
            f.write(result)
        return path, target, ""
    neon_translate.THREADS = 3
    apart = bool(android_calls.APART.search(path))
    kept = f"{CACHE}/{hashlib.sha256(TOOL + repr((seeds, apart, sorted(OTHERS), *(["without divide"] if "divide" in WITHOUT else []))).encode() + data).hexdigest()}"
    if os.path.exists(f"{kept}.note"):
        note = open(f"{kept}.note").read()
        if not os.path.exists(kept):
            return path, None, note
        shutil.copyfile(kept, target)
        return path, target, note
    if len(data) > 24 << 20:
        return path, None, "FAILED too big for the reach of a branch"
    try:
        better = improved(path, data, apart)
        result = neon_translate.translate(better, seeds, notes.append) or (better if better != data else None)
    except Exception as e:  # one file that cannot be translated must not stop the others: it stays as it was, and the kernel emulates its instructions
        return path, None, f"FAILED {type(e).__name__}: {str(e)[:200]}"
    for name, content in ((kept, result), (target, result), (f"{kept}.note", notes[-1].encode() if notes and result else b"")):
        if content is not None:
            with open(name, "wb") as f:
                f.write(content)
    return path, target if result else None, notes[-1] if notes and result else ""


def unpacked(source, folder, prefix, profiles):
    """Takes all files of an image into folder, with the changes that belong to a single file, and says what work() has to do."""
    seeds = collections.defaultdict(set)
    for p in profiles:
        for line in open(p):
            f = line.split()
            if len(f) == 6 and f[5].startswith(prefix + "/"):
                seeds[f[5][len(prefix):]].add((int(f[2], 16), int(f[3] == "t")))
    os.mkdir(f"{folder}/tree")
    os.mkdir(f"{folder}/new")
    debugfs(source, [f"rdump / {folder}/tree"])
    for path, hooks in HOOKS.items():
        if os.path.exists(folder + "/tree" + path):
            with open(folder + "/tree" + path, "rb") as f:
                data = android_hooks.hooked(f.read(), f"{neon_translate.PROJECT}/mainline/android/{hooks}")
            with open(folder + "/tree" + path, "wb") as f:
                f.write(data)
    for path, fix in android_fixes.FIXES.items():
        if os.path.exists(folder + "/tree" + path):
            with open(folder + "/tree" + path, "rb") as f:
                data = fix(f.read())
            with open(folder + "/tree" + path, "wb") as f:
                f.write(data)
    for path in C_LIBRARIES:
        if os.path.exists(folder + "/tree" + path):
            with open(folder + "/tree" + path, "rb") as f:
                data = android_memory.patched(f.read())
            with open(folder + "/tree" + path, "wb") as f:
                f.write(data)
    others = shared(source)
    jobs = []
    for d, _, files in os.walk(f"{folder}/tree"):
        for name in files:
            p = os.path.join(d, name)
            if os.path.islink(p) or name.endswith((".art", ".vdex")):
                continue
            with open(p, "rb") as f:
                head = f.read(20)
            if head[:6] == b"\x7fELF\x01\x01" and head[18:20] == b"\x28\x00" and head[16] in (2, 3) or name.endswith((".odex", ".oat")):
                path = p[len(f"{folder}/tree"):]
                # Where the system image has a link to the directory of an APEX, the profile has another name for the same file.
                jobs.append((path, p, f"{folder}/new/{len(jobs)}", sorted(seeds.get(path.removeprefix("/system") if path.startswith("/system/apex/") else path, ()))))
    jobs.sort(key=lambda j: -os.path.getsize(j[1]))
    return jobs, others


def main():
    source, out = sys.argv[1:3]
    prefix, profiles = (sys.argv[3], sys.argv[4:]) if len(sys.argv) > 3 else ("", [])
    start = time.time()
    os.makedirs(CACHE, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="patch", dir=os.path.dirname(os.path.abspath(out))) as folder:
        jobs, others = unpacked(source, folder, prefix, profiles)
        done, failed, grown = [], [], 0
        with ProcessPoolExecutor(int(os.environ.get("JOBS", 14)), initializer=globals().update, initargs=({"OTHERS": others},)) as pool:
            for r in as_completed([pool.submit(work, j) for j in jobs]):
                path, target, note = r.result()
                if target:
                    done.append((path, target))
                    grown += os.path.getsize(target)
                elif note:
                    failed.append(f"{path} {note}")
        print(f"{len(jobs)} files, {len(done)} translated, {len(failed)} failed, {sum(1 for j in jobs if j[3])} with places from the profile, {time.time() - start:.0f} s")
        print("\n".join(failed))
        if any(" WRONG " in f for f in failed):
            sys.exit("NOT GOOD: a translated file does something else than the original. No image was made.")
        shutil.copyfile(source, f"{out}.new")
        size = os.path.getsize(source) + int(grown * 1.1) + (64 << 20) & ~0xfffff
        os.truncate(f"{out}.new", size)
        subprocess.run(["e2fsck", "-fy", f"{out}.new"], capture_output=True)
        subprocess.run(["resize2fs", f"{out}.new"], check=True, capture_output=True)
        listing = debugfs(f"{out}.new", [f"stat {path}" for path, _ in done])
        stats = re.findall(r"^Inode: \d+.*?Mode:\s+(\d+).*?User:\s+(\d+)\s+Group:\s+(\d+)", listing, re.S | re.M)
        labels = re.findall(r"(?:^debugfs: *ea_get[^\n]*\n)([^\n]*)", debugfs(f"{out}.new", [f"ea_get -V {path} security.selinux" for path, _ in done]), re.M)
        if len(stats) != len(done) or len(labels) != len(done):
            sys.exit(f"cannot read the owners: {len(stats)} and {len(labels)} answers for {len(done)} files")
        commands = []
        for n, ((path, target), (mode, uid, gid), label) in enumerate(zip(done, stats, labels)):
            commands += [f"rm {path}", f"write {target} {path}", f"sif {path} mode 0{0o100000 | int(mode, 8):o}", f"sif {path} uid {uid}", f"sif {path} gid {gid}"]
            if label.startswith("u:"):
                with open(f"{folder}/new/label{n}", "wb") as f:
                    f.write(label.strip().encode() + b"\0")
                commands.append(f"ea_set -f {folder}/new/label{n} {path} security.selinux")
        said = debugfs(f"{out}.new", commands, write=True)
        wrong = [x for x in said.split("\n") if x and not x.startswith(("debugfs:", "Allocated inode"))]
        print("\n".join(wrong[:10]))
        # debugfs makes a full directory longer without changing its size.
        folders = sorted({os.path.dirname(path) for path, _ in done})
        listing = debugfs(f"{out}.new", [f"stat {d}" for d in folders]).split("Inode: ")[1:]
        for d, text in zip(folders, listing, strict=True):
            size_now, blocks = int(re.search(r"Size: (\d+)", text)[1]), [int(b or a) + 1 for a, b in re.findall(r"\((\d+)(?:-(\d+))?\):", text)]
            if blocks and max(blocks) * 4096 > size_now:
                print(f"{d}: {size_now} bytes become {max(blocks) * 4096}")
                debugfs(f"{out}.new", [f"sif {d} size {max(blocks) * 4096}"], write=True)
        subprocess.run(["e2fsck", "-fy", f"{out}.new"], capture_output=True)
        check = subprocess.run(["e2fsck", "-fn", f"{out}.new"], capture_output=True, text=True)
        print("file system", "clean" if check.returncode == 0 else check.stdout[-2000:])
        # Read every new file back from the image.
        os.mkdir(f"{folder}/back")
        debugfs(f"{out}.new", [f"dump {path} {folder}/back/{n}" for n, (path, _) in enumerate(done)])
        names = [set(re.findall(r"^\s*\d+ .*?(\S+)\s*$", debugfs(i, [f"ls -l {d}" for d in folders]), re.M)) for i in (source, f"{out}.new")]
        if names[0] != names[1]:
            sys.exit(f"NOT GOOD: other names in the directories: {sorted(names[0] ^ names[1])[:10]}")
        same = sum(open(target, "rb").read() == open(f"{folder}/back/{n}", "rb").read() for n, (_, target) in enumerate(done))
        print(f"{same} of {len(done)} files read back the same, {os.path.getsize(source) >> 20} MB became {size >> 20} MB, {time.time() - start:.0f} s")
        if same != len(done) or check.returncode or wrong:
            sys.exit("NOT GOOD")
        os.replace(f"{out}.new", out)


if __name__ == "__main__":
    main()
