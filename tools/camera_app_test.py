#!/usr/bin/env python3
"""Works the camera app in the emulator with its buttons, and compares what the stand-in for the camera (mainline/android/camera/stand_in.c) prints for each photo with what was set.

camera_app_test.py NAME [CASE ..]    NAME: the machine of android_card.sh try, started with a.camera=test. The app starts from its first settings for each case, so the cases do not depend on each other.
"cont", "quick" and "away" are about photos that follow each other faster than their files are made. They hold the shutter button by way of the machine's keyboard.
The case "closer" turns the wheel and presses the centre button with focus by hand, and wants to see the magnifier come and go. The case "peaking" takes no photo. It looks at the screen: focus peaking has to mark the edges of live view with the distance right, and nothing with it wrong."""
import json, os, re, socket, subprocess, sys, tempfile, time
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_shell as a

APP = "local.a5100.camera"
# After Menu: the settings in the order of the app's list, and the modes in which each counts. M with ISO Auto. If it takes more than the mode: a test of the steps that were made in other settings
ORDER = [
    ("mode", "Auto P A S M"),
    ("scene", "SCN"),
    ("time", "S M"),
    ("aperture", "A M"),
    ("iso", "P A S M"),
    ("brighter", "P A S M"),
    ("drive", "Auto P A S M"),
    ("timer", "Auto P A S M", lambda steps: steps.get("drive") == 2),
    ("step", "Auto P A S M", lambda steps: steps.get("drive") in (4, 5)),
    ("series", "Auto P A S M", lambda steps: steps.get("drive") == 3 or steps.get("drive") in (4, 5) and steps.get("step", 0) < 2),
    ("whiteStep", "Auto P A S M", lambda steps: steps.get("drive") == 6),
    ("order", "Auto P A S M", lambda steps: steps.get("drive") in (4, 5, 6)),
    ("lock", "Auto P A S M"),
    ("lockHalf", "Auto P A S M"),
    ("focus", "Auto P A S M"),
    ("area", "Auto P A S M"),
    ("metering", "P A S M"),
    ("white", "P A S M"),
    ("flash", "Auto P A S M"),
    ("info", "Auto P A S M"),
    ("grid", "Auto P A S M"),
    ("shape", "Auto P A S M"),
    ("size", "Auto P A S M"),
    ("quality", "Auto P A S M"),
]


def menu(mode, steps):
    return [name for name, modes, *more in ORDER if (mode in modes.split() or name == "mode") and all(test(steps) for test in more)]


def pick(mode, **steps):
    """Keys that go through the menu: a mode, then so many steps right (or left, below 0) for each setting."""
    keys = ["MENU"] + {"P": [], "Auto": ["DPAD_LEFT"], "A": ["DPAD_RIGHT"], "S": ["DPAD_RIGHT"] * 2, "M": ["DPAD_RIGHT"] * 3, "SCN": ["DPAD_RIGHT"] * 4}[mode]
    at = 0
    for name, by in steps.items():
        to = menu(mode, dict(list(steps.items())[:list(steps).index(name)])).index(name)
        keys += ["DPAD_DOWN" if to > at else "DPAD_UP"] * abs(to - at) + ["DPAD_RIGHT" if by > 0 else "DPAD_LEFT"] * abs(by)
        at = to
    return keys + ["MENU"]


def photo(us=None, iso=None, f=None, off=None, white=0, flash=0, quality=95, distance=None, lines=None, half=0, x=None, y=None, warmer=0, first=0, most=0, iso_most=0):
    return dict(us=us, iso=iso, f=f, off=off, white=white, flash=flash, quality=quality, distance=distance, lines=lines, half=half, x=x, y=y, warmer=warmer, first=first, most=most, iso_most=iso_most)


# The scene needs 8000 us at f/1 and ISO 100: 1/50 s at f/3.5 and ISO 500 (f/3.5 is 3.56 in exact thirds of a stop). Case: keys, what each photo must be, how often the shutter button is pressed if it is not once, and what the stand-in's scene is like if it is not the usual one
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
    "bracket": (pick("P", drive=4, step=2), [photo(20005, 510, 350, 0), photo(20005, 250, 350, -3), photo(20005, 1010, 350, 3)]),
    "bracket5": (pick("P", drive=4, step=1, series=1, order=1), [photo(20005, None, 350, off) for off in (-4, -2, 0, 2, 4)]),
    "bracket_m": (pick("M", time=6, aperture=0, iso=1, drive=4, step=2), [photo(3906, 100, 560, -18), photo(1953, 100, 560, -21), photo(7812, 100, 560, -15)]),  # nothing is left for the camera to choose: the time has to change
    "bracket_far": (pick("P", brighter=6, drive=4, step=4), [photo(None, None, 350, off) for off in (6, -3, 15)]),  # from +2 EV on, 3 EV to both sides
    "bracket_one": (pick("P", drive=5, step=2), [photo(20005, None, 350, off) for off in (0, -3, 3, 0)], 4),
    "bracket_white": (pick("P", drive=6, whiteStep=1), [photo(20005, 510, 350, 0, warmer=w) for w in (0, -20, 20)]),
    "timer": (pick("P", drive=2, timer=1), [photo(20005, 510, 350, 0)]),
    "timer3": (pick("P", drive=3), [photo(20005, 510, 350, 0)] * 3),
    # Scene modes. At f/3.5 the scene needs 1/10 s at ISO 100
    "portrait": (pick("SCN"), [photo(10000, 1010, 350, 0, first=10000, most=33333)]),
    "sports": (pick("SCN", scene=1), [photo(6350, 1600, 350, 0, first=2000, most=16667)]),
    "macro": (pick("SCN", scene=2), [photo(16000, 1600, 560, 0, first=8000, most=33333)]),
    "landscape": (pick("SCN", scene=3), [photo(20005, 510, 350, 0, iso_most=800)]),
    "sunset": (pick("SCN", scene=4), [photo(20005, 400, 350, -1, white=6000)]),
    "night": (pick("SCN", scene=5), [photo(158700, 400, 350, -3, most=2000000, iso_most=400)], 1, "50000 0 0 1000"),
    "night_portrait": (pick("SCN", scene=6), [photo(20005, 510, 350, 0, flash=2, most=250000)]),
    "wheel_scene": (pick("SCN") + ["NAVIGATE_NEXT"] * 3 + ["BACK"], [photo(20005, 510, 350, 0, iso_most=800)]),
    "back_from_scene": (pick("SCN", scene=1) + ["MENU"] + ["DPAD_UP"] + ["DPAD_LEFT"] * 4 + ["MENU"], [photo(20005, 510, 350, 0)]),  # what the scene has preset is gone in P
    # What the mode Auto recognises
    "auto_backlight": (pick("Auto"), [photo(20005, 810, 350, 2)], 1, "8000 0 8 1000"),
    "auto_moving": (pick("Auto"), [photo(6350, 1600, 350, 0, first=4000)], 1, "8000 400 0 1000"),
    "auto_near": (pick("Auto"), [photo(16000, 1600, 560, 0, first=8000)], 1, "8000 0 0 4000"),
    "p_moving": ([], [photo(20005, 510, 350, 0)], 1, "8000 400 0 1000"),  # only Auto does this
    "daylight": (pick("P", white=1), [photo(20005, 510, 350, 0, white=5200)]),
    "flash": (pick("P", flash=2), [photo(20005, None, 350, flash=2)]),
    "end": (["NAVIGATE_PREVIOUS"] * 3 + ["NAVIGATE_NEXT"], [photo(20005, None, 400, 0)]),  # f/3.5 is the widest: clicks beyond it must not count
    "wide": (pick("P", shape=1), [photo(20005, 510, 350, 0, lines=3376)]),
    "medium": (pick("P", size=1), [photo(20005, 510, 350, 0, half=2)]),
    "small": (pick("P", size=2, quality=1), [photo(20005, 510, 350, 0, quality=85, half=1)]),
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
        drive = re.findall(r"photo \d+ drive: warmer (-?\d+), (\d+) photos wait, first (\d+), most (\d+), ISO most (\d+)", text)
        return [dict(zip("warmer wait first most iso_most".split(), map(int, d))) | dict(zip("us iso f off white flash quality distance lines half x y".split(), map(int, m))) for d, m in zip(drive,
                re.findall(r"photo \d+: (\d+) us, ISO (\d+), f/(\d+), (-?\d+) thirds off, white (\d+), flash (\d+), quality (\d+), distance (\d+), lines (\d+), half (\d+), focus at (\d+) (\d+)", text))]

    def start(self, keys):
        self.shell(f"am force-stop {APP}")  # as root this does nothing, and says nothing
        self.android(f"rm -f /data/data/{APP}/shared_prefs/settings.xml")
        self.shell(f"input keyevent KEYCODE_WAKEUP; am start -W -n {APP}/.CameraActivity > /dev/null; sleep 2.5; input keyevent {' '.join('KEYCODE_' + k for k in keys)}")

    def scene(self, words):
        a.shell(self.name, f"echo {words} > /dev/a5100/new-scene; mv /dev/a5100/new-scene /dev/a5100/scene")

    def saved(self):
        return int(self.android("ls /data/media/0/DCIM/Camera | wc -l").split()[-1])

    def hold(self, seconds):
        """The shutter button stays down. "volumedown" is the one that both QEMU and the app know."""
        with socket.socket(socket.AF_UNIX) as s:
            s.connect(f"{a.ROOT}/{self.name}.qmp")
            answers = s.makefile()
            answers.readline()
            for down, wait in (None, 0), (True, seconds), (False, 0):
                key = dict(type="key", data=dict(down=down, key=dict(type="qcode", data="volumedown")))
                s.sendall(json.dumps(dict(execute="qmp_capabilities") if down is None else {"execute": "input-send-event", "arguments": dict(events=[key])}).encode() + b"\n")
                answers.readline()
                time.sleep(wait)

    def several(self, case, keys, do, least):
        """At least so many photos come from what "do" does. All of them are saved, and most were taken while the file of another one was still being made."""
        before, files = len(self.printed()), self.saved()
        self.start(keys)
        time.sleep(1.2)
        do()
        time.sleep(1.5)
        got = self.printed()[before:]
        stop, new = time.time() + 5 + 4 * len(got), 0
        while time.time() < stop and new < len(got):
            time.sleep(1)
            new = self.saved() - files
        waited = sum(g["wait"] > 0 for g in got)
        good = least <= len(got) == new == len(self.printed()) - before and waited >= least - 1
        print("good" if good else "BAD ", case, f"{len(got)} photos, {waited} of them while others waited for their files, {new} saved", flush=True)
        return good

    def cont(self):
        return self.several("cont", pick("P", drive=1), lambda: self.hold(5), 6)

    def quick(self):
        return self.several("quick", [], lambda: self.shell("; sleep 0.7; ".join(["input keyevent KEYCODE_CAMERA"] * 3)), 3)

    def away(self):
        """Playback comes before the files are ready."""
        return self.several("away", [], lambda: self.shell("input keyevent KEYCODE_CAMERA; sleep 0.7; input keyevent KEYCODE_CAMERA; sleep 0.7; input keyevent KEYCODE_MEDIA_PLAY_PAUSE"), 2)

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
        keys, want, *more = CASES[case]
        presses, scene = more + [1, None][len(more):]
        if scene:
            self.scene(scene)
        self.shell(f"am force-stop {APP}")  # as root this does nothing, and says nothing
        self.android(f"rm -f /data/data/{APP}/shared_prefs/settings.xml")
        before = len(self.printed())
        self.shell(f"input keyevent KEYCODE_WAKEUP; am start -W -n {APP}/.CameraActivity > /dev/null; sleep 2.5; " + (f"input {keys[0].lower()}; " if keys and keys[0].startswith("TAP") else f"input keyevent {' '.join('KEYCODE_' + k for k in keys)}; " if keys else "") + ("sleep 4; " if scene else "sleep 1.2; ") + "; sleep 0.8; ".join(["input keyevent KEYCODE_CAMERA"] * presses), 60)
        stop = time.time() + 12 + 6 * len(want)
        while time.time() < stop and len(self.printed()) < before + len(want):
            time.sleep(0.3)
        got = self.printed()[before:]
        if scene:
            self.scene("8000 0 0 1000")
        good = len(got) == len(want) and all(near(g[k], v) if k != "off" else v is None or g[k] == v for g, w in zip(got, want) for k, v in w.items())
        print("good" if good else "BAD ", case, "" if good else f"\n   got  {got}\n   want {want}", flush=True)
        return good


if __name__ == "__main__":
    m = Machine(sys.argv[1])
    m.shell("settings put system screen_off_timeout 1800000")
    m.android(f"pm grant {APP} android.permission.CAMERA")
    results = [m.run(c) if c in CASES else getattr(m, c)() for c in sys.argv[2:] or [*CASES, "cont", "quick", "away", "closer", "peaking"]]
    print(f"{sum(results)} of {len(results)} good")
    sys.exit(not all(results))
