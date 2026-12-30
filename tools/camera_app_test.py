#!/usr/bin/env python3
"""Works the camera app in the emulator with its buttons, and compares what the stand-in for the camera (mainline/android/camera/stand_in.c) prints for each photo with what was set.

camera_app_test.py NAME [CASE ..]    NAME: the machine of android_card.sh try, started with a.camera=test. The app starts from its first settings for each case, so the cases do not depend on each other.
The case "closer" turns the wheel and presses the centre button with focus by hand, and wants to see the magnifier come and go. The case "peaking" takes no photo. It looks at the screen: focus peaking has to mark the edges of live view with the distance right, and nothing with it wrong.
The case "dmf" holds the shutter button half way with mainline/initramfs/press.c, which "input keyevent" cannot do, and turns the wheel meanwhile.
"menu", "keys", "leave", "disp", "zebra", "touch_shutter", "sleep" and "review" ask the app what is open and set after each press (CameraActivity.dump). "buttons" presses the buttons and turns the wheel as the camera's drivers do it, with build/press.
"speed" is no test: it prints what each press costs (Meter.java)."""
import base64, os, re, subprocess, sys, tempfile, time
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_shell as a

APP = "local.a5100.camera"
# The modes in which each setting counts. M with ISO Auto.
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
    ("isoLeast", "P A S M"),  # only with ISO Auto
    ("isoMost", "P A S M"),
    ("noise", "P A S M"),
    ("range", "P A S M"),
    ("white", "P A S M"),
    ("flash", "Auto P A S M"),
    ("info", "Auto P A S M"),
    ("grid", "Auto P A S M"),
    ("shape", "Auto P A S M"),
    ("size", "Auto P A S M"),
    ("quality", "Auto P A S M"),
    ("zebra", "Auto P A S M"),
    ("assistTime", "Auto P A S M"),
    ("touch", "Auto P A S M"),
    ("review", "Auto P A S M"),
    ("showGraphic", "Auto P A S M"),
    ("showAll", "Auto P A S M"),
    ("showNothing", "Auto P A S M"),
    ("showHistogram", "Auto P A S M"),
    ("powerSave", "Auto P A S M"),
    ("key1", "Auto P A S M"),  # the custom keys: down, left, right, centre, ?
    ("key2", "Auto P A S M"),
    ("key3", "Auto P A S M"),
    ("key4", "Auto P A S M"),
    ("key5", "Auto P A S M"),
]
AF_A, AF_C, DMF, MF = 1, 2, 3, 4  # steps from AF-S on
MODES = ["Auto", "P", "A", "S", "M"]
JAVA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "mainline/android/app/src/local/a5100/camera/")


def places():
    """Where the menu has each setting, {key: (number of the page, row)}, made as Menu.java does it from what the app's source says: NAME = add("KEY", ..) and NAME.on(GROUP, page, row). A setting without a place is on the pages after Camera Settings."""
    text = open(JAVA + "Settings.java").read()
    keys = dict(re.findall(r'(\w+) = add\("(\w+)"', text))
    where = {keys[name]: at for name, *at in re.findall(r"\b(\w+)\.on\((\w+), (\d+), (\d+)\)", text) if name in keys}
    lines = [(key, *where.get(key, ("CAMERA", 99, 0))) for key in keys.values()]
    lines += [(f"key{button}", "CUSTOM", 4, 0 if button == 4 else button) for button in range(1, 6)]  # declared in a loop
    lines += [("", *at) for at in re.findall(r"\.on\(Setting\.(\w+), (\d+), (\d+)\)", open(JAVA + "Setup.java").read())]
    lines.sort(key=lambda l: (["CAMERA", "CUSTOM", "SETUP"].index(l[1]), int(l[2]), int(l[3])))
    result, pages, before = {}, [], None
    for key, group, page, row in lines:
        if (group, page := int(page)) != before or pages[-1] == 7:
            pages.append(0)
        before = group, page
        result[key] = len(pages) - 1, pages[-1]
        pages[-1] += 1
    return result, len(pages)


PLACES, PAGES = places()


def pick(mode, **steps):
    """Keys that go through the menu: a mode, then so many values down (or up, below 0) for each setting."""
    keys, page, row = ["MENU"], 0, 0
    for name, by in {"mode": MODES.index(mode) - 1, **steps}.items():
        if mode not in dict(ORDER)[name].split():
            raise ValueError(f"{name} does not count in {mode}")
        if not by:
            continue
        to, line = PLACES[name]
        if to != page:
            on = (to - page) % PAGES
            keys += ["DPAD_RIGHT"] * on if on <= PAGES // 2 else ["DPAD_LEFT"] * (PAGES - on)
            page, row = to, 0
        keys += ["DPAD_DOWN" if line > row else "DPAD_UP"] * abs(line - row) + ["DPAD_CENTER"] + ["DPAD_DOWN" if by > 0 else "DPAD_UP"] * abs(by) + ["DPAD_CENTER"]
        row = line
    return keys + ["MENU"]


def photo(us=None, iso=None, f=None, off=None, white=0, flash=0, quality=95, distance=None, lines=None, half=0, x=None, y=None, noise=2, range=0):
    return dict(us=us, iso=iso, f=f, off=off, white=white, flash=flash, quality=quality, distance=distance, lines=lines, half=half, x=x, y=y, noise=noise, range=range)


# The scene needs 8000 us at f/1 and ISO 100: 1/50 s at f/3.5 and ISO 500 (f/3.5 is 3.56 in exact thirds of a stop). Case: keys, what each photo must be
CASES = {
    "first": ([], [photo(20005, 510, 350, 0, distance=1000)]),
    "auto": (pick("Auto"), [photo(20005, 510, 350, 0)]),
    "iso": (["DPAD_RIGHT"] + ["DPAD_RIGHT"] * 3 + ["BACK"], [photo(63488, 160, 350, 0)]),  # the button on the right opens the ISO dial, three more steps turn it to 160
    "iso25600": (pick("P", iso=25), [photo(2000, 25600, 800, 0)]),
    "least": (pick("P", isoLeast=10), [photo(12800, 1000, 400, 0)]),
    "most": (pick("P", isoMost=-12), [photo(50800, 200, 350, 0)]),
    "darkest": (pick("S", time=9, isoMost=9), [photo(1953, 5210, 350, 0)]),
    "noise": (pick("P", noise=2), [photo(20005, 510, 350, 0, noise=0)]),
    "range": (pick("P", noise=1, range=4), [photo(20005, 510, 350, 0, noise=1, range=3)]),
    "hdr": (pick("P", range=11), [photo(20005, 510, 350, 0, range=14)]),
    "brighter": (["DPAD_DOWN"] + ["DPAD_RIGHT"] * 3 + ["BACK"], [photo(20005, 1010, 350, 3)]),
    "darker": (["DPAD_DOWN"] + ["DPAD_LEFT"] * 4 + ["BACK"], [photo(20005, 200, 350, -4)]),
    "aperture": (pick("A", aperture=2), [photo(20005, 2015, 710, 0)]),  # from f/5.6 on
    "wheel": (pick("A") + ["NAVIGATE_NEXT"] * 3 + ["BACK"], [photo(20005, 2560, 800, 0)]),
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


# Keys one after the other, and what has to be open or set then. The menu's first page is Camera Settings 1, its second line Shutter speed, which does not count in P
WAYS = [
    ("MENU", dict(open="MENU Camera Settings 1, Shoot Mode")),
    ("DPAD_DOWN", dict(open="MENU Camera Settings 1, Shutter speed")),
    ("DPAD_CENTER", dict(open="MENU Camera Settings 1, Shutter speed")),
    ("DPAD_UP DPAD_UP", dict(open="MENU Camera Settings 1, Quality")),
    ("NAVIGATE_NEXT", dict(open="MENU Camera Settings 1, Shoot Mode")),
    ("DPAD_RIGHT", dict(open="MENU Camera Settings 2, Drive")),
    ("DPAD_LEFT DPAD_LEFT", dict(open="MENU Setup 2, Wi-Fi")),
    ("DPAD_RIGHT DPAD_CENTER", dict(open="VALUES Camera Settings 1, Shoot Mode, P")),
    ("DPAD_DOWN DPAD_DOWN", dict(open="VALUES Camera Settings 1, Shoot Mode, S", mode="P")),
    ("MENU", dict(open="MENU Camera Settings 1, Shoot Mode", mode="P")),
    ("DPAD_CENTER DPAD_DOWN DPAD_LEFT", dict(open="MENU Camera Settings 1, Shoot Mode", mode="P")),
    ("DPAD_CENTER NAVIGATE_NEXT DPAD_CENTER", dict(open="MENU Camera Settings 1, Shoot Mode", mode="A")),
    ("DPAD_CENTER DPAD_UP", dict(open="VALUES Camera Settings 1, Shoot Mode, P")),
    ("BACK", dict(open="PICTURE", mode="A")),
    ("MENU MENU", dict(open="PICTURE")),
    # the row of settings above the picture
    ("BACK", dict(open="FN drive")),
    ("DPAD_RIGHT DPAD_RIGHT NAVIGATE_NEXT", dict(open="FN area", area="Zone")),
    ("DPAD_UP", dict(open="FN area", area="Wide")),
    ("DPAD_LEFT DPAD_LEFT DPAD_LEFT", dict(open="FN white")),
    ("DPAD_CENTER", dict(open="DIAL white")),
    ("DPAD_CENTER", dict(open="PICTURE")),
]
# What a custom key does, by the words of Keys.java
DOES = {
    "": dict(open="PICTURE"), "standard": dict(open="DIAL mode"), "fn": dict(open="FN drive"), "last": dict(open="DIAL iso"), "timer": dict(open="PICTURE", drive="Timer 10 s"),
    "aelToggle": dict(open="PICTURE", held="true"), "aelHold": dict(open="PICTURE", held="false"), "magnifier": dict(open="CLOSER"), "afMf": dict(open="PICTURE", focus="MF"), "afMfHold": dict(open="PICTURE", focus="AF-S"), "afOn": dict(open="PICTURE"),
}
KEYS = {1: "DPAD_DOWN", 2: "DPAD_LEFT", 3: "DPAD_RIGHT", 4: "DPAD_CENTER", 5: "BACK"}
# Ways into every situation, which half a press of the shutter button has to leave
OPEN = {"DIAL": ["DPAD_RIGHT"], "FN": ["BACK"], "SPOT": pick("P", area=4) + ["DPAD_CENTER"], "CLOSER": pick("P", focus=MF) + ["DPAD_CENTER"], "MENU": ["MENU", "DPAD_DOWN"], "VALUES": ["MENU", "DPAD_CENTER", "DPAD_DOWN"]}
OTHERS = ["closer", "peaking", "dmf", "af-s", "af-a", "face", "lock", "menu", "keys", "leave", "disp", "zebra", "touch_shutter", "buttons", "sleep", "review"]  # functions of Machine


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
        light = [dict(noise=int(n), range=int(r)) for n, r in re.findall(r"photo \d+ light: noise (\d+), range (\d+)", text)]  # printed after each photo
        return [dict(zip("us iso f off white flash quality distance lines half x y".split(), map(int, m)), **more) for more, m in zip(light,
                re.findall(r"photo \d+: (\d+) us, ISO (\d+), f/(\d+), (-?\d+) thirds off, white (\d+), flash (\d+), quality (\d+), distance (\d+), lines (\d+), half (\d+), focus at (\d+) (\d+)", text))]

    def start(self, keys):
        self.shell(f"am force-stop {APP}")  # as root this does nothing, and says nothing
        self.android(f"rm -f /data/data/{APP}/shared_prefs/settings.xml")
        self.shell(f"input keyevent KEYCODE_WAKEUP; am start -W -n {APP}/.CameraActivity > /dev/null; sleep 2.5; input keyevent {' '.join('KEYCODE_' + k for k in keys)}")

    def look(self):
        """What the app says is open and set."""
        return dict(re.findall(r"a5100 (\w+): ([^\r\n]*)", self.shell(f"dumpsys activity {APP}/.CameraActivity")))

    def after(self, keys, want, seconds=8):
        """Presses, and waits until the app is as it has to be. Returns what is different."""
        if keys:
            self.shell("input keyevent " + " ".join("KEYCODE_" + k for k in keys))
        stop = time.time() + seconds
        while True:
            now = self.look()
            wrong = {k: now.get(k) for k, v in want.items() if now.get(k) != v}
            if not wrong or time.time() > stop:
                return wrong
            time.sleep(0.3)

    def say(self, case, faults):
        print("BAD " if faults else "good", case, *(f"\n   {f}" for f in faults), flush=True)
        return not faults

    def first(self, **settings):
        """The app starts with these numbers as its settings, as if they had been chosen before."""
        self.shell(f"am force-stop {APP}")
        lines = "".join(f'<int name="{k}" value="{v}" />' for k, v in settings.items())
        d = f"/data/data/{APP}"
        self.android(f"mkdir -p {d}/shared_prefs; echo '<?xml version=\"1.0\" encoding=\"utf-8\"?><map>{lines}</map>' > {d}/shared_prefs/settings.xml; chown -R $(stat -c %u:%g {d}) {d}/shared_prefs; chmod 771 {d}/shared_prefs; chmod 660 {d}/shared_prefs/settings.xml")
        self.shell(f"input keyevent KEYCODE_WAKEUP; am start -W -n {APP}/.CameraActivity > /dev/null; sleep 2.5")

    def menu(self):
        self.start([])
        return self.say("menu", [f"after {keys}: {wrong}, not {want}" for keys, want in WAYS if (wrong := self.after(keys.split(), want))])

    @staticmethod
    def words():
        """What a button can do, in the order of Keys.java. The place is what the app saves."""
        text = open(JAVA + "Keys.java").read()
        names = dict(re.findall(r'(\w+) = "(\w*)"', text))
        return [w.strip('"') if '"' in w else names[w] for w in re.search(r"FUNCTIONS = \{(.*?)\};", text)[1].split(", ")]

    def keys(self):
        """Every function is given to a button, up to five at a time, and pressed."""
        self.start([])
        known, faults = self.look(), []
        held = [w for w in self.words() if w.endswith("Hold") or w == "afOn"]  # only the last two buttons can hold something
        rest = [w for w in self.words() if (w in DOES or w in known) and w not in held]
        while rest or held:
            some = {b: (held if b > 3 and held else rest).pop(0) for b in (5, 4, 3, 2, 1) if rest or b > 3 and held}
            self.first(**{f"key{b}": self.words().index(w) for b, w in some.items()})
            for b, w in some.items():
                want = DOES.get(w, dict(open=f"DIAL {w}"))
                if wrong := self.after([KEYS[b]], want):
                    faults.append(f"{KEYS[b]} with {w or 'nothing'}: {wrong}, not {want}")
                back = KEYS[b] if w in ("timer", "aelToggle", "afMf") else "FOCUS"  # a second press ends these, half a press of the shutter button all others
                if wrong := self.after([back], dict(open="PICTURE", held="false", focus="AF-S", drive="Single")):
                    faults.append(f"{KEYS[b]} with {w or 'nothing'}, then {back}: {wrong}")
        return self.say("keys", faults)

    def leave(self):
        faults = []
        for where, keys in OPEN.items():
            self.start([])
            self.shell("input keyevent " + " ".join("KEYCODE_" + k for k in keys))
            now = self.look()
            if now.get("open", "").split(" ")[0] != where:
                faults.append(f"{keys} opens {now.get('open')}, not {where}")
            if wrong := self.after(["FOCUS"], dict(open="PICTURE", mode="P")):
                faults.append(f"half a press in {where}: {wrong}")
        return self.say("leave", faults)

    def disp(self):
        """The DISP button goes round the displays that take part."""
        self.start([])
        faults = [f"display {i + 1}: {wrong}" for i, name in enumerate(["No Disp. Info.", "Histogram", "All Info."]) if (wrong := self.after(["DPAD_UP"], dict(info=name)))]
        self.start(pick("P", showGraphic=1, showNothing=-1))
        faults += [f"display {i + 1} of the others: {wrong}" for i, name in enumerate(["Histogram", "Graphic Display", "All Info."]) if (wrong := self.after(["DPAD_UP"], dict(info=name)))]
        return self.say("disp", faults)

    def zebra(self):
        """The bright end of the grey ramp gets stripes, which are darker than all but a few points of it."""
        faults, stripes = [], (0x20, 0x20, 0x20)
        for by, good in (0, lambda n: n < 1000), (1, lambda n: n > 3000):
            self.start(pick("P", zebra=by))
            stop, n = time.time() + 20, None
            while time.time() < stop and (n is None or not good(n)):
                n = self.red(stripes)
            if not good(n):
                faults.append(f"{n} dark points with step {by}")
        return self.say("zebra", faults)

    def touch_shutter(self):
        self.start(pick("P", touch=1))
        before = len(self.printed())
        self.shell("input tap 400 200")
        stop = time.time() + 15
        while time.time() < stop and len(self.printed()) <= before:
            time.sleep(0.3)
        got = self.printed()[before:]
        return self.say("touch_shutter", [] if len(got) == 1 and near(got[0]["x"], 625) else [f"got {got}"])

    def review(self):
        """The photo is shown after it was saved, and goes by itself, or with a button, which does its own work, too."""
        faults = []
        for end, want, by, seconds in ([], "PICTURE", 1, 12), (["DPAD_RIGHT"], "DIAL iso", 2, 5):  # it is shown for 5 s, and for 10 s
            self.start(pick("P", review=by) + ["CAMERA"])
            if wrong := self.after([], dict(reviewing="true"), 25):
                faults.append(f"no photo to see: {wrong}")
            if wrong := self.after(end, dict(reviewing="false", open=want), seconds):
                faults.append(f"after {end or 'waiting'}: {wrong}")
        self.start(pick("P", review=-1) + ["CAMERA"])
        if not self.after([], dict(reviewing="true"), 12):
            faults.append("a photo is shown, but it is off")
        return self.say("review", faults)

    def press(self, steps, seconds=20):
        """The camera's buttons, as its drivers report them: mainline/initramfs/press.c"""
        if a.shell(self.name, "[ -x /run/press ]")[0]:
            text = base64.b64encode(open(f"{a.ROOT}/../press", "rb").read()).decode()
            for i in range(0, len(text), 3000):
                a.shell(self.name, f"echo {text[i:i + 3000]} >> /run/press.64")
            a.shell(self.name, "base64 -d /run/press.64 > /run/press; chmod 755 /run/press")
        return a.shell(self.name, f"/run/press {steps}", seconds)[1]

    def buttons(self):
        """What "input keyevent" cannot do: the key layouts, a held button, a held function, and the wheel at two speeds."""
        faults = []

        def want(what, **values):
            if wrong := self.after([], values):
                faults.append(f"{what}: {wrong}, not {values}")
        self.start([])
        self.press("help wait=300")
        want("?", open="FN drive")
        self.press("help menu wait=300")
        want("? and Menu", open="MENU Camera Settings 1, Shoot Mode")
        self.press("menu right right wait=300")
        want("ISO, one step", open="DIAL iso", iso="100")
        self.press("right:1200 wait=1500")
        at = int(self.look()["iso"])
        if at < 500:
            faults.append(f"a held button only came to ISO {at}")
        self.press("half wheel=3:200 wait=300")
        want("half, then the wheel", open="PICTURE")
        self.start(pick("S"))
        self.press("wheel=4:200 wait=500")
        want("four clicks", time="1/160")
        self.press("wheel=-4:200 wait=500")
        want("four clicks back", time="1/60")
        self.press("wheel=8:15 wait=500")  # the first four count once, the others three times
        want("a quick turn", time="1/2500")
        self.start(pick("A"))
        self.press("wheel=10:5 wait=500")  # faster than the screen is drawn. This list is too short for bigger steps
        want("ten clicks at once", aperture="F18")
        self.first(key4=self.words().index("aelHold"))
        self.press("centre:2500 wait=3000 > /dev/null 2>&1 & sleep 2")
        want("the exposure held", held="true")
        time.sleep(3)
        want("and let go", held="false")
        if (holds := re.findall(r"controls: hold (\d+)", open(f"{a.ROOT}/{self.name}.log", errors="replace").read())[-2:]) != ["1", "0"]:
            faults.append(f"the camera program heard hold {holds}")
        return self.say("buttons", faults)

    def sleep(self):
        """After 10 s without a button live view stops. The button that ends this does nothing else."""
        self.first(powerSave=10)
        time.sleep(14)
        faults = [] if self.look().get("dark") == "true" else ["it does not sleep"]
        if wrong := self.after(["DPAD_RIGHT"], dict(dark="false", open="PICTURE")):
            faults.append(f"the first press: {wrong}")
        if wrong := self.after(["DPAD_RIGHT"], dict(open="DIAL iso")):
            faults.append(f"the second press: {wrong}")
        return self.say("sleep", faults)

    def speed(self):
        """What a press costs, the least of several times: other programs of the machine disturb it."""
        self.shell("setprop log.tag.a5100-keys DEBUG; logcat -c")
        self.start([])
        for keys in ["MENU"] + ["DPAD_DOWN"] * 5 + ["MENU"], ["DPAD_RIGHT"] * 6 + ["BACK"], ["DPAD_LEFT", "BACK"], ["DPAD_UP"] * 3:
            for i in range(4):
                for k in keys:
                    self.shell(f"input keyevent KEYCODE_{k}; sleep 0.4")
        self.shell("setprop log.tag.a5100-keys INFO")
        seen = {}
        for key, ms, worked, drawing, objects, whole in re.findall(r"a5100-keys: (\w+): (\d+) ms, worked (\d+) us, drawing (\d+) us and (\d+) objects, in all (\d+) us", self.shell("logcat -d -s a5100-keys")):
            seen.setdefault(key, []).append([int(x) for x in (ms, worked, drawing, objects, whole)])
        print(f"{'key':12} times  ms until drawn, us worked, of these drawing, objects, us with what follows: the least of all")
        for key, all in seen.items():
            print(f"{key:12} {len(all):5} ", *(f"{min(x):7}" for x in zip(*all)))
        return True

    def red(self, colour=(255, 0, 0)):
        """How many points of live view have the colour of peaking, in the grey half of the picture. The other half has a red bar."""
        time.sleep(1.5)
        with tempfile.TemporaryDirectory() as t:
            subprocess.run([sys.executable, f"{os.path.dirname(os.path.abspath(__file__))}/android_shell.py", self.name, "screen", f"{t}/s.png"], timeout=30, check=True, stdout=subprocess.DEVNULL)
            return sum(p == colour for p in Image.open(f"{t}/s.png").convert("RGB").crop((0, 60, 540, 175)).get_flattened_data())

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
    results = [m.focused(c) if c in FOCUS else m.run(c) if c in CASES else getattr(m, c.replace("-", "_"))() for c in sys.argv[2:] or [*CASES, *FOCUS, *OTHERS]]
    print(f"{sum(results)} of {len(results)} good")
    sys.exit(not all(results))
