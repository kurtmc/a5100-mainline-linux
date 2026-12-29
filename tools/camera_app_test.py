#!/usr/bin/env python3
"""Works the camera app in the emulator with its buttons, and compares what the stand-in for the camera (mainline/android/camera/stand_in.c) prints for each photo with what was set.

camera_app_test.py NAME [CASE ..]    NAME: the machine of android_card.sh try, started with a.camera=test. The app starts from its first settings for each case, so the cases do not depend on each other.
The case "closer" turns the wheel and presses the centre button with focus by hand, and wants to see the magnifier come and go. The case "peaking" takes no photo. It looks at the screen: focus peaking has to mark the edges of live view with the distance right, and nothing with it wrong."""
import os, re, subprocess, sys, tempfile, time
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
    ("metering", "P A S M"),
    ("white", "P A S M"),
    ("amber", "P A S M"),
    ("green", "P A S M"),
    ("flash", "Auto P A S M"),
    ("info", "Auto P A S M"),
    ("grid", "Auto P A S M"),
    ("shape", "Auto P A S M"),
    ("size", "Auto P A S M"),
    ("quality", "Auto P A S M"),
]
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


def photo(us=None, iso=None, f=None, off=None, white=0, flash=0, quality=95, distance=None, lines=None, half=0, x=None, y=None, **more):
    return dict(us=us, iso=iso, f=f, off=off, white=white, flash=flash, quality=quality, distance=distance, lines=lines, half=half, x=x, y=y, **more)


WHITE = ["DPAD_RIGHT"] + ["DPAD_DOWN"] * 6  # from the dial of the button on the right, ISO, on to that of the white balance
TUNED = 516, 648  # Sony's warm white tube, 3 steps to amber and 2 to green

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
    **{name: (pick("P", white=steps), [photo(red=red, blue=blue, amber=0, green=0)]) for name, steps, red, blue in [("warm tube", 5, 504, 764), ("cool tube", 6, 628, 633), ("day tube", 7, 665, 454), ("daylight tube", 8, 743, 410), ("white flash", 9, 778, 397)]},
    "white field": (WHITE + ["DPAD_RIGHT"] * 5 + ["DPAD_CENTER"] + ["DPAD_RIGHT"] * 3 + ["DPAD_UP"] * 2 + ["DPAD_CENTER", "DPAD_RIGHT", "DPAD_LEFT"], [photo(red=TUNED[0], blue=TUNED[1], amber=3, green=2)]),  # each white balance keeps its own
    "white next": (WHITE + ["DPAD_CENTER", "DPAD_RIGHT", "DPAD_CENTER", "DPAD_RIGHT"], [photo(white=5200, amber=0, green=0)]),  # the fine tuning of AWB does not count for daylight
    "tuned": (pick("P", white=3, amber=2, green=-1), [photo(white=6000, red=798, blue=379, amber=2, green=-1)]),
    "flash": (pick("P", flash=2), [photo(20005, None, 350, flash=2)]),
    "end": (["NAVIGATE_PREVIOUS"] * 3 + ["NAVIGATE_NEXT"], [photo(20005, None, 400, 0)]),  # f/3.5 is the widest: clicks beyond it must not count
    "wide": (pick("P", shape=1), [photo(20005, 510, 350, 0, lines=3376)]),
    "small": (pick("P", size=1, quality=1), [photo(20005, 510, 350, 0, quality=85, half=1)]),
    "touch": (["TAP 100 300"], [photo(20005, None, 350, 0, lines=0, x=156, y=833)]),  # comes back in thousandths of live view, by way of Android's pixels of the photo
    "far": (pick("P", focus=2) + ["NAVIGATE_PREVIOUS"] * 4 + ["BACK"], [photo(20005, 510, 350, 0, distance=800)]),
}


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
        more = [dict(zip("red blue amber green".split(), map(int, m))) for m in re.findall(r"photo \d+ measure: red (\d+), blue (\d+), amber (-?\d+), green (-?\d+)", text)]
        return [{**w, **m} for w, m in zip(self.wishes(text), more)]

    def wishes(self, text):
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
        self.start(pick("P", focus=2))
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

    def custom(self):
        """Measures the middle of the picture with the centre button, then takes a photo with that. The lamp of the stand-in has 5200 K."""
        before, stop = len(self.printed()), time.time() + 25
        self.start(WHITE + ["DPAD_RIGHT"] * 12 + ["DPAD_CENTER", "DPAD_CENTER"])
        time.sleep(4)
        self.shell("input keyevent KEYCODE_CAMERA")
        while time.time() < stop and len(self.printed()) == before:
            time.sleep(0.3)
        got = self.printed()[before:]
        good = len(got) == 1 and near(got[0]["red"], 684) and near(got[0]["blue"], 433) and got[0]["white"] == 0
        print("good" if good else "BAD ", "custom", "" if good else f"\n   got  {got}", flush=True)
        return good

    def closer(self):
        look = lambda: re.findall(r"closer (\d+ at \d+ \d+)", open(f"{a.ROOT}/{self.name}.log", errors="replace").read())
        before = len(look())
        self.start(pick("P", focus=2) + ["NAVIGATE_NEXT"])  # two times larger, and back after 2 s
        time.sleep(6)
        self.shell("; sleep 1.5; ".join("input keyevent KEYCODE_" + k for k in ["DPAD_CENTER", "DPAD_CENTER", "DPAD_RIGHT", "DPAD_CENTER"]))  # the stand-in only sees what stays for a picture
        want, stop = ["2 at 500 500", "0 at 0 0", "2 at 500 500", "4 at 500 500", "4 at 550 500", "0 at 0 0"], time.time() + 15
        while time.time() < stop and look()[before:] != want:
            time.sleep(0.5)
        good = look()[before:] == want
        print("good" if good else "BAD ", "closer", "" if good else f"\n   got  {look()[before:]}\n   want {want}", flush=True)
        return good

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
    results = [getattr(m, c)() if c in ("closer", "peaking", "custom") else m.run(c) for c in sys.argv[2:] or [*CASES, "closer", "custom", "peaking"]]
    print(f"{sum(results)} of {len(results)} good")
    sys.exit(not all(results))
