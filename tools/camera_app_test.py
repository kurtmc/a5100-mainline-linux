#!/usr/bin/env python3
"""Works the camera app in the emulator with its buttons, and compares what the stand-in for the camera (mainline/android/camera/stand_in.c) prints for each photo with what was set.

camera_app_test.py NAME [CASE ..]    NAME: the machine of android_card.sh try, started with a.camera=test. The app starts from its first settings for each case, so the cases do not depend on each other."""
import os, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_shell as a

APP = "local.a5100.camera"
# After Menu: the settings in the order of the app's list, those that count in the mode. The first is the mode: Auto P A S M.
MENU = {"P": "mode iso brighter drive focus area metering white flash info grid shape".split(), "A": "mode aperture iso brighter drive focus area metering white flash info grid shape".split()}
MENU["S"] = ["time" if s == "aperture" else s for s in MENU["A"]]
MENU["M"] = "mode time aperture iso brighter drive focus area metering white flash info grid shape".split()  # with ISO Auto
MENU["Auto"] = "mode drive focus area flash info grid shape".split()


def pick(mode, **steps):
    """Keys that go through the menu: a mode, then so many steps right (or left, below 0) for each setting."""
    keys = ["MENU"] + {"P": [], "Auto": ["DPAD_LEFT"], "A": ["DPAD_RIGHT"], "S": ["DPAD_RIGHT"] * 2, "M": ["DPAD_RIGHT"] * 3}[mode]
    at = 0
    for name, by in steps.items():
        to = MENU[mode].index(name)
        keys += ["DPAD_DOWN" if to > at else "DPAD_UP"] * abs(to - at) + ["DPAD_RIGHT" if by > 0 else "DPAD_LEFT"] * abs(by)
        at = to
    return keys + ["MENU"]


def photo(us=None, iso=None, f=None, off=None, white=0, flash=0, quality=95, distance=None, lines=None, x=None, y=None):
    return dict(us=us, iso=iso, f=f, off=off, white=white, flash=flash, quality=quality, distance=distance, lines=lines, x=x, y=y)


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
        return [dict(zip("us iso f off white flash quality distance lines x y".split(), map(int, m))) for m in
                re.findall(r"photo \d+: (\d+) us, ISO (\d+), f/(\d+), (-?\d+) thirds off, white (\d+), flash (\d+), quality (\d+), distance (\d+), lines (\d+), focus at (\d+) (\d+)", text)]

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
    results = [m.run(c) for c in sys.argv[2:] or CASES]
    print(f"{sum(results)} of {len(results)} good")
    sys.exit(not all(results))
