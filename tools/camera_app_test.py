#!/usr/bin/env python3
"""Works the camera app in the emulator with its buttons, and compares what the stand-in for the camera (mainline/android/camera/stand_in.c) prints for each photo with what was set.

camera_app_test.py NAME [CASE ..]    NAME: the machine of android_card.sh try, started with a.camera=test. The app starts from its first settings for each case, so the cases do not depend on each other.
The case "closer" turns the wheel and presses the centre button with focus by hand, and wants to see the magnifier come and go. The case "peaking" takes no photo. It looks at the screen: focus peaking has to mark the edges of live view with the distance right, and nothing with it wrong.
The case "dmf" holds the shutter button half way with mainline/initramfs/press.c, which "input keyevent" cannot do, and turns the wheel meanwhile."""
import base64, os, re, subprocess, sys, tempfile, time
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_shell as a

APP = "local.a5100.camera"
# After Menu: the settings in the order of the app's list, and the modes in which each counts. M with ISO Auto.
ORDER = [
    ("mode", "Auto P A S M"),
    ("time", "S M"),
    ("aperture", "A M"),
    ("iso", "P A S M"),
    ("brighter", "P A S M"),
    ("drive", "Auto P A S M"),
    ("focus", "Auto P A S M"),
    ("area", "Auto P A S M"),
    ("early", "Auto P A S M"),
    ("faces", "Auto P A S M"),
    ("lockOn", "Auto P A S M"),
    ("metering", "P A S M"),
    ("white", "P A S M"),
    ("flash", "Auto P A S M"),
    ("info", "Auto P A S M"),
    ("grid", "Auto P A S M"),
    ("shape", "Auto P A S M"),
    ("size", "Auto P A S M"),
    ("quality", "Auto P A S M"),
]
AF_A, AF_C, DMF, MF = 1, 2, 3, 4  # steps from AF-S on
MENU = {mode: [name for name, modes in ORDER if mode in modes.split()] for mode in ("Auto", "P", "A", "S", "M")}


def pick(mode, **steps):
    """Keys that go through the menu: a mode, then so many steps right (or left, below 0) for each setting."""
    keys = ["MENU"] + {"P": [], "Auto": ["DPAD_LEFT"], "A": ["DPAD_RIGHT"], "S": ["DPAD_RIGHT"] * 2, "M": ["DPAD_RIGHT"] * 3}[mode]
    at = 0
    for name, by in steps.items():
        to = MENU[mode].index(name)
        keys += ["DPAD_DOWN" if to > at else "DPAD_UP"] * abs(to - at) + ["DPAD_RIGHT" if by > 0 else "DPAD_LEFT"] * abs(by)
        at = to
    return keys + ["MENU"]


def photo(us=None, iso=None, f=None, off=None, white=0, flash=0, quality=95, distance=None, lines=None, half=0, x=None, y=None):
    return dict(us=us, iso=iso, f=f, off=off, white=white, flash=flash, quality=quality, distance=distance, lines=lines, half=half, x=x, y=y)


# The scene needs 8000 us at f/1 and ISO 100: 1/50 s at f/3.5 and ISO 500 (f/3.5 is 3.56 in exact thirds of a stop). Case: keys, what each photo must be
CASES = {
    "first": ([], [photo(20005, 510, 350, 0, distance=1000)]),
    "auto": (pick("Auto"), [photo(20005, 510, 350, 0)]),
    "iso": (["DPAD_RIGHT"] + ["DPAD_RIGHT"] * 3 + ["BACK"], [photo(63488, 160, 350, 0)]),  # the button on the right opens the ISO dial, three more steps turn it to 160
    "brighter": (["DPAD_DOWN"] + ["DPAD_RIGHT"] * 3 + ["BACK"], [photo(20005, 1010, 350, 3)]),
    "darker": (["DPAD_DOWN"] + ["DPAD_LEFT"] * 4 + ["BACK"], [photo(20005, 200, 350, -4)]),
    "aperture": (pick("A", aperture=2), [photo(25200, 1600, 710, 0)]),  # from f/5.6 on
    "wheel": (pick("A") + ["NAVIGATE_NEXT"] * 3 + ["BACK"], [photo(32000, 1600, 800, 0)]),
    "time": (pick("S", time=3), [photo(7808, 1300, 350, 0)]),  # from 1/60 on
    "long": (pick("S", time=-6), [photo(62500, 160, 350, 0)]),
    "manual": (pick("M", time=6, aperture=0, iso=1), [photo(3906, 100, 560, -18)]),
    "shift": (["NAVIGATE_NEXT"] * 3, [photo(20005, None, 500, 0)]),
    "bracket": (pick("P", drive=6), [photo(20005, 510, 350, 0), photo(20005, 250, 350, -3), photo(20005, 1010, 350, 3)]),
    "timer": (pick("P", drive=3), [photo(20005, 510, 350, 0)]),
    "daylight": (pick("P", white=1), [photo(20005, 510, 350, 0, white=5200)]),
    "flash": (pick("P", flash=2), [photo(20005, None, 350, flash=2)]),
    "end": (["NAVIGATE_PREVIOUS"] * 3 + ["NAVIGATE_NEXT"], [photo(20005, None, 400, 0)]),  # f/3.5 is the widest: clicks beyond it must not count
    "wide": (pick("P", shape=1), [photo(20005, 510, 350, 0, lines=3376)]),
    "small": (pick("P", size=1, quality=1), [photo(20005, 510, 350, 0, quality=85, half=1)]),
    "touch": (["TAP 100 300"], [photo(20005, None, 350, 0, lines=0, x=156, y=833)]),  # comes back in thousandths of live view, by way of Android's pixels of the photo
    "far": (pick("P", focus=MF) + ["NAVIGATE_PREVIOUS"] * 4 + ["BACK"], [photo(20005, 510, 350, 0, distance=800)]),
}

# What the camera is told about the focus. Case: keys, what has to be true of the photo's line "photo N focus: .."
FOCUS = {
    "focus": ([], dict(mode=0, size=0, on=0, early=1)),
    "early": (pick("P", early=-1), dict(mode=0, early=0)),
    "af-c": (pick("P", focus=AF_C), dict(mode=1, on=1, early=0)),
    "center": (pick("P", area=2), dict(x=500, y=500, size=180, high=320)),
    "zone": (pick("P", area=1) + ["DPAD_CENTER", "DPAD_RIGHT", "DPAD_DOWN", "DPAD_LEFT", "DPAD_LEFT"], dict(x=167, y=833, size=333, high=333)),  # from the middle to the lower left
    "spot": (pick("P", area=4) + ["DPAD_CENTER"] + ["DPAD_RIGHT"] * 4 + ["DPAD_DOWN"] * 2 + ["NAVIGATE_NEXT"], dict(x=600, y=576, size=150, high=266)),
    "corner": (pick("P", area=3) + ["DPAD_CENTER"] + ["DPAD_RIGHT"] * 25 + ["DPAD_DOWN"] * 15, dict(x=970, y=947, size=60, high=106)),  # as far as it goes
}
OTHERS = ["closer", "peaking", "dmf", "af-s", "af-a", "face", "lock"]  # functions of Machine


def near(got, want):
    return want is None or abs(got - want) <= max(abs(want) * 0.03, 0)


class Machine:
    def __init__(self, name):
        self.name = name

    def android(self, command, seconds=30):
        quoted = command.replace("'", "'\\''")
        return a.shell(self.name, f"nsenter -t {a.INIT} -r -m -p -i -u /system/bin/sh -c '{a.ENVIRONMENT} {quoted}'", seconds)[1]

    def shell(self, command, seconds=30):
        quoted = command.replace("'", "'\\''")
        return a.shell(self.name, f"nsenter -t {a.INIT} -r -m -p -i -u -S 2000 -G 2000 /system/bin/sh -c '{a.ENVIRONMENT} {quoted}'", seconds)[1]

    def printed(self):
        text = open(f"{a.ROOT}/{self.name}.log", errors="replace").read()
        return [dict(zip("us iso f off white flash quality distance lines half x y".split(), map(int, m))) for m in
                re.findall(r"photo \d+: (\d+) us, ISO (\d+), f/(\d+), (-?\d+) thirds off, white (\d+), flash (\d+), quality (\d+), distance (\d+), lines (\d+), half (\d+), focus at (\d+) (\d+)", text)]

    def start(self, keys):
        self.shell(f"am force-stop {APP}")  # as root this does nothing, and says nothing
        self.android(f"rm -f /data/data/{APP}/shared_prefs/settings.xml")
        self.shell(f"input keyevent KEYCODE_WAKEUP; am start -W -n {APP}/.CameraActivity > /dev/null; sleep 2.5; input keyevent {' '.join('KEYCODE_' + k for k in keys)}")

    def red(self):
        """How many points of live view have the colour of peaking, in the grey half of the picture. The other half has a red bar."""
        time.sleep(1.5)
        with tempfile.TemporaryDirectory() as t:
            subprocess.run([sys.executable, f"{os.path.dirname(os.path.abspath(__file__))}/android_shell.py", self.name, "screen", f"{t}/s.png"], timeout=30, check=True, stdout=subprocess.DEVNULL)
            return sum(p == (255, 0, 0) for p in Image.open(f"{t}/s.png").convert("RGB").crop((0, 60, 540, 175)).get_flattened_data())

    def peaking(self):
        """The screen of the emulator is up to ten seconds late, so this waits for what has to come. The bar whose edges count is not always in sight, so nothing marked has to be seen three times."""
        self.start(pick("P", focus=MF))
        stop, right, wrong = time.time() + 20, 0, [1]
        while time.time() < stop and right <= 100:
            right = self.red()
        self.shell("input keyevent " + " ".join(["KEYCODE_NAVIGATE_PREVIOUS"] * 10 + ["KEYCODE_BACK"]))  # half a dioptre away
        stop = time.time() + 25
        while time.time() < stop and any(wrong[-3:]):
            wrong.append(self.red())
        good = right > 100 and not any(wrong[-3:])
        print("good" if good else "BAD ", "peaking", f"{right} points marked with the right distance, then {wrong[1:]}", flush=True)
        return good

    def closer(self):
        look = lambda: re.findall(r"closer (\d+ at \d+ \d+)", open(f"{a.ROOT}/{self.name}.log", errors="replace").read())
        before = len(look())
        self.start(pick("P", focus=MF) + ["NAVIGATE_NEXT"])  # two times larger, and back after 2 s
        time.sleep(6)
        self.shell("; sleep 1.5; ".join("input keyevent KEYCODE_" + k for k in ["DPAD_CENTER", "DPAD_CENTER", "DPAD_RIGHT", "DPAD_CENTER"]))  # the stand-in only sees what stays for a picture
        want, stop = ["2 at 500 500", "0 at 0 0", "2 at 500 500", "4 at 500 500", "4 at 550 500", "0 at 0 0"], time.time() + 15
        while time.time() < stop and look()[before:] != want:
            time.sleep(0.5)
        good = look()[before:] == want
        print("good" if good else "BAD ", "closer", "" if good else f"\n   got  {look()[before:]}\n   want {want}", flush=True)
        return good

    def closers(self):
        return re.findall(r"closer (\d+ at \d+ \d+)", open(f"{a.ROOT}/{self.name}.log", errors="replace").read())

    def holds(self):
        return [int(h) for h in re.findall(r"live view holds (\d+)", open(f"{a.ROOT}/{self.name}.log", errors="replace").read())]

    def half(self, ms):
        """Holds the shutter button half way for so long, and returns when Android knows."""
        if a.shell(self.name, "[ -x /run/press ]")[0]:
            text = base64.b64encode(open(f"{a.ROOT}/../press", "rb").read()).decode()
            for i in range(0, len(text), 3000):
                a.shell(self.name, f"echo {text[i:i + 3000]} >> /run/press.64")
            a.shell(self.name, "base64 -d /run/press.64 > /run/press; chmod 755 /run/press")
        a.shell(self.name, f"(/run/press half:{ms} > /dev/null 2>&1 &); sleep 2.5")

    def held(self, case, keys, ms, then, want, closer=None, hold=None):
        """The keys, then half a press for so long, more keys meanwhile, and the photo while it is still held. closer: what the magnifier has to do. hold: whether live view keeps the exposure."""
        before, looks = len(self.printed()), len(self.closers())
        self.start(keys)
        time.sleep(1)
        self.half(ms)
        self.shell(f"sleep 1; input keyevent {' '.join('KEYCODE_' + k for k in then)}; sleep 3; input keyevent KEYCODE_CAMERA", 60)
        stop = time.time() + 15
        while time.time() < stop and len(self.printed()) <= before:
            time.sleep(0.3)
        got = self.printed()[before:]
        good = len(got) == 1 and all(near(got[0][k], v) for k, v in want.items() if k != "off") and closer in (None, self.closers()[looks:]) and hold in (None, self.holds()[-1])
        print("good" if good else "BAD ", case, "" if good else f"\n   got  {got} {self.closers()[looks:]} {self.holds()[-1:]}\n   want {want} {closer} {hold}", flush=True)
        return good

    def focused(self, case):
        keys, want = FOCUS[case]
        look = lambda: re.findall(r"focus at (\d+) (\d+)\s+photo \d+ focus: mode (\d+), size (\d+) (\d+), on (\d+), early (\d+), by (-?\d+), live view holds (\d+)", open(f"{a.ROOT}/{self.name}.log", errors="replace").read())
        before, stop = len(look()), time.time() + 60
        self.start(keys)
        self.shell("sleep 1.2; input keyevent KEYCODE_CAMERA", 60)
        while time.time() < stop and len(look()) <= before:
            time.sleep(0.3)
        got = [dict(zip("x y mode size high on early by hold".split(), map(int, m))) for m in look()[before:]]
        good = len(got) == 1 and all(abs(got[0][k] - v) <= 1 if v > 1 else got[0][k] == v for k, v in want.items())  # Android's pixels of the photo are finer than thousandths, but not a multiple
        print("good" if good else "BAD ", case, "" if good else f"\n   got  {got}\n   want {want}", flush=True)
        return good

    def af_s(self):
        """Half a press holds the exposure, and in AF-A no longer once the subject has moved and the camera follows it."""
        return self.held("af-s", pick("P"), 14000, ["WAKEUP"], photo(20005, 510, 350), hold=1)

    def af_a(self):
        return self.held("af-a", pick("P", focus=AF_A), 14000, ["WAKEUP"], photo(20005, 510, 350), hold=0)

    def log(self):
        return open(f"{a.ROOT}/{self.name}.log", errors="replace").read()

    def green(self, x, y, half):
        """Whether there is a green frame around this place of live view, on a screen that may be ten seconds late."""
        stop, box = time.time() + 15, (max(x - half, 0), max(y - half, 0), x + half, y + half)
        with tempfile.TemporaryDirectory() as t:
            while time.time() < stop:
                subprocess.run([sys.executable, f"{os.path.dirname(os.path.abspath(__file__))}/android_shell.py", self.name, "screen", f"{t}/s.png"], timeout=30, check=True, stdout=subprocess.DEVNULL)
                if sum(g > 200 and r < 120 and b < 120 for r, g, b in Image.open(f"{t}/s.png").convert("RGB").crop(box).get_flattened_data()) > 60:
                    return True
        return False

    def drawn_face(self, *at):
        a.shell(self.name, f"echo {' '.join(map(str, at))} > /dev/a5100/face" if at else "rm -f /dev/a5100/face")

    def wait(self, pattern, seconds, since):
        """The first match in what the stand-in has printed since then."""
        stop = time.time() + seconds
        while not (m := re.search(pattern, self.log()[since:])) and time.time() < stop:
            time.sleep(0.3)
        return m

    def face(self):
        """A drawn face is found, the focus is on it, and it is forgotten when it has gone."""
        begin = len(self.log())
        self.drawn_face(420, 190, 45)
        self.start(pick("P"))
        found = self.wait(r"face 1 of 1 at (\d+) (\d+), size (\d+)", 20, begin)
        self.half(25000)
        framed = self.green(420, 190, 75)
        self.drawn_face()
        gone = self.wait(r"face 0 of 0", 20, begin)
        good = bool(found and gone and framed) and abs(int(found[1]) - 656) < 30 and abs(int(found[2]) - 528) < 50
        print("good" if good else "BAD ", "face", "" if good else f"found {found and found.groups()}, green {framed}, gone {bool(gone)}", flush=True)
        return good

    def lock(self):
        """Center Lock-on AF: the centre button begins it, and it stays with what moves away."""
        self.drawn_face(320, 180, 40)
        self.start(pick("P", faces=-1, lockOn=1))
        time.sleep(3)
        begin = len(self.log())
        self.shell("input keyevent KEYCODE_DPAD_CENTER")
        began = self.wait(r"lock 1 at 500 500", 15, begin)
        for i in range(1, 13):
            self.drawn_face(320 + 10 * i, 180 + 3 * i, 40)
            time.sleep(0.5)
        self.shell("input keyevent KEYCODE_CAMERA")
        photo = self.wait(r"locked (\d+) at (\d+) (\d+)", 20, begin)
        self.drawn_face()
        gone = self.wait(r"lock 1 is lost", 20, begin)
        good = bool(began and photo and gone) and photo[1] == "1" and abs(int(photo[2]) - 687) < 30 and abs(int(photo[3]) - 600) < 45
        print("good" if good else "BAD ", "lock", "" if good else f"began {bool(began)}, in the photo {photo and photo.groups()}, lost {bool(gone)}", flush=True)
        return good

    def dmf(self):
        return self.held("dmf", pick("P", focus=DMF), 12000, ["NAVIGATE_NEXT"] * 8 + ["NAVIGATE_PREVIOUS"] * 2, photo(20005, 510, 350, distance=1120), ["2 at 500 500", "0 at 0 0"])

    def run(self, case):
        keys, want = CASES[case]
        self.shell(f"am force-stop {APP}")  # as root this does nothing, and says nothing
        self.android(f"rm -f /data/data/{APP}/shared_prefs/settings.xml")
        before = len(self.printed())
        self.shell(f"input keyevent KEYCODE_WAKEUP; am start -W -n {APP}/.CameraActivity > /dev/null; sleep 2.5; " + (f"input {keys[0].lower()}; " if keys and keys[0].startswith("TAP") else f"input keyevent {' '.join('KEYCODE_' + k for k in keys)}; " if keys else "") + "sleep 1.2; input keyevent KEYCODE_CAMERA", 60)
        stop = time.time() + 12 + 6 * len(want)
        while time.time() < stop and len(self.printed()) < before + len(want):
            time.sleep(0.3)
        got = self.printed()[before:]
        good = len(got) == len(want) and all(near(g[k], v) if k != "off" else v is None or g[k] == v for g, w in zip(got, want) for k, v in w.items())
        print("good" if good else "BAD ", case, "" if good else f"\n   got  {got}\n   want {want}", flush=True)
        return good


if __name__ == "__main__":
    m = Machine(sys.argv[1])
    m.shell("settings put system screen_off_timeout 1800000")
    m.android(f"pm grant {APP} android.permission.CAMERA")
    results = [getattr(m, c.replace("-", "_"))() if c in OTHERS else m.focused(c) if c in FOCUS else m.run(c) for c in sys.argv[2:] or [*CASES, *FOCUS, *OTHERS]]
    print(f"{sum(results)} of {len(results)} good")
    sys.exit(not all(results))
