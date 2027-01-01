#!/usr/bin/env python3
"""Bring Android onto the camera, step by step. The camera must run mainline already (tools/live_takeover.py 43200 now stay). Each step says OK or BAD.

android_camera.py memory         is the memory of Sony's own Linux free? Takes photos while it tests. Needs the first kernel, which does not use that memory
android_camera.py touch [SECONDS]  start the touch panel and print what it reports
android_camera.py kernel         replace the kernel with the one for Android, 768 MB. PAYLOAD=FILE takes another one
android_camera.py gpu            load the driver of the graphics chip. Android draws with it if gpu.erofs is on the card (tools/android_gpu_files.py)
                                 SUGILITE="hurry=0" before the command passes settings to that module (any other module: its name in capitals, - as _)
android_camera.py check          what the new kernel found
android_camera.py front            load the driver of the control wheel, the centre and playback buttons, the lens supply and the battery
android_camera.py lens             start the camera program and the lens. files and start do it first, too, if it does not run
android_camera.py files [CARD [NAME ..]]   send the files of a folder of tools/android_card.sh (or only those named) to the memory card, into A5100/ANDROID. Files that are there already stay
android_camera.py install FILE.apk   install an app in the running Android, or a newer version of one
android_camera.py data [CARD]    the same for data.img, which replaces Android's data on the card
android_camera.py start [words]  start the camera program and Android
android_camera.py stop           stop Android and take the memory card out of use, so that nothing on it is half written. The camera program stays
android_camera.py rest           end the camera program and put the lens to sleep. kernel does it, too
android_camera.py log            what Android's start says
android_camera.py in COMMAND [SECONDS]  run a command inside Android
android_camera.py screen FILE.png  what Android shows
Nothing touches the camera's flash. On the card only files in A5100/ANDROID change."""
import datetime, hashlib, os, re, subprocess, sys, time

P = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, P + "/tools")
import camsh
from android_shell import EMPTY, ENVIRONMENT, INIT

UPPER, QUARTER, SEED = 0xA0000000, 0x08000000, 0x5EED
PICTURE, PICTURE_SIZE = 0xA9800000, 0x02E00000  # as in tools/build_reload.sh
LISTS, LIST_FILES = P + "/build/fullphoto", ("capture.ops", "shutter.ops", "follow.ops", "develop.ops", "back.ops", "table.bin")
ANDROID = "/mnt/A5100/ANDROID"
CARD = "noatime,uid=1023,gid=1023,fmask=0117,dmask=0002"  # Android's group for shared storage may write, apps may only read the names (Names.java)


def say(*a):
    print(time.strftime("%T"), *a, flush=True)


def verdict(good, text):
    say("OK " if good else "BAD", text)
    if not good:
        sys.exit(1)


class Session:
    def __init__(self):
        self.cam = camsh.Camera()

    def run(self, command, seconds=30):
        status, out = self.cam.run(command, seconds)
        if status is None:
            say("NO ANSWER to:", command[:80])
        return out.decode(errors="replace").strip()

    def program(self, *names):
        for name in names:
            with open(f"{P}/build/{name}", "rb") as f:
                data = f.read()
            if self.run(f"md5sum /tmp/{name} 2>/dev/null | cut -c1-32") != hashlib.md5(data).hexdigest():
                self.cam.push(data, f"/tmp/{name}")
                self.run(f"chmod 755 /tmp/{name}")

    def lists(self):
        self.run("mkdir -p /tmp/lists")
        for name in LIST_FILES:
            with open(f"{LISTS}/{name}", "rb") as f:
                self.cam.push(f.read(), "/tmp/lists/" + name)

    def ramtest(self, what, seed=SEED, size=QUARTER):
        parts = " ".join(f"{UPPER + i * QUARTER:#x}" for i in range(4))
        return self.run(f"(for a in {parts}; do /tmp/ramtest {what} $a {size:#x} {seed:#x} & done; wait)", 180)  # in a shell of its own: wait also waits for older jobs, such as the timer of live_takeover.py

    def memory(self):
        """The first check runs right after filling, the second after live view and photos. A check with another number has to fail, or the test says nothing."""
        verdict("a0000000" not in self.run("cat /proc/iomem | grep 'System RAM'"), "this kernel leaves the memory alone")
        self.program("ramtest", "photo")
        self.lists()
        start = time.time()
        say(self.ramtest("fill") or f"filled in {time.time() - start:.0f} s")
        first = self.ramtest("check")
        verdict(first.count(" 0 words changed") == 4, "unchanged at once:\n" + first)
        say(self.run("mkdir -p /tmp/photos; /tmp/photo /tmp/photos 22 5 /tmp/lists; ls -la /tmp/photos; rm -r /tmp/photos", 90))
        second = self.ramtest("check")
        wrong = self.ramtest("check", SEED + 1, 1 << 20)
        verdict(wrong.count("262144 words changed") == 4, "the test sees other contents:\n" + wrong[-300:])
        verdict(self.only_picture(second), "unchanged after live view and photos, except where the hardware puts a photo:\n" + "\n".join(l for l in second.splitlines() if "changed" in l))

    @staticmethod
    def only_picture(report):
        """Is everything unchanged but the block that tools/build_reload.sh leaves out of Linux's memory?"""
        changed = [(int(a, 16), int(b, 16)) for a, b in re.findall(r"words changed, from ([0-9a-f]+) to ([0-9a-f]+)", report)]
        return report.count("words changed") == 4 and all(PICTURE <= a and b < PICTURE + PICTURE_SIZE for a, b in changed)

    def touch(self, seconds="0"):
        self.program("touch")
        say(self.run("/tmp/touch look"))
        out = self.run("/tmp/touch start")
        say(out)
        verdict("->" in out, "the touch panel answers")
        say(self.run(f"/tmp/touch read {max(1, int(float(seconds) * 50))} 20", int(float(seconds)) + 20))

    def kernel(self):
        self.stop()
        self.rest()
        self.cam = None
        good = subprocess.run([P + "/tools/reload.sh"], env={**os.environ, "PAYLOAD": os.environ.get("PAYLOAD", P + "/build/reload/android768.bin")}).returncode == 0
        verdict(good, "the kernel for Android runs")
        self.__init__()
        self.check()

    def gpu(self):
        self.modules("gpu/drm/drm_dma_helper", "gpu/drm/scheduler/gpu-sched", "gpu/drm/sugilite/sugilite")
        verdict("sugilite" in self.run("cat /sys/class/drm/renderD*/device/uevent"), "the driver of the graphics chip")

    def front(self):
        self.modules("input/misc/front-cxd90014")
        verdict(self.run("cat /sys/bus/platform/devices/f2405600.front/lens_supply; cat /sys/bus/platform/devices/f2405600.front/lens_supply").split()[-1:] == ["1"], "the driver of the wheel, the centre and playback buttons and the battery")

    def modules(self, *names):
        folder = P + "/build/modules-android/lib/modules/7.4.0-android/kernel/drivers/"
        for module in names:
            name = os.path.basename(module)
            if name.replace("-", "_") + " " in self.run("cat /proc/modules"):
                continue
            with open(f"{folder}{module}.ko", "rb") as f:
                verdict(self.cam.push(f.read(), f"/tmp/{name}.ko"), f"{name} arrived whole")
            words = os.environ.get(name.replace("-", "_").upper(), "")  # SUGILITE="hurry=0" for example
            if not re.fullmatch(r"(\w+=\w+( |$))*", words):
                raise SystemExit(f"these are no settings of a module: {words}")
            say(self.run(f"insmod /tmp/{name}.ko {words}; rm /tmp/{name}.ko"))

    def clock(self):
        """Android refuses secure connections if the date is wrong."""
        self.run(f"date -u -s '{datetime.datetime.now(datetime.timezone.utc):%Y-%m-%d %H:%M:%S}'")

    def check(self):
        self.clock()
        say(self.run("uname -r -v; free -m; grep 'System RAM' /proc/iomem; grep -E '^N|^H' /proc/bus/input/devices; ls -d /dev/dri/* /dev/mmcblk* /dev/ttyGS*; grep -E 'erofs|binder|exfat' /proc/filesystems"))
        say(self.run("dmesg | grep -iE 'error|fail|warn|bug|oops|i2c|touch|mmc|emulat|cannot' | tail -40"))
        verdict("android" in self.run("uname -r"), "kernel for Android")

    def card(self):
        mounted = self.run("grep ' /mnt ' /proc/mounts")
        if mounted and "uid=1023" not in mounted:
            self.run("umount /mnt")  # mounted by an older version of this program: Android could not write its photos
            mounted = self.run("grep ' /mnt ' /proc/mounts")
        if mounted:
            return
        disk = next((n for n in self.run("ls --color=never /sys/class/block").split() if re.fullmatch(r"mmcblk\d+", n)), None)
        verdict(disk, f"memory card {disk}")
        out = self.run(f"mkdir -p /mnt; p=/dev/{disk}p1; [ -e $p ] || p=/dev/{disk}; mount -t exfat -o {CARD} $p /mnt || mount -t vfat -o {CARD} $p /mnt; mkdir -p {ANDROID}; df -m /mnt | tail -1; ls -la /mnt {ANDROID}; dmesg | grep exFAT-fs | tail -n 1", 60)
        say(out)
        verdict("/mnt " in self.run("cat /proc/mounts"), "card mounted")
        if "not properly unmounted" in out:
            say("NOTE the card was not switched off properly at some time. All works, but let a computer check it (its owner has to want that). Nothing here repairs it")

    def files(self, folder=P + "/build/android/card", *names):
        names = names or ("card.sh", "boot.sh", "watch.sh", "android.prop", "host.erofs", "vendor.erofs", "system.erofs", "gpu.erofs", "wifi.erofs", "sound.erofs")
        self.lens()
        self.card()
        self.program("take")
        for name in names:
            path = f"{folder}/{name}"
            if name in ("boot.sh", "android.prop", "gpu.erofs", "wifi.erofs", "sound.erofs") and not os.path.exists(path):
                continue
            stamp = f"{os.path.getsize(path)} {os.path.getmtime(path):.0f}"
            if self.run(f"cat {ANDROID}/{name}.sent 2>/dev/null") == stamp:
                say(name, "is there already")
                continue
            start = time.time()
            self.run(f"rm -f {ANDROID}/{name}.sent")
            verdict(self.cam.fast(path, f"{ANDROID}/{name}", say), "the camera's checksum is right")
            self.run(f"sync; echo '{stamp}' > {ANDROID}/{name}.sent; sync", 120)
            say(f"OK  {name}: {os.path.getsize(path) >> 20} MB in {time.time() - start:.0f} s")

    def data(self, folder=P + "/build/android/card"):
        self.files(folder, "data.img")

    def lens(self):
        """Starts the camera program, and with it the lens, before anything uses the memory card. A lens that Sony's software or another program left behind only wakes up after its supply has been cut. Three times the whole
        camera froze right after such a cut, each time while the card was read or seconds after it was written. Without the card it never did in more than 12 tries. Why is not known."""
        if self.run("pidof serve"):
            return
        if "front_cxd90014" not in self.run("cat /proc/modules"):
            self.front()
        self.program("serve")
        self.lists()
        still = self.run("old=; n=0; for i in $(seq 60); do new=$(cat /sys/class/block/mmcblk*/stat 2>/dev/null | cut -c1-80); [ \"$new\" = \"$old\" ] && n=$((n + 1)) || n=0; old=$new; [ $n = 10 ] && echo still && break; sleep 1; done", 75)
        verdict("still" in still, "nothing has used the memory card for ten seconds")
        if os.environ.get("LENS_LOG"):  # somebody listens on the second line: the kernel's log goes there, and the last of it is not lost if the camera stands still
            self.run("stty raw -echo < /dev/ttyGS1; (setsid timeout 90 cat /proc/kmsg > /dev/ttyGS1 2>/dev/null < /dev/null &)")
        self.run(f"(setsid /tmp/serve /tmp/lists {os.environ.get('SERVE', '')} > /tmp/serve.log 2>&1 < /dev/null &); sleep 1")
        # The first minute of its log goes into the kernel's log, too: mach/recorder.c keeps that for the time after a stop
        self.run("echo on > /proc/sys/kernel/printk_devkmsg; (setsid sh -c 'timeout 60 tail -f -n +1 /tmp/serve.log | while read -r l; do echo \"serve: $l\"; done > /dev/kmsg' > /dev/null 2>&1 < /dev/null &)")
        say(self.run("cat /tmp/serve.log; ls -la /dev/a5100"))
        verdict(self.run("pidof serve"), "the camera program runs")
        state = self.run("for i in $(seq 30); do grep -qE 'lens: state (0|12|13) ' /tmp/serve.log && break; sleep 0.5; done; sleep 0.5; grep 'lens: state' /tmp/serve.log", 25)
        say(state)
        verdict(state, "the lens has been asked")

    def start(self, *words):
        loaded = self.run("cat /proc/modules")
        for module, load in (("sugilite", self.gpu), ("front_cxd90014", self.front)):
            if module not in loaded:
                load()
        self.lens()
        self.card()
        self.clock()
        zone = os.path.realpath("/etc/localtime").partition("/zoneinfo/")[2]  # that of this computer. Android begins with UTC
        if re.fullmatch(r"[A-Za-z0-9_+/-]+", zone):
            words += (f"a.zone={zone}",)
        self.run(f"(setsid sh {ANDROID}/card.sh {ANDROID} a.zram=400 {' '.join(words)} > /tmp/android.log 2>&1 < /dev/null &)")
        for _ in range(8):
            time.sleep(5)
            say(self.run("tail -n 2 /tmp/android.log"))

    def stop(self):
        init = self.run(f"echo {INIT}")
        if init:
            self.inside("setprop ctl.stop zygote; sleep 3; sync", 40)
            self.run(f"kill -9 {init}; killall -q weston seatd udevd; sleep 2", 20)
        # what is left of the start scripts lives in the mount namespace that has the card's files
        self.run(EMPTY + "; cd /; sync; umount /mnt; sync", 60)
        left = self.run("cat /sys/block/loop*/loop/backing_file 2>/dev/null; grep ' /mnt ' /proc/mounts")
        verdict(not left, "Android has stopped and the card is free" + ("" if not left else ": " + left))

    def rest(self):
        """Ends the camera program, which puts the lens to sleep. Only a new kernel or a new camera program needs that. When Android starts again the program stays, because a lens that it leaves awake may
        need its supply cut at the next start, and the camera froze after such cuts (see lens)."""
        if self.run("pidof serve"):
            self.run("killall serve; for i in $(seq 100); do pidof serve > /dev/null || break; sleep 0.2; done; killall -q -9 serve", 30)
            say(self.run("grep 'the lens' /tmp/serve.log | tail -n 1"))

    def log(self):
        say(self.run("tail -n 30 /tmp/android.log; tail -n 8 /tmp/serve.log; dmesg | tail -n 15; df -m /mnt | tail -1"))

    def inside(self, command, seconds=30, user=0):
        """Runs a command in Android. am and settings do not work as root: they need user=2000, the shell."""
        quoted = command.replace("'", "'\\''")
        return self.run(f"nsenter -t {INIT} -r -m -p -i -u -S {user} -G {user} /system/bin/sh -c '{ENVIRONMENT} {quoted}'", seconds)

    def install(self, path):
        with open(path, "rb") as f:
            verdict(self.cam.push(f.read(), "/tmp/new.apk"), "the app arrived whole")
        self.run(f"cp /tmp/new.apk /proc/$(echo {INIT})/root/data/local/tmp/new.apk; rm /tmp/new.apk; chmod 644 /proc/$(echo {INIT})/root/data/local/tmp/new.apk")
        out = self.inside("pm install -r -g /data/local/tmp/new.apk; rm /data/local/tmp/new.apk", 120, 2000)
        verdict("Success" in out, "installed" if "Success" in out else out)

    def screen(self, path):
        say(self.inside("screencap -p /data/local/tmp/screen.png", 60))
        with open(path, "wb") as f:
            f.write(self.cam.pull(self.run(f"echo /proc/{INIT}/root/data/local/tmp/screen.png")))


if __name__ == "__main__":
    if len(sys.argv) < 2 or sys.argv[1] not in ("memory", "touch", "kernel", "gpu", "front", "lens", "check", "files", "data", "start", "stop", "rest", "log", "in", "install", "screen"):
        sys.exit(__doc__)
    if sys.argv[1] == "in":
        sys.exit(print(Session().inside(sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 30)))
    getattr(Session(), sys.argv[1])(*sys.argv[2:])
