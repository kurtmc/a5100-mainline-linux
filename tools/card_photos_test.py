#!/usr/bin/env python3
"""Do photos of the camera app arrive on the memory card where computers and Sony's software look for them? In the emulated machine, with a card like one that was in the camera with Sony's software.

card_photos_test.py NAME START [CASE ..]   NAME: the machine. START: a command that starts it with the card $DISK and returns when Android is up. The files for the card are those in build/android/card
  photos   a photo taken before Android's photo collection is there is not lost. Photos get the numbers after the highest one on the card, and a deleted number does not come back. The machine is killed while photos are written, and all is read from the card: what was finished before is whole
  after    on the same card, without a repair: Android starts, says that the card was not switched off properly, the numbers go on, and the photo collection has all photos. "Photos to Card" in the menu copies those
           there that are in Android's own memory. Then the machine is switched off as the camera
Each case starts the machine, that takes 2 to 10 minutes."""
import hashlib, io, os, random, re, shlex, subprocess, sys, time
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_shell as a, camera_app_test, exfat_image

P = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = "local.a5100.camera"
KEY = "input keyevent KEYCODE_"


def picture(n):
    b = io.BytesIO()
    Image.effect_noise((900, 600), 20 + n).save(b, "JPEG")
    return b.getvalue()


# As Sony's software leaves a card, and a folder of another camera
OLD = {"DCIM/100MSDCF/DSC09998.JPG": picture(1), "DCIM/101MSDCF/DSC01200.JPG": picture(2), "DCIM/101MSDCF/DSC01234.JPG": picture(3), "DCIM/101MSDCF/DSC01233.ARW": random.Random(1).randbytes(70000), "DCIM/102CANON/IMG_0099.JPG": picture(4),
       "PRIVATE/SONY/SONYCARD.IND": random.Random(2).randbytes(5000), "MP_ROOT/100ANV01/MAH00007.MP4": random.Random(3).randbytes(90000), "notes.txt": b"mine\n"}


class Test:
    def __init__(self, name, start):
        self.name, self.command, self.disk, self.good = name, start, f"{P}/build/{name}-card.img", True
        self.m = camera_app_test.Machine(name)
        self.log = f"{P}/build/android/{name}.log"

    def check(self, what, good, more=""):
        self.good &= bool(good)
        print("good" if good else "BAD ", what, "" if good else more, flush=True)

    def card(self):
        """A new card with Android and the old files."""
        make = lambda *a: subprocess.run([sys.executable, P + "/tools/exfat_image.py", self.disk, *a], check=True)
        if os.path.exists(self.disk):
            os.remove(self.disk)
        make("new", "6G")
        make("put", P + "/build/android/card", "A5100/ANDROID")
        for path, data in OLD.items():
            with open(P + "/build/old", "wb") as f:
                f.write(data)
            make("put", P + "/build/old", path)
        os.remove(P + "/build/old")

    def start(self):
        subprocess.run(shlex.split(self.command), env={**os.environ, "DISK": self.disk}, check=True, stdout=subprocess.DEVNULL)
        self.m.shell("settings put system screen_off_timeout 1800000")
        # Without these words from zygote's environment "content" ends without a word, and only root can read them there
        self.words = "export " + " ".join(re.findall(r"^(?:ANDROID|BOOT|DEX|SYSTEM|STAND)\w*=\S*$", self.m.android("env"), re.M)) + "; "
        self.m.android(f"pm grant {APP} android.permission.CAMERA; pm grant {APP} android.permission.READ_MEDIA_IMAGES")
        self.app()

    def app(self):
        """Starts the camera app. Small photos: large ones take the machine a minute."""
        self.m.first(powerSave=0, size=1)

    def off(self, properly=True):
        """Properly: as android_camera.py stop does it. Else: the battery falls out."""
        if properly:
            self.m.android("setprop ctl.stop zygote; sleep 3; sync", 40)
            left = a.shell(self.name + "-start", f"kill -9 {a.INIT}; sleep 2; for p in /proc/[0-9]*; do [ \"$(readlink $p/ns/mnt)\" = \"$(readlink /proc/self/ns/mnt)\" ] || kill -9 ${{p#/proc/}}; done 2> /dev/null; cd /; sync; for i in $(seq 60); do sleep 1; umount /mnt 2> /dev/null && break; done; sync; echo LEFT; grep ' /mnt ' /proc/mounts; cat /sys/block/loop*/loop/backing_file 2> /dev/null; echo", 120)[1]
            self.check("Android lets go of the card", not left.split("LEFT")[-1].strip(), left)
        subprocess.run(["pkill", "-9", "-f", f"file={self.disk},format=raw"])
        time.sleep(2)

    def said(self):
        """What the app has written into Android's log."""
        return self.m.android("logcat -d -v raw -s a5100", 60)

    def saved(self):
        """The photos that the app has saved, and those of them that it brought onto the card for good. Address -> bytes"""
        t = self.said()
        sizes = {u: int(n) for n, u in re.findall(r"saved (\d+) bytes as (content://\S+)", t)}
        return sizes, [u for u in re.findall(r"on the card after \d+ ms: (content://\S+)", t) if u in sizes]

    def shoot(self, n):
        """n more photos, each after the one before is on the card."""
        for _ in range(n):
            before = len(self.saved()[1])
            self.m.shell(KEY + "CAMERA")
            stop = time.time() + 120
            while len(self.saved()[1]) == before and time.time() < stop:
                time.sleep(0.5)
            if len(self.saved()[1]) == before:
                self.check("a press makes a photo within two minutes", False, f"{self.m.look()}\n{self.m.android('logcat -d -v time -s a5100 a5100-camera MediaProvider ModernMediaScanner ActivityManager | tail -60')}")

    def collection(self):
        """Android's photo collection: name -> address"""
        t = self.m.shell(self.words + "content query --uri content://media/external/images/media --projection _id:relative_path:_display_name", 60)
        return {path + name: f"content://media/external/images/media/{i}" for i, path, name in re.findall(r"_id=(\d+), relative_path=([^,]+), _display_name=(\S+)", t)}

    def files(self):
        """All that is on the card, with the machine off. The files of Android's folder without their contents."""
        c = exfat_image.Card(self.disk)
        return {path: None if path.startswith("A5100/") else c.content(f) for path, f in c.walk() if not f["folder"]}

    def old(self, files):
        self.check("the files that were on the card before are the same", all(files.get(p) == d for p, d in OLD.items()), [p for p, d in OLD.items() if files.get(p) != d])
        new = [p for p in files if p not in OLD and not p.startswith("A5100/")]
        ours = [p for p in new if re.fullmatch(r"DCIM/101MSDCF/(DSC\d{5}\.JPG|\.pending-\d+-DSC\d{5}\.JPG)", p)]
        self.check("nothing else appeared on the card", len(ours) == len(new), sorted(set(new) - set(ours)))
        r = subprocess.run(["exfatfsck", "-n", self.disk], capture_output=True, text=True)
        self.check("a computer's check finds nothing wrong", "No errors found" in r.stdout, r.stdout + r.stderr)

    @staticmethod
    def whole(data):
        try:
            Image.open(io.BytesIO(data)).load()
            return data[-2:] == b"\xff\xd9"
        except OSError:
            return False

    def ours(self, files):
        return {p for p in files if re.fullmatch(r"DCIM/101MSDCF/DSC\d{5}\.JPG", p) and p not in OLD}

    def photos(self):
        self.card()
        self.start()
        self.m.android("sm unmount 'emulated;0'; sleep 1")  # as if Android were not ready yet
        self.m.shell(KEY + "CAMERA; sleep 10", 40)
        early = len(self.saved()[0])
        self.m.android("sm mount 'emulated;0'", 60)
        stop = time.time() + 120
        while not self.saved()[1] and time.time() < stop:
            time.sleep(0.5)
        self.check("a photo waits until Android's photo collection is there", early == 0 and len(self.saved()[1]) == 1, self.said()[-900:])
        self.shoot(1)
        # The newest. "on the card" can come in another order
        self.m.shell(f"{self.words}content delete --uri {max(self.saved()[0], key=lambda u: int(u.split('/')[-1]))}", 60)
        self.app()
        self.shoot(1)
        sums = {n: self.m.android(f"md5sum /data/media/0/DCIM/Card/101MSDCF/{n} | cut -c1-32").split()[-1] for n in ("DSC01235.JPG", "DSC01237.JPG")}
        before = now = len(self.saved()[0])
        self.m.shell(KEY + "CAMERA; sleep 1; " + KEY + "CAMERA", 10)
        stop = time.time() + 150
        while time.time() < stop and now == before:  # the app is writing the next one, or has just done it
            sizes, safe = self.saved()
            now = len(sizes)
        self.off(properly=False)
        files = self.files()
        for n, sum in sums.items():
            data = files.get("DCIM/101MSDCF/" + n, b"")
            self.check(f"DCIM/101MSDCF/{n}: {len(data)} bytes, whole and the same as in Android", self.whole(data) and hashlib.md5(data).hexdigest() == sum, sum)
        self.check("the number of the deleted photo did not come back", "DCIM/101MSDCF/DSC01236.JPG" not in files)
        cut = sorted(self.ours(files) - {"DCIM/101MSDCF/" + n for n in sums})
        whole = [p for p in cut if self.whole(files[p])]
        print(f"     Of the last photos the app saved {now - before}. {len(cut)} are on the card, {len(whole)} of them whole. Leftovers: {[p for p in files if '.pending' in p]}")
        self.check("every photo that was on the card for good is whole", len(whole) >= len(safe) - before, cut)
        self.check("the card is marked as not switched off properly", exfat_image.Card(self.disk).flags & 2)
        self.old(files)

    def after(self):
        before = {p: d for p, d in self.files().items() if p in self.ours([p])}
        last = int(max(before)[-9:-4])
        self.start()
        self.check("the start says that the card was not switched off properly", "NOTE: the card was not switched off properly" in open(self.log, errors="replace").read())
        self.shoot(1)
        copied = self.copy(last + 2)
        new = {f"DCIM/101MSDCF/DSC{last + 1:05}.JPG", *copied}
        want = {p.replace("DCIM/", "DCIM/Card/") for p in [*before, *OLD, *new] if p.endswith("JPG")}
        there, stop = set(), time.time() + 240  # Android looks through the card when it has nothing else to do
        while time.time() < stop and not want <= there:
            there |= set(self.collection())  # it can be empty when the machine is slow
        self.check("the photo collection has every photo", want <= there, sorted(want - there))
        self.off()
        files = self.files()
        self.check("the numbers go on", self.ours(files) - set(before) == new and all(self.whole(files[p]) for p in new), sorted(self.ours(files) - set(before)))
        self.check("the copies on the card are the same", all(hashlib.md5(files.get(p, b"")).hexdigest() == sum for p, sum in copied.items()))
        self.check("the photos from before are the same", all(files.get(p) == d for p, d in before.items()))
        self.check("the card's mark stays until a computer has looked at it", exfat_image.Card(self.disk).flags & 2)
        self.old(files)

    def copy(self, number):
        """Photos in Android's own memory come onto the card with "Photos to Card" of the menu. Without the card's folder new photos go there, that makes two from this number on. Returns what has to be on the card then."""
        name = lambda i: f"DSC{number + i:05}.JPG"
        inside, copies = {"inside-" + name(0), "inside-" + name(1)}, {name(2), name(3)}
        ls = lambda: set(re.findall(r"(?:inside-)?DSC\d{5}\.JPG", self.m.android("ls /data/media/0/DCIM/Card/101MSDCF; ls /data/media/0/DCIM/Camera | sed s/^/inside-/")))
        gone = self.m.android("umount /data/a5100/card; umount /mnt_extra/data/a5100/card; rmdir /data/a5100/card && echo gone")  # it is mounted in two places, and rmdir refuses as long as one is left
        self.check("the card's folder is gone", "gone" in gone, gone)
        self.shoot(2)
        self.m.android("mkdir /data/a5100/card && mount -o bind /data/media/0/DCIM/Card /data/a5100/card")
        before = ls()
        self.check("without the card photos go into Android's own memory", inside <= before, before)
        sums = [self.m.android(f"md5sum /data/media/0/DCIM/Camera/{name(i)} | cut -c1-32").split()[-1] for i in (0, 1)]
        self.check("the menu has a way to it", not self.m.after(["MENU", "DPAD_LEFT"], {"open": "MENU Setup 2, Wi-Fi"}, 30) and not self.m.after(["DPAD_DOWN"] * 3, {"open": "MENU Setup 2, Photos to Card"}, 30), self.m.look().get("open"))
        for button, open_it in ("Copy", KEY + "DPAD_CENTER"), ("OK", f"am force-stop {APP}; am start -W -n {APP}/.ToCardActivity"):  # the second time there is nothing to copy
            self.m.shell(open_it)
            stop = time.time() + 60
            while time.time() < stop and "ToCard" not in self.m.shell("dumpsys window displays | grep mCurrentFocus"):
                time.sleep(1)
            time.sleep(3)
            now = ls()
            self.check("nothing happens before the answer", now == before | (copies if button == "OK" else set()), now)
            self.screen(button)
            self.m.shell(KEY + "DPAD_CENTER")  # the first button is marked
            stop = time.time() + 90
            while time.time() < stop and "2 of 2 photos were copied." not in self.said():
                time.sleep(1)
            time.sleep(3)
            now = ls()
            self.check(f"{button}: the card has them once, and Android still has its own", now == before | copies, now)
        return {"DCIM/101MSDCF/" + name(2 + i): sums[i] for i in (0, 1)}

    def screen(self, what):
        """The screen as build/NAME-WHAT.png, for a look at it."""
        subprocess.run([sys.executable, P + "/tools/android_shell.py", self.name, "screen", f"{P}/build/{self.name}-{what}.png"])


if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    t = Test(sys.argv[1], sys.argv[2])
    for case in sys.argv[3:] or ["photos", "after"]:
        print(case, flush=True)
        try:
            getattr(t, case)()
        finally:
            subprocess.run(["pkill", "-9", "-f", f"file={t.disk},format=raw"])
    sys.exit(not t.good)
