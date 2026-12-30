#!/usr/bin/env python3
"""Do photos of the camera app arrive on the memory card where computers and Sony's software look for them? In the emulated machine, with a card like one that was in the camera with Sony's software.

card_photos_test.py NAME START [CASE ..]   NAME: the machine. START: a command that starts it with the card $DISK and returns when Android is up. The files for the card are those in build/android/card
  photos   photos get the numbers after the highest one on the card, and a deleted number does not come back. All of it is read from the card with the machine off
  cut      on the same card: the machine is killed while photos are written. What was finished before is whole
  after    on the same card, without a repair: Android starts, says that the card was not switched off properly, shows all photos, and the numbers go on
  move     photos in Android's own memory come onto the card when somebody presses "Move"
Each case starts the machine, that takes 2 to 5 minutes. "cut" and "after" need the card that the case before them left."""
import hashlib, io, os, re, shlex, subprocess, sys, time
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
OLD = {"DCIM/100MSDCF/DSC09998.JPG": picture(1), "DCIM/101MSDCF/DSC01200.JPG": picture(2), "DCIM/101MSDCF/DSC01234.JPG": picture(3), "DCIM/101MSDCF/DSC01233.ARW": os.urandom(70000), "DCIM/102CANON/IMG_0099.JPG": picture(4),
       "PRIVATE/SONY/SONYCARD.IND": os.urandom(5000), "MP_ROOT/100ANV01/MAH00007.MP4": os.urandom(90000), "notes.txt": b"mine\n"}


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
        self.m.shell(f"input keyevent KEYCODE_WAKEUP; am start -W -n {APP}/.CameraActivity; sleep 3")

    def off(self, properly=True):
        """Properly: as android_camera.py stop does it. Else: the battery falls out."""
        if properly:
            self.m.android("setprop ctl.stop zygote; sleep 3; sync", 40)
            a.shell(self.name + "-start", f"kill -9 {a.INIT}; sleep 2; for p in /proc/[0-9]*; do [ \"$(readlink $p/ns/mnt)\" = \"$(readlink /proc/self/ns/mnt)\" ] || kill -9 ${{p#/proc/}}; done; sleep 1; cd /; sync; umount /mnt; sync", 60)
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
            stop = time.time() + 60
            while len(self.saved()[1]) == before and time.time() < stop:
                time.sleep(0.5)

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
        self.check("a computer's check finds nothing wrong", r.returncode == 0 and "No errors found" in r.stdout, r.stdout + r.stderr)

    @staticmethod
    def whole(data):
        try:
            Image.open(io.BytesIO(data)).load()
            return data[-2:] == b"\xff\xd9"
        except OSError:
            return False

    def photos(self):
        self.card()
        self.start()
        self.shoot(3)
        there = self.collection()
        sums = {n: self.m.android(f"md5sum /data/media/0/DCIM/Card/101MSDCF/{n} | cut -c1-32").strip() for n in ("DSC01235.JPG", "DSC01236.JPG", "DSC01237.JPG")}
        self.check("the photo collection has them and the old ones", {"DCIM/Card/101MSDCF/DSC01235.JPG", "DCIM/Card/101MSDCF/DSC01237.JPG", "DCIM/Card/101MSDCF/DSC01234.JPG", "DCIM/Card/100MSDCF/DSC09998.JPG"} <= set(there), there)
        self.m.shell(f"{self.words}content delete --uri {there.get('DCIM/Card/101MSDCF/DSC01237.JPG')}; am force-stop {APP}; am start -W -n {APP}/.CameraActivity; sleep 3")
        self.shoot(1)
        sums["DSC01238.JPG"] = self.m.android("md5sum /data/media/0/DCIM/Card/101MSDCF/DSC01238.JPG | cut -c1-32").strip()
        self.off()
        files = self.files()
        for n in ("DSC01235.JPG", "DSC01236.JPG", "DSC01238.JPG"):
            data = files.get("DCIM/101MSDCF/" + n, b"")
            self.check(f"DCIM/101MSDCF/{n}: {len(data)} bytes, whole and the same as in Android", self.whole(data) and hashlib.md5(data).hexdigest() == sums[n], sums[n])
        self.check("the number of the deleted photo did not come back", "DCIM/101MSDCF/DSC01237.JPG" not in files, "it is there")
        self.check("the card is clean", not exfat_image.Card(self.disk).flags & 2)
        self.old(files)

    def cut(self):
        self.start()
        self.shoot(2)
        sizes, safe = before = self.saved()
        self.m.shell(KEY + "CAMERA; sleep 1; " + KEY + "CAMERA", 10)
        stop = time.time() + 90
        while time.time() < stop and sizes == before[0]:  # the app is writing the next one, or has just done it
            sizes, safe = self.saved()
        self.off(properly=False)
        files = self.files()
        found = {p: d for p, d in files.items() if re.fullmatch(r"DCIM/101MSDCF/DSC\d{5}\.JPG", p) and p not in OLD}
        good = [p for p, d in found.items() if self.whole(d)]
        print(f"     the app saved {len(sizes)}, {len(safe)} of them were on the card for good. Whole on the card: {len(good) - 3} of {len(found) - 3} new ones. Leftovers: {[p for p in files if '.pending' in p]}")
        self.check("every photo that was on the card for good is whole", len(good) >= 3 + len(safe), sorted(found))
        self.check("the card is marked as not switched off properly", exfat_image.Card(self.disk).flags & 2)
        with open(P + "/build/last", "w") as f:
            f.write(max(found)[-9:-4])

    def after(self):
        last = int(open(P + "/build/last").read())
        before = {p for p in self.files() if re.fullmatch(r"DCIM/101MSDCF/DSC\d{5}\.JPG", p)}
        self.start()
        self.check("the start says that the card was not switched off properly", "NOTE: the card was not switched off properly" in open(self.log, errors="replace").read())
        self.shoot(1)
        there = self.collection()
        self.check("the photo collection has every photo", {p.replace("DCIM/", "DCIM/Card/") for p in before} <= set(there), there)
        self.off()
        files = self.files()
        new = [p for p in files if re.fullmatch(r"DCIM/101MSDCF/DSC\d{5}\.JPG", p) and p not in before]
        self.check("the numbers go on", len(new) == 1 and int(new[0][-9:-4]) > last and self.whole(files[new[0]]), (last, new))
        self.check("all photos from before are whole", all(self.whole(files[p]) for p in before))
        self.check("the files that were on the card before are the same", all(files.get(p) == d for p, d in OLD.items()))

    def move(self):
        """Without the card's folder photos go where they went before. That makes some to move."""
        self.card()
        self.start()
        self.m.shell(f"am force-stop {APP}")
        self.m.android("umount /data/a5100/card && rmdir /data/a5100/card")
        self.m.shell(f"am start -W -n {APP}/.CameraActivity; sleep 3")
        self.shoot(2)
        inside = sorted(p for p in self.collection() if p.startswith("DCIM/Camera/"))
        self.check("without the card photos go into Android's own memory", len(inside) == 2, self.collection())
        self.m.shell(f"am force-stop {APP}")
        self.m.android("mkdir /data/a5100/card && mount -o bind /data/media/0/DCIM/Card /data/a5100/card")
        sums = self.m.android("cd /data/media/0/DCIM/Camera; md5sum *.JPG | cut -c1-32").split()
        self.m.shell(f"am start -W -n {APP}/.ToCardActivity; sleep 5")
        self.check("nothing happens before the answer", len(self.collection()) == 2 + 5, self.collection())
        for keys, left, what in ((MOVE_KEYS["Copy"], 2, "copied"), (MOVE_KEYS["Move"], 0, "moved")):
            self.m.shell(f"am force-stop {APP}; am start -W -n {APP}/.ToCardActivity; sleep 5; " + "; ".join(KEY + k for k in keys))
            stop = time.time() + 90
            while time.time() < stop and f"2 of 2 photos were {what}." not in self.said():
                time.sleep(1)
            there = self.collection()
            self.check(f"{what}: the card has them once", len([p for p in there if p.startswith("DCIM/Card/101MSDCF/")]) == 2 + 2 and len([p for p in there if p.startswith("DCIM/Camera/")]) == left, there)
        self.off()
        files = self.files()
        new = sorted(p for p in files if re.fullmatch(r"DCIM/101MSDCF/DSC\d{5}\.JPG", p) and p not in OLD)
        self.check("the copies on the card are the same", [hashlib.md5(files[p]).hexdigest() for p in new] == sums, (new, sums))
        self.old(files)


MOVE_KEYS = {"Copy": ["TAB", "TAB", "TAB", "DPAD_CENTER"], "Move": ["TAB", "DPAD_CENTER"]}

if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    t = Test(sys.argv[1], sys.argv[2])
    for case in sys.argv[3:] or ["photos", "cut", "after"]:
        print(case, flush=True)
        try:
            getattr(t, case)()
        finally:
            subprocess.run(["pkill", "-9", "-f", f"file={t.disk},format=raw"])
    sys.exit(not t.good)
