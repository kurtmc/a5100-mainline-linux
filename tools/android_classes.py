#!/usr/bin/env python3
"""Makes the list of Java classes that Android gets ready before the first app (/system/etc/preloaded-classes) from what the camera really uses.

android_classes.py watch NAME USED.txt     NAME: a running machine of android_card.sh try. Starts Android's Java half again with an empty list and writes down which process gets which class ready
android_classes.py list OLD USED.txt NEW   writes the lines of OLD, the image's own list, that two or more processes used

Zygote gets the classes of the list ready and every app begins as its copy. So a class that only one process uses costs the start time and saves nothing. A class that is missing in the list is got ready by the app that uses it: slower there, never wrong.
LOADERS are in the list in any case: each one loads a library of the system that the others then share. And right before zygote makes system_server it looks for every native method that no library has registered yet, by name in all libraries, about 12 million instructions each.
Counted are the programs, not their restarts. "watch" opens the parts of our app, Settings and Files, for they are used most."""
import base64, collections, gzip, os, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_shell as a

LIST, LOG = "/system/etc/preloaded-classes", "/tmp/classes.txt"
SCREENS = ["local.a5100.camera/.CameraActivity", "local.a5100.camera/.PhotosActivity", "com.android.settings/.Settings", "com.android.documentsui/.files.FilesActivity"]

LOADERS = {"android.media.CamcorderProfile", "android.media.audiofx.AudioEffect", "android.media.SoundPool", "android.net.rtp.AudioGroup", "android.renderscript.RenderScript"}


def run(name, command, user=0, seconds=120):
    """A command inside Android."""
    who = f"-S {user} -G {user} " if user else ""
    code, text = a.shell(name, f"nsenter -t {a.INIT} -r -m -p -i -u {who}/system/bin/sh -c '{a.ENVIRONMENT} {command}'", seconds)
    if code is None:
        sys.exit(f"{name} does not answer")
    return text


def watch(name, out):
    # an empty file over the list in Android's own view of the files only, until the next start
    run(name, f"echo \"#\" > /dev/no-classes; chmod 644 /dev/no-classes; mount --bind /dev/no-classes {LIST}; setprop dalvik.vm.extra-opts -verbose:class; logcat -G 16M; setprop sys.boot_completed 0")
    a.shell(name, f"(nsenter -t {a.INIT} -r -m -p -i -u /system/bin/logcat -T 1 -b main,system,events -v brief > {LOG} 2>&1 &)")
    run(name, "kill -9 $(pidof zygote)")
    stop = time.time() + 1500
    while "1" not in run(name, "getprop sys.boot_completed"):
        if time.time() > stop:
            sys.exit("Android did not come back")
        time.sleep(5)
    time.sleep(120)  # what starts by itself after the start
    for screen in SCREENS:
        print(screen, "Status: ok" in run(name, f"am start -W -n {screen}", 2000), flush=True)
        time.sleep(20)
    # brief: I/tag  ( pid): text
    code, text = a.shell(name, f"""sed -nE 's/^.\\/[^(]*\\( *([0-9]+)\\): Initialized class ([^ ]+) .*/\\1 \\2/p; s/^.\\/am_proc_start\\( *[0-9]+\\): \\[[0-9]+,([0-9]+),[0-9]+,([^,]+),.*/= \\1 \\2/p' {LOG} | gzip | base64 -w 200""", 300)
    with open(out, "wb") as f:
        f.write(gzip.decompress(base64.b64decode("".join(re.findall(r"^[A-Za-z0-9+/=]+$", text, re.M)))))
    print("the machine has an empty list now, end it")


def names(used):
    """{class: programs that got it ready}"""
    program, use = {}, collections.defaultdict(set)
    for line in open(used):
        w = line.split()
        if w[0] == "=":
            program[w[1]] = w[2]
        else:
            use[w[1][1:-1].replace("/", ".")].add(program.get(w[0], w[0]))
    return use


if __name__ == "__main__":
    if sys.argv[1] == "watch":
        watch(*sys.argv[2:])
    else:
        old, used, new = sys.argv[2:]
        use = names(used)
        lines = [l for l in open(old) if l[0] != "#" and (len(use[l.strip()]) > 1 or l.strip() in LOADERS)]
        open(new, "w").write(f"# Made by tools/android_classes.py: the classes that two or more programs of the camera use, and LOADERS there\n{''.join(lines)}")
        print(len(lines), "classes")
