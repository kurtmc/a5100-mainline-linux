#!/usr/bin/env python3
"""Works the camera app in the emulator with its buttons, and compares what the stand-in for the camera (mainline/android/camera/stand_in.c) prints for each photo with what was set.

camera_app_test.py NAME [CASE ..]    NAME: the machine of android_card.sh try, started with a.camera=test. The app starts from its first settings for each case, so the cases do not depend on each other.
"cont", "quick" and "away" are about photos that follow each other faster than their files are made. They hold the shutter button by way of the machine's keyboard.
The case "closer" turns the wheel and presses the centre button with focus by hand, and wants to see the magnifier come and go. The case "peaking" takes no photo. It looks at the screen: focus peaking has to mark the edges of live view with the distance right, and nothing with it wrong.
"looks" chooses Creative Styles and Picture Effects, and wants to see live view lose its colour.
The case "dmf" holds the shutter button half way with mainline/initramfs/press.c, which "input keyevent" cannot do, and turns the wheel meanwhile.
"menu", "keys", "leave", "disp", "zebra", "touch_shutter", "sleep", "playing" and "review" ask the app what is open and set after each press (CameraActivity.dump). "buttons" presses the buttons and turns the wheel as the camera's drivers do it, with build/press.
"straight" presses it all at once with build/press, while Android is quick, late, busy or ended, and with something else in front of the picture: each press is one photo, and the camera takes it before Android asks if it may.
"raw", "rawjpeg" and "rawrow" look at the files in the photo folder, open the photo in Playback, and delete it there.
The cases "movie.." are in movie_test.py.
"speed" is no test: it prints what each press costs (Meter.java)."""
import base64, json, os, re, socket, subprocess, sys, tempfile, time
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_shell as a
import movie_test

APP = "local.a5100.camera"
PATIENCE = int(os.environ.get("PATIENCE", 5))  # all waiting times count so much more than on an idle computer. With several emulated machines at once one needs it


def zooms(closers):
    """What the magnifier did, wherever it was: it opens where the focus was found. On a slow machine it closes and opens again between two clicks of the wheel, that counts once."""
    return re.sub("(20)+", "20", "".join(c[0] for c in closers))


def until(seconds):
    return time.time() + seconds * PATIENCE


# The modes in which each setting counts. M with ISO Auto.
ORDER = [
    ("mode", "Auto P A S M"),
    ("scene", "SCN"),
    ("time", "S M"),
    ("aperture", "A M"),
    ("iso", "P A S M"),
    ("brighter", "P A S M"),
    ("drive", "Auto P A S M"),
    ("timer", "Auto P A S M"),  # these five only with the drive modes that they belong to
    ("step", "Auto P A S M"),
    ("series", "Auto P A S M"),
    ("whiteStep", "Auto P A S M"),
    ("order", "Auto P A S M"),
    ("lock", "Auto P A S M"),
    ("lockHalf", "Auto P A S M"),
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
    ("effect", "P A S M"),
    ("style", "P A S M"),  # these four without an effect
    ("contrast", "P A S M"),
    ("saturation", "P A S M"),  # not in black and white
    ("sharpness", "P A S M"),
    ("amber", "P A S M"),
    ("green", "P A S M"),
    ("flash", "Auto P A S M"),
    ("flashMore", "P A S M"),  # only with a flash mode that uses it
    ("info", "Auto P A S M"),
    ("grid", "Auto P A S M"),
    ("shape", "Auto P A S M"),
    ("movie", "Auto P A S M"),
    ("audio", "Auto P A S M"),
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
    ("volume", "Auto P A S M"),
    ("signals", "Auto P A S M"),
    ("powerSave", "Auto P A S M"),
    ("key1", "Auto P A S M"),  # the custom keys: down, left, right, centre, ?
    ("key2", "Auto P A S M"),
    ("key3", "Auto P A S M"),
    ("key4", "Auto P A S M"),
    ("key5", "Auto P A S M"),
]
AF_A, AF_C, DMF, MF = 1, 2, 3, 4  # steps from AF-S on
MODES = ["Auto", "P", "A", "S", "M", "SCN"]
JAVA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "mainline/android/app/src/local/a5100/camera/")


def places():
    """Where the menu has each setting, {key: (number of the page, row)}, made as Menu.java does it from what the app's source says: NAME = add("KEY", ..) and NAME.on(GROUP, page, row). A setting without a place is on the pages after Camera Settings."""
    text = open(JAVA + "Settings.java").read() + open(JAVA + "Looks.java").read()
    keys = dict(re.findall(r'(\w+) = (?:settings\.)?add\("(\w+)"', text))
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
        if name != "mode" and mode not in dict(ORDER)[name].split():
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


def photo(us=None, iso=None, f=None, off=None, white=0, flash=0, quality=95, distance=None, lines=None, half=0, x=None, y=None, noise=2, range=0, warmer=0, first=0, most=0, iso_most=None, **more):
    return dict(us=us, iso=iso, f=f, off=off, white=white, flash=flash, quality=quality, distance=distance, lines=lines, half=half, x=x, y=y, noise=noise, range=range, warmer=warmer, first=first, most=most, iso_most=iso_most, **more)


WHITE = ["BACK", "DPAD_LEFT", "DPAD_CENTER"]  # the last one of the row above the picture opens its dial
TUNED = 516, 648  # Sony's warm white tube, 3 steps to amber and 2 to green

# The scene needs 8000 us at f/1 and ISO 100: 1/50 s at f/3.5 and ISO 500 (f/3.5 is 3.56 in exact thirds of a stop). Case: keys, what each photo must be, how often the shutter button is pressed if it is not once, and what the stand-in's scene is like if it is not the usual one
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
    "sports": (pick("SCN", scene=1), [photo(3190, 3200, 350, 0, first=2000, most=16667)]),
    "macro": (pick("SCN", scene=2), [photo(8000, 3200, 560, 0, first=8000, most=33333)]),
    "landscape": (pick("SCN", scene=3), [photo(20005, 510, 350, 0, iso_most=800)]),
    "sunset": (pick("SCN", scene=4), [photo(20005, 400, 350, -1, white=6000)]),
    "night": (pick("SCN", scene=5), [photo(79360, 400, 350, -3, most=2000000, iso_most=400)], 1, "50000 0 0 1000"),
    "night_portrait": (pick("SCN", scene=6), [photo(20005, 510, 350, 0, flash=3, most=250000)]),
    "wheel_scene": (pick("SCN") + ["NAVIGATE_NEXT"] * 3 + ["BACK"], [photo(20005, 510, 350, 0, iso_most=800)]),
    "back_from_scene": (pick("SCN", scene=1) + ["MENU", "DPAD_UP", "DPAD_CENTER"] + ["DPAD_UP"] * 4 + ["DPAD_CENTER", "MENU"], [photo(20005, 510, 350, 0)]),  # what the scene has preset is gone in P
    # What the mode Auto recognises
    "auto_backlight": (pick("Auto"), [photo(20005, 810, 350, 2)], 1, "8000 0 8 1000"),
    "auto_moving": (pick("Auto"), [photo(4000, 2540, 350, 0, first=4000)], 1, "8000 400 0 1000"),
    "auto_near": (pick("Auto"), [photo(8000, 3200, 560, 0, first=8000)], 1, "8000 0 0 4000"),
    "p_moving": ([], [photo(20005, 510, 350, 0)], 1, "8000 400 0 1000"),  # only Auto does this
    "daylight": (pick("P", white=1), [photo(20005, 510, 350, 0, white=5200)]),
    **{name: (pick("P", white=steps), [photo(red=red, blue=blue, amber=0, green=0)]) for name, steps, red, blue in [("warm tube", 5, 504, 764), ("cool tube", 6, 628, 633), ("day tube", 7, 665, 454), ("daylight tube", 8, 743, 410), ("white flash", 9, 778, 397)]},
    "white field": (WHITE + ["DPAD_RIGHT"] * 5 + ["DPAD_CENTER"] + ["DPAD_RIGHT"] * 3 + ["DPAD_UP"] * 2 + ["DPAD_CENTER", "DPAD_RIGHT", "DPAD_LEFT"], [photo(red=TUNED[0], blue=TUNED[1], amber=3, green=2)]),  # each white balance keeps its own
    "white next": (WHITE + ["DPAD_CENTER", "DPAD_RIGHT", "DPAD_CENTER", "DPAD_RIGHT"], [photo(white=5200, amber=0, green=0)]),  # the fine tuning of AWB does not count for daylight
    "tuned": (pick("P", white=3, amber=2, green=-1), [photo(white=6000, red=798, blue=379, amber=2, green=-1)]),
    "flash": (pick("P", flash=2), [photo(20005, None, 350, flash=2, more=0)]),
    "flash_auto": (pick("P", flash=1), [photo(20005, None, 350, flash=1, more=0)]),
    "flash_slow": (pick("P", flash=3), [photo(20005, None, 350, flash=3, more=0)]),
    "flash_more": (pick("P", flash=2, flashMore=9), [photo(20005, None, 350, flash=2, more=6)]),  # it ends at +2 EV
    "flash_less": (pick("P", flash=1, flashMore=-4), [photo(20005, None, 350, flash=1, more=-4)]),
    "flash_scene": (pick("P", flash=2, flashMore=3) + ["MENU"] + ["DPAD_LEFT"] * PLACES["flashMore"][0] + ["DPAD_CENTER"] + ["DPAD_DOWN"] * 4 + ["DPAD_CENTER", "MENU"], [photo(10000, 1010, 350, 0, flash=2, more=0, first=10000, most=33333)]),  # Portrait: the flash stays, its light is the camera's business
    "end": (["NAVIGATE_PREVIOUS"] * 3 + ["NAVIGATE_NEXT"], [photo(20005, None, 400, 0)]),  # f/3.5 is the widest: clicks beyond it must not count
    "wide": (pick("P", shape=1), [photo(20005, 510, 350, 0, lines=3376)]),
    "medium": (pick("P", size=1), [photo(20005, 510, 350, 0, half=2)]),
    "small": (pick("P", size=2, quality=1), [photo(20005, 510, 350, 0, quality=85, half=1)]),
    "touch": (["TAP 100 300"], [photo(20005, None, 350, 0, lines=0, x=156, y=833)]),  # comes back in thousandths of live view, by way of Android's pixels of the photo
    "far": (pick("P", focus=MF) + ["NAVIGATE_PREVIOUS"] * 4 + ["BACK"], [photo(20005, 510, 350, 0, distance=800)], 1, "8000 0 0 1000"),  # the subject is somewhere else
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


# Case: keys, or the settings that are saved, and what the camera must be asked for: style, contrast, saturation, sharpness, effect
ANOTHER = ["MENU", "DPAD_UP", "DPAD_CENTER", "DPAD_DOWN", "DPAD_CENTER", "MENU"]  # the menu opens at the contrast, where it was, and the style is above it
LOOKS = {
    "style": (pick("P", style=1, contrast=2, saturation=-3, sharpness=1), [1, 2, -3, 1, 0]),
    "another style": (pick("P", style=1, contrast=2) + ANOTHER, [2, 0, 0, 0, 0]),
    "and back": (pick("P", style=1, contrast=2) + ANOTHER + ["MENU", "DPAD_CENTER", "DPAD_UP", "DPAD_CENTER", "MENU"], [1, 2, 0, 0, 0]),
    "saved": (dict(style=3, contrast=-1, contrast3=-1, contrast4=2), [3, -1, 0, 0, 0]),
    "black and white": (dict(style=5, contrast=1, saturation=2, sharpness=3), [5, 1, 0, 3, 0]),
    "effect": (pick("P", style=1, effect=9), [0, 0, 0, 0, 9]),
    "look in Auto": (dict(mode=0, style=1, contrast=2, effect=9), [0, 0, 0, 0, 0]),
    "look above the picture": (["BACK", "DPAD_LEFT", "DPAD_LEFT"] + ["NAVIGATE_NEXT"] * 3 + ["BACK"], [3, 0, 0, 0, 0]),  # beside the white balance, which is the last one in the row of settings
}


# Keys one after the other, and what has to be open or set then. The menu's first page is Camera Settings 1, its second line Scene Selection, which does not count in P
WAYS = [
    ("MENU", dict(open="MENU Camera Settings 1, Shoot Mode")),
    ("DPAD_DOWN", dict(open="MENU Camera Settings 1, Scene Selection")),
    ("DPAD_CENTER", dict(open="MENU Camera Settings 1, Scene Selection")),
    ("DPAD_UP DPAD_UP", dict(open="MENU Camera Settings 1, Quality")),
    ("NAVIGATE_NEXT", dict(open="MENU Camera Settings 1, Shoot Mode")),
    ("DPAD_RIGHT", dict(open="MENU Camera Settings 2, Record Setting")),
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
    # the field for its fine tuning. Up is green, and the wheel does the same as left and right
    ("DPAD_CENTER", dict(open="FIELD")),
    ("DPAD_LEFT DPAD_DOWN DPAD_DOWN", dict(open="FIELD", amber="B1", green="M2", white="AWB")),
    ("NAVIGATE_NEXT NAVIGATE_NEXT DPAD_UP DPAD_UP DPAD_UP", dict(open="FIELD", amber="A1", green="G1")),
    ("DPAD_CENTER", dict(open="DIAL white", amber="A1")),
    ("DPAD_CENTER BACK", dict(open="PICTURE", amber="A1")),
    ("BACK DPAD_LEFT DPAD_CENTER DPAD_CENTER MENU", dict(open="MENU Camera Settings 1, Shoot Mode")),
    ("MENU", dict(open="PICTURE")),
]
# What a custom key does, by the words of Keys.java
DOES = {
    "": dict(open="PICTURE"), "standard": dict(open="DIAL mode"), "fn": dict(open="FN drive"), "last": dict(open="DIAL iso"), "timer": dict(open="PICTURE", drive="Self-timer"),
    "aelToggle": dict(open="PICTURE", held="true"), "aelHold": dict(open="PICTURE", held="false"), "magnifier": dict(open="CLOSER"), "afMf": dict(open="PICTURE", focus="MF"), "afMfHold": dict(open="PICTURE", focus="AF-S"), "afOn": dict(open="PICTURE"),
}
KEYS = {1: "DPAD_DOWN", 2: "DPAD_LEFT", 3: "DPAD_RIGHT", 4: "DPAD_CENTER", 5: "BACK"}
# Ways into every situation, which half a press of the shutter button has to leave
OPEN = {"DIAL": ["DPAD_RIGHT"], "FN": ["BACK"], "SPOT": pick("P", area=4) + ["DPAD_CENTER"], "CLOSER": pick("P", focus=MF) + ["DPAD_CENTER"], "MENU": ["MENU", "DPAD_DOWN"], "VALUES": ["MENU", "DPAD_CENTER", "DPAD_DOWN"], "FIELD": WHITE + ["DPAD_CENTER"]}
OTHERS = ["cont", "quick", "away", "service", "presets", "ael", "closer", "peaking", "dmf", "af-s", "af-a", "face", "lock", "custom", "reset", "looks", "menu", "keys", "leave", "disp", "zebra", "full-card", "saved-settings", "too-early", "touch_shutter", "flash_sign", "buttons", "shutter", "sleep", "falling-asleep", "playing", "review", "straight", "row", "full", "early-review"]  # functions of Machine, "raw", "rawjpeg", "rawrow"]


def near(got, want):
    return want is None or abs(got - want) <= max(abs(want) * 0.03, 0)


class Machine:
    def __init__(self, name):
        self.name = name

    def android(self, command, seconds=30):
        quoted = command.replace("'", "'\\''")
        return a.shell(self.name, f"nsenter -t {a.INIT} -r -m -p -i -u /system/bin/sh -c '{a.ENVIRONMENT} {quoted}'", seconds * PATIENCE)[1]

    def shell(self, command, seconds=30):
        quoted = command.replace("'", "'\\''")
        words = "$(tr '\\0' '\\n' < /proc/$(pgrep -f '^zygote' | head -1)/environ | grep -E '^(ANDROID|BOOT|DEX|SYSTEM|STAND)[A-Z0-9_]*=')"  # read out here: the user 2000 may not, and Java programs end without a word
        return a.shell(self.name, f"env PATH=/system/bin:/vendor/bin {words} /usr/bin/nsenter -t {a.INIT} -r -m -p -i -u -S 2000 -G 2000 /system/bin/sh -c '{quoted}'", seconds * PATIENCE)[1]

    def beside(self, command, seconds=30):
        """In the system around Android"""
        return a.shell(self.name, command, seconds)[1]

    def printed(self):
        text = open(f"{a.ROOT}/{self.name}.log", errors="replace").read()
        drive = [dict(zip("warmer wait first most iso_most".split(), map(int, d))) for d in re.findall(r"photo \d+ drive: warmer (-?\d+), (\d+) photos wait, first (\d+), most (\d+), ISO most (\d+)", text)]
        light = [dict(noise=int(n), range=int(r)) for n, r in re.findall(r"photo \d+ light: noise (\d+), range (\d+)", text)]  # printed after each photo
        measure = [dict(zip("red blue amber green".split(), map(int, m))) for m in re.findall(r"photo \d+ measure: red (\d+), blue (\d+), amber (-?\d+), green (-?\d+)", text)]
        flash = [dict(more=int(m), ready=int(r)) for m, r in re.findall(r"photo \d+ flash: more (-?\d+), ready (\d+)", text)]
        return [dict(zip("us iso f off white flash quality distance lines half x y".split(), map(int, m)), **more, **driven, **white, **lit) for more, driven, white, lit, m in zip(light, drive, measure, flash,
                re.findall(r"photo \d+: (\d+) us, ISO (\d+), f/(\d+), (-?\d+) thirds off, white (\d+), flash (\d+), quality (\d+), distance (\d+), lines (\d+), half (\d+), focus at (\d+) (\d+)", text))]

    def start(self, keys):
        self.first()
        if keys:
            self.shell(f"input {keys[0].lower()}" if keys[0].startswith("TAP") else f"input keyevent {' '.join('KEYCODE_' + k for k in keys)}")

    def begin(self):
        """Starts the app, and waits until it hears the buttons and has live view."""
        self.shell(f"input keyevent KEYCODE_WAKEUP; am start -W -n {APP}/.CameraActivity > /dev/null")
        stop = until(40)
        while time.time() < stop and self.look().get("ready") != "true":
            time.sleep(0.3)

    def scene(self, words):
        a.shell(self.name, f"echo {words} > /dev/a5100/new-scene; mv /dev/a5100/new-scene /dev/a5100/scene")

    def saved(self):
        return int(self.android("ls /data/media/0/DCIM/Camera /data/media/0/DCIM/Card/*MSDCF 2> /dev/null | grep -ci jpg").split()[-1])

    def key(self, name, *downs):
        """A key of the machine itself, with QEMU's name for it, goes down (True) or up (False). That comes at once. "input keyevent" starts a Java program, which takes up to 20 s on a busy computer."""
        with socket.socket(socket.AF_UNIX) as s:
            s.connect(f"{a.ROOT}/{self.name}.qmp")
            answers = s.makefile()
            answers.readline()
            for down in None, *downs:
                key = dict(type="key", data=dict(down=down, key=dict(type="qcode", data=name)))
                s.sendall(json.dumps(dict(execute="qmp_capabilities") if down is None else {"execute": "input-send-event", "arguments": dict(events=[key])}).encode() + b"\n")
                answers.readline()

    def hold(self, enough):
        """The shutter button stays down until there are enough photos. "volumedown" is the one that both QEMU and the app know."""
        before = len(self.printed())
        self.key("volumedown", True)
        stop = until(10)
        while len(self.printed()) < before + enough and time.time() < stop:
            time.sleep(0.2)
        self.key("volumedown", False)

    def several(self, case, keys, do, least):
        """At least so many photos come from what "do" does. All of them are saved, and most were taken while the file of another one was still being made: a file takes 12 s here."""
        self.scene("8000 0 0 1000 12")
        before, files = len(self.printed()), self.saved()
        self.start(keys)
        time.sleep(1.2)
        do()
        self.come(before + least)
        time.sleep(1.5)
        got = self.printed()[before:]
        stop, new = until(5 + 4 * len(got)), 0
        while time.time() < stop and new < len(got):
            time.sleep(1)
            new = self.saved() - files
        self.scene("8000 0 0 1000 2")
        waited = sum(g["wait"] > 0 for g in got)
        good = least <= len(got) == new == len(self.printed()) - before and waited >= least - 1
        print("good" if good else "BAD ", case, f"{len(got)} photos, {waited} of them while others waited for their files, {new} saved", flush=True)
        return good

    def come(self, photos):
        stop = until(6)
        while time.time() < stop and len(self.printed()) < photos:
            time.sleep(0.2)

    def quickly(self, photos, *then):
        """A press as soon as the camera has taken the photo before it. The app remembers only one press that comes earlier."""
        before = len(self.printed())
        for i in range(photos):
            self.key("volumedown", True, False)
            self.come(before + i + 1)
        for key in then:
            self.key(key, True, False)

    def cont(self):
        return self.several("cont", pick("P", drive=1), lambda: self.hold(6), 6)

    def quick(self):
        return self.several("quick", [], lambda: self.quickly(3), 3)

    def away(self):
        """Playback comes before the files are ready."""
        return self.several("away", [], lambda: self.quickly(2, "audioplay"), 2)

    def service(self):
        """Android's camera service ends while live view runs, and needs longer to come back than the app waits at first. Live view and photos come back by themselves, and a press in between is a photo as soon as it can be."""
        self.first()
        before = len(self.printed())
        self.android("i=0; while [ $i -lt 25 ]; do kill -9 $(pidof cameraserver) 2>/dev/null; i=$((i+1)); sleep 0.2; done")
        self.key("volumedown", True, False)
        wrong = self.after([], dict(ready="true"), 20)
        self.come(before + 1)
        early = len(self.printed()) - before
        self.shell("input keyevent KEYCODE_CAMERA")
        self.come(before + early + 1)
        photos = len(self.printed()) - before
        return self.say("service", ([f"no live view: {wrong}"] if wrong else []) + ([f"{early} photos after a press while the service was away"] if early != 1 else []) + ([f"{photos - early} photos instead of 1"] if photos != early + 1 else []))

    def presets(self):
        """What a scene or HDR has chosen is shown, and no button changes it. The photographer's own choice comes back."""
        faults = []
        for settings, keys, want in [
                (dict(drive=100, range=12), "", dict(drive="Single Shooting")), (None, "DPAD_LEFT", dict(open="PICTURE")), (None, "BACK", dict(open="FN focus")), (dict(drive=100), "", dict(drive="Cont. Bracket")),
                (dict(mode=5, scene=1), "", dict(drive="Cont. Shooting", focus="AF-C", flash="Flash Off")), (None, "BACK", dict(open="FN scene")), (None, "DPAD_RIGHT", dict(open="FN area")), (None, "BACK DPAD_LEFT", dict(open="PICTURE"))]:
            if settings:
                self.first(**settings)
            if wrong := self.after(keys.split(), want):
                faults.append(f"{settings or ''} {keys}: {wrong}, not {want}")
        return self.say("presets", faults)

    def ael(self):
        """AEL with the focus: what was sharp stays so, whatever comes in front of the camera. If it only holds the exposure, the photo focuses again."""
        faults = []
        for lock, want in (1, 1000), (0, 2000):
            self.first(key4=self.words().index("aelToggle"), lock=lock)
            before = len(self.printed())
            if wrong := self.after(["DPAD_CENTER"], dict(held="true")):
                faults.append(f"not held: {wrong}")
            time.sleep(2 * PATIENCE)  # it finds the focus
            self.scene("8000 0 0 2000")
            self.shell("sleep 1; input keyevent KEYCODE_CAMERA")
            stop = until(15)
            while time.time() < stop and len(self.printed()) <= before:
                time.sleep(0.3)
            self.scene("8000 0 0 1000")
            if [g["distance"] for g in self.printed()[before:]] != [want]:
                faults.append(f"lock {lock}: {self.printed()[before:]}, not at {want}")
        return self.say("ael", faults)

    def look(self):
        """What the app says is open and set."""
        return dict(re.findall(r"a5100 (\w+): ([^\r\n]*)", self.shell(f"dumpsys activity {APP}/.CameraActivity")))

    def after(self, keys, want, seconds=8):
        """Presses, and waits until the app is as it has to be. Returns what is different."""
        if keys:
            self.shell("input keyevent " + " ".join("KEYCODE_" + k for k in keys))
        stop = until(seconds)
        while True:
            now = self.look()
            wrong = {k: now.get(k) for k, v in want.items() if now.get(k) != v}
            if not wrong or time.time() > stop:
                return wrong
            time.sleep(0.3)

    def shows(self, line, seconds):
        """Waits inside the machine until the app says this. Asked from outside, each answer takes some seconds on a busy computer."""
        return "seen" in self.shell(f"end=$(($(date +%s) + {seconds * PATIENCE})); until dumpsys activity {APP}/.CameraActivity | grep -q '{line}' && echo seen; do [ $(date +%s) -gt $end ] && break; done", seconds + 10)

    def say(self, case, faults):
        print("BAD " if faults else "good", case, *(f"\n   {f}" for f in faults), flush=True)
        return not faults

    def first(self, playback=None, **settings):
        """The app starts with these numbers as its settings, as if they had been chosen before. Without Power Save: a slow machine needs more than the minute, and the first key would only wake the app."""
        self.shell(f"am force-stop {APP}")
        if playback is not None:
            self.save("playback", playback)
        self.save("settings", dict(powerSave=0) | settings)
        self.begin()

    def save(self, file, settings):
        lines = "".join(f'<int name="{k}" value="{v}" />' for k, v in settings.items())
        d = f"/data/data/{APP}"
        self.android(f"mkdir -p {d}/shared_prefs; echo '<?xml version=\"1.0\" encoding=\"utf-8\"?><map>{lines}</map>' > {d}/shared_prefs/{file}.xml; chown -R $(stat -c %u:%g {d}) {d}/shared_prefs; chmod 771 {d}/shared_prefs; chmod 660 {d}/shared_prefs/{file}.xml")
        a.shell(self.name, f"pkill -9 -f '^{APP}( |$)'; true")  # Android starts the app again at once, because it is the home screen, and that process has read the old file. Another one takes its place

    def saved_settings(self):
        """The app starts with every value of every setting saved: in start number n each one has its value number n, and begins again after its last. Playback opens and closes each time. The app itself says what there is to set.
        A slow machine starts 16 times, with 16 values out of each longer list, the first and the last among them."""
        self.first({})
        lists = [(file, key, [int(v) for v in values.split(", ")]) for file, key, values in re.findall(r"(settings|playback) (\w+) \[(.*?)\]", self.shell(f"dumpsys activity {APP}/.CameraActivity values"))]
        faults, most = [] if len(lists) > 60 else [f"only {len(lists)} settings"], max(len(v) for _, _, v in lists)
        starts = min(16, most) if PATIENCE > 2 else most
        for n in range(starts):
            files = dict(settings=dict(spotX=n % 3 * 500, spotY=n // 3 % 3 * 500, zone=n % 9), playback={})
            for file, key, v in lists:
                value = files[file][key] = v[n % len(v) if len(v) <= starts else n * (len(v) - 1) // (starts - 1)]
                if key in ("contrast", "saturation", "sharpness", "amber", "green"):  # each style and each white balance has its own
                    files[file] |= {f"{key}{i}": value for i in range(-1, 30)}
            if PATIENCE > 2 and files["settings"]["powerSave"] == 10:
                files["settings"]["powerSave"] = 60  # it would sleep before it is asked
            self.android("logcat -b events -c")
            self.first(files["playback"], **files["settings"])
            wrong = self.after([], dict(ready="true"), 1) or self.after(["MEDIA_PLAY_PAUSE"], dict(open="PLAYBACK")) or self.after(["MEDIA_PLAY_PAUSE"], dict(open="PICTURE", ready="true"), 20)
            ended = [l for l in self.android("logcat -b events -d").splitlines() if APP in l and ("am_crash" in l or "am_anr" in l)]
            if wrong or ended:
                faults.append(f"start {n}: {wrong} {ended[:1]}")
            if len(faults) == 5:
                break
        self.first({})
        return self.say("saved-settings", faults)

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
            self.first(**{f"key{b}": self.words().index(w) for b, w in some.items()}, **(dict(flash=2) if "flashMore" in some.values() else {}))  # without the flash there is no Flash Comp.
            for b, w in some.items():
                want = DOES.get(w, dict(open=f"DIAL {w}"))
                if wrong := self.after([KEYS[b]], want):
                    faults.append(f"{KEYS[b]} with {w or 'nothing'}: {wrong}, not {want}")
                back = KEYS[b] if w in ("timer", "aelToggle", "afMf") else "FOCUS"  # a second press ends these, half a press of the shutter button all others
                if wrong := self.after([back], dict(open="PICTURE", held="false", focus="AF-S", drive="Single Shooting")):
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
        """The bright end of the grey ramp gets dark stripes. The machine's screen has only 16 steps for each colour, so they are not exactly as dark as in colour.h."""
        faults = []
        for by, good in (0, lambda n: n < 100), (1, lambda n: n > 3000):
            self.start(pick("P", zebra=by))
            stop, n = until(20), None
            while time.time() < stop and (n is None or not good(n)):
                n = self.red(lambda p: max(p) < 64, 440)
            if not good(n):
                faults.append(f"{n} dark points with step {by}")
        return self.say("zebra", faults)

    def touch_shutter(self):
        self.start(pick("P", touch=1))
        before = len(self.printed())
        self.shell("input tap 400 200")
        stop = until(15)
        while time.time() < stop and len(self.printed()) <= before:
            time.sleep(0.3)
        got = self.printed()[before:]
        return self.say("touch_shutter", [] if len(got) == 1 and near(got[0]["x"], 625) else [f"got {got}"])

    def flash_sign(self):
        """The lightning next to the battery: nothing without the flash, and else whether it is up and charged."""
        faults = []
        for settings, scene, keys, want in [(dict(flash=0), None, [], "none"), (dict(flash=2), None, [], "ready"), (None, None, ["CAMERA"], "empty"), (None, None, [], "ready"), (None, "8000 0 0 1000 2 0", [], "down"), (None, "8000 0 0 1000", [], "ready")]:
            if settings:
                self.first(**settings)
            if scene:
                self.scene(scene)
            if wrong := self.after(keys, dict(flashSign=want), 12):
                faults.append(f"{settings or scene or keys or 'later'}: {wrong}, not {want}")
        self.scene("8000 0 0 1000")
        return self.say("flash_sign", faults)

    def review(self):
        """The photo is shown after it was saved, and goes by itself, or with a button, which does its own work, too."""
        faults = []
        for end, want, by, seconds in ("", "PICTURE", 1, 12), ("right", "DIAL iso", 2, 5):  # it is shown for 5 s, and for 10 s
            self.start(pick("P", review=by) + ["CAMERA"])
            if not self.shows("reviews: 1", 25):
                faults.append("no photo to see")
            if end:
                self.key(end, True, False)
            if wrong := self.after([], dict(reviewing="false", open=want), seconds):
                faults.append(f"after {end or 'waiting'}: {wrong}")
        taken = len(self.printed())
        self.start(pick("P", review=-1) + ["CAMERA"])
        self.come(taken + 1)
        if wrong := self.after([], dict(unsaved="0", reviews="0"), 20):
            faults.append(f"it is off: {wrong}")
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
        self.press(f"right:{1200 * max(1, round(PATIENCE / 2))} wait=1500")
        at = int(self.look()["iso"])
        if at < (250 if PATIENCE > 2 else 500):  # the app leaves out what comes late
            faults.append(f"a held button only came to ISO {at}")
        self.press("half wheel=3:200 wait=300")
        want("half, then the wheel", open="PICTURE")
        self.start(pick("S"))
        self.press("wheel=4:200 wait=500")
        want("four clicks", time="1/160")
        self.press("wheel=-4:200 wait=500")
        want("four clicks back", time="1/60")
        for _ in range(5):
            took = re.search(r"wheel: (\d+) ms", self.press("wheel=8:15 wait=500"))  # the first four count once, the others three times
            if not took or int(took[1]) < 250:
                break
            self.start(pick("S"))  # that was no quick turn, the computer is busy
        want("a quick turn", time="1/2500")
        self.start(pick("A"))
        self.press("wheel=10:5 wait=500")  # faster than the screen is drawn. This list is too short for bigger steps
        want("ten clicks at once", aperture="F18")
        self.first(key4=self.words().index("aelHold"))
        self.press(f"centre:{round(2500 * PATIENCE)} wait=3000 > /dev/null 2>&1 & sleep 2")
        want("the exposure held", held="true")
        time.sleep(3)
        want("and let go", held="false")
        for _ in range(round(10 * PATIENCE)):  # its lines come later than the app's answer
            if (holds := re.findall(r"controls: hold (\d+)", open(f"{a.ROOT}/{self.name}.log", errors="replace").read())[-2:]) == ["1", "0"]:
                break
            time.sleep(0.5)
        else:
            faults.append(f"the camera program heard hold {holds}")
        return self.say("buttons", faults)

    def shutter(self):
        """The shutter button as the camera's driver reports it: half way it looks for the focus, all the way it takes a photo. That holds on the home screen, in playback and while the app sleeps, too."""
        faults = []
        home = "am start -a android.intent.action.MAIN -c android.intent.category.HOME > /dev/null; sleep 3"
        for what, before, steps, photos in [
                ("live view, half", "", "half:1500 wait=2500", 0), ("live view", "", "half:2500 wait=1500 full:300 wait=2500", 1), ("live view, all at once", "", "half:500 wait=40 full:300 wait=3500", 1),
                ("asleep, half", "SLEEP", "half:1500 wait=2500", 0), ("asleep", "SLEEP", "half:3500 wait=2500 full:300 wait=3500", 1), ("asleep, all at once", "SLEEP", "half:500 wait=40 full:300 wait=4500", 1),
                ("home, half", home, "half:3000 wait=6000", 0), ("home", home, "half:9000 wait=7000 full:300 wait=4500", 1), ("playback", "input keyevent KEYCODE_MEDIA_PLAY_PAUSE; sleep 3", "half:9000 wait=7000 full:300 wait=4500", 1)]:
            nap = 60 if PATIENCE > 2 else 10  # a busy machine needs more than 10 s to say how the app is, which sleeps again by then
            self.first(powerSave=nap if before == "SLEEP" else 0)
            if before == "SLEEP":
                if not self.shows("dark: true", nap + 3):
                    faults.append(f"{what}: it does not sleep")
            elif before:
                self.shell(before)
            taken = len(self.printed())
            self.press(steps, 40)
            self.come(taken + photos)
            got = self.printed()[taken:]
            if wrong := self.after([], dict(ready="true", dark="false", open="PICTURE", half="false")):  # not ready: live view is gone, and all else follows from that
                faults.append(f"{what}: {wrong}")
            if len(got) != photos or photos and got[0]["distance"] != 1000:
                faults.append(f"{what}: photos {[(g['us'], g['distance']) for g in got]}, not {photos} in focus")
        return self.say("shutter", faults)

    def straight(self):
        """The camera hears the shutter button before Android (mainline/initramfs/trigger.h). One press is one photo, and one file, whatever Android does meanwhile."""
        faults, all_at_once, stop = [], "half:500 wait=70 full:300 wait=3000", "kill -STOP $app"
        log = lambda: open(f"{a.ROOT}/{self.name}.log", errors="replace").read()
        busy = "for i in 1 2 3 4 5 6 7 8; do timeout 12 sh -c 'while :; do :; done' & done; sleep 1; "
        stands = lambda end: f"(app=$(pgrep -f '^{APP}( |$)'); d=/dev/input/press-keys-gpio; until head -c 16 $d > /dev/null; do sleep 0.1; done; {stop}; sleep 3; {stop.replace('-STOP', end)}) > /dev/null 2>&1 & "  # from the half way on. Without the app live view stands still, too, and a second later the button does nothing by itself any more
        for what, settings, before, steps, direct, want in [
                ("quick", {}, "", all_at_once, True, {}),
                ("half first", {}, "", "half:2500 wait=1500 full:300 wait=2500", True, {}),
                ("one of a series", dict(drive=1), "", "half:400 wait=70 full:100 wait=3000", True, {}),
                ("all processors busy", {}, busy, all_at_once, True, {}),
                ("the app stands still", {}, stands("-CONT"), all_at_once, True, {}),
                ("the app ends", {}, stands("-9"), all_at_once + " wait=5000", True, {}),
                ("after the wheel", dict(mode=3), "", "wheel=4:200 " + all_at_once, None, dict(us=6250)),
                ("a menu", {}, "", "menu wait=1500 " + all_at_once, False, {}),
                ("the self-timer", dict(drive=2, timer=2), "", all_at_once + " wait=3000", False, {}),
                ("a movie", {}, "", "movie wait=3000 " + all_at_once + " movie wait=1000", False, None)]:
            self.first(**settings)
            time.sleep(1)
            photos, files, said = len(self.printed()), self.saved(), len(log())
            if before:
                self.beside(before + "true")
            self.press(steps, 40)
            self.come(photos + (want is not None))
            if what == "the app ends":
                self.begin()
            wrong = self.after([], dict(ready="true", half="false", unsaved="0"), 20)
            stop = until(8)
            while time.time() < stop and self.saved() - files < (want is not None):
                time.sleep(0.5)
            got, new, text = self.printed()[photos:], self.saved() - files, log()[said:]
            at_once = re.findall(r"press (\d+): photo (\d+) at once, after (\d+) ms", text)
            claimed = re.findall(r"press (\d+): Android asks for photo (\d+), (\d+) ms", text)
            settled = re.findall(r"another setting than Android wants[^\r\n]*", self.shell("logcat -d -t 400"))
            print(f"   {what}: the camera began {[int(x[2]) for x in at_once]} ms after the button, Android asked after {[int(x[2]) for x in claimed]} ms", *re.findall(r"left to Android: [^\r\n]*", text), flush=True)
            if len(got) != (want is not None) or new != len(got) or wrong:
                faults.append(f"{what}: {len(got)} photos, {new} saved, {wrong}")
            elif want and not all(near(got[0][k], v) for k, v in want.items()):
                faults.append(f"{what}: {got}, not {want}")
            if direct is not None and direct != bool(at_once) or [x[:2] for x in at_once] != [x[:2] for x in claimed]:
                faults.append(f"{what}: at once {at_once}, asked for {claimed}")
            if settled:
                faults.append(f"{what}: {settled}")
        return self.say("straight", faults)

    def row(self):
        """In Cont. the camera takes one photo after the other by itself while its button is down, and the app asks for each of them, in their order. Presses that are quicker than a photo are photos, too, and playback right behind them takes nothing away."""
        faults, log = [], lambda: open(f"{a.ROOT}/{self.name}.log", errors="replace").read()
        for what, settings, steps, least, most in [
                ("held", dict(drive=1), "half:4200 wait=900 full:2600 wait=5000", 6, 99), ("a short press", dict(drive=1), "half:1200 wait=900 full:60 wait=3500", 1, 1),
                ("three quick presses", {}, "half:1700 wait=900 full:50 wait=90 full:50 wait=90 full:50 wait=5000", 3, 3), ("playback right behind", dict(drive=1), "half:1900 wait=900 full:900 wait=60 play wait=5000", 2, 99)]:
            self.first(**settings)
            time.sleep(1)
            photos, files, said = len(self.printed()), self.saved(), len(log())
            self.press(steps, 40)
            if "play" in steps:
                self.key("audioplay", True, False)
            wrong = self.after([], dict(ready="true", half="false", unsaved="0"), 30)
            stop = until(10)
            while time.time() < stop and self.saved() - files < len(self.printed()) - photos:
                time.sleep(0.5)
            got, new, text = len(self.printed()) - photos, self.saved() - files, log()[said:]
            by_button = [int(n) for n in re.findall(r"press \d+: photo (\d+)(?: at once|, number)", text)]
            claimed = [int(n) for n in re.findall(r"press \d+: Android asks for photo (\d+), \d+ ms", text)]
            late = [int(t) for t in re.findall(r"press \d+: Android asks for photo \d+, (\d+) ms", text)]
            print(f"   {what}: {got} photos, {len(by_button)} of them by the button, {new} saved, Android asked after {late} ms", *re.findall(r"left to Android: [^\r\n]*", text), flush=True)
            if not least <= got <= most or new != got or wrong:
                faults.append(f"{what}: {got} photos, {new} saved, {wrong}")
            if len(by_button) != got or claimed != by_button:
                faults.append(f"{what}: taken {by_button}, asked for {claimed}")
        return self.say("row", faults)

    def full(self):
        """A finger that hits the button again and again, more often than there is room for photos. Once there is no room the presses are nothing, and above all no photos many seconds later. Only the first one may be late: if the app stands still, that is a photo as soon as it can be. Afterwards a press is a photo again."""
        self.first()
        self.scene("8000 0 0 1000 12")
        log = lambda: open(f"{a.ROOT}/{self.name}.log", errors="replace").read()
        before, files, said = len(self.printed()), self.saved(), len(log())
        self.press("half:4600 wait=900 " + "full:60 wait=150 " * 16 + "wait=300", 40)
        time.sleep(1)
        self.scene("8000 0 0 1000 2")
        wrong = self.after([], dict(ready="true", half="false", unsaved="0"), 60)
        time.sleep(1)
        row, text = len(self.printed()) - before, log()[said:]
        first = re.findall(r"press (\d+): (?:photo|left|Android)", text)[:1]
        late = [f"{ms} ms" for press, ms in re.findall(r"press (\d+): Android asks for photo \d+, a new one, (\d+) ms", text) if int(ms) > 2000 and [press] != first]
        self.key("volumedown", True, False)
        self.come(before + row + 1)
        last = len(self.printed()) - before - row
        stop = until(10)
        while time.time() < stop and self.saved() - files < row + last:
            time.sleep(0.5)
        new = self.saved() - files
        print(f"   {row} photos, {len(late)} of them late, {last} with the next press, {new} saved", flush=True)
        return self.say("full", ([f"{row} photos"] if row < 3 else []) + ([f"late photos: {late}"] if late else []) + ([f"{last} photos with the next press"] if last != 1 else []) + ([f"{new} saved"] if new != row + last else []) + ([f"{wrong}"] if wrong else []))

    def early_review(self):
        """Auto Review shows the photo long before its file is there, and only once. The button that took it may still be pressed."""
        self.first(review=2)
        self.scene("8000 0 0 1000 12")
        faults, files = [], self.saved()
        self.press("half:6000 wait=70 full:5900 wait=100 > /dev/null 2>&1 & true")
        if not self.shows("reviews: 1", 8) or self.saved() != files:
            faults.append(f"nothing to see before the file: {self.look().get('reviews')} times, {self.saved() - files} saved")
        if wrong := self.after([], dict(unsaved="0", reviews="1", reviewing="false"), 25):
            faults.append(f"later: {wrong}")
        self.scene("8000 0 0 1000 2")
        return self.say("early-review", faults)

    def falling_asleep(self):
        """The button goes down just before, while or just after the app falls asleep. It takes its photo each time, and is up again."""
        self.first(powerSave=10)
        faults = []
        for ms in range(9800, 10301, 100):
            self.after([], dict(unsaved="0"), 20)  # until then the app does not sleep
            taken = len(self.printed())
            self.press(f"half:50 wait={ms} half:500 wait=40 full:300 wait=500", 40)
            self.come(taken + 1)
            wrong = self.after([], dict(ready="true", half="false"))
            if wrong or len(self.printed()) != taken + 1:
                faults.append(f"after {ms} ms: {len(self.printed()) - taken} photos, {wrong}")
        return self.say("falling-asleep", faults)

    def sleep(self):
        """After 10 s without a button live view stops. The button that ends this does nothing else."""
        self.first(powerSave=10)
        faults = [] if self.shows("dark: true", 14) else ["it does not sleep"]
        self.key("right", True, False)
        if wrong := self.after([], dict(dark="false", open="PICTURE")):
            faults.append(f"the first press: {wrong}")
        self.key("right", True, False)
        if wrong := self.after([], dict(open="DIAL iso")):
            faults.append(f"the second press: {wrong}")
        return self.say("sleep", faults)

    def playing(self):
        """Playback lies over live view. The playback button and the way back out of it bring live view again, with the same settings, and the shutter button takes a photo from there. It sleeps like the rest of the app."""
        self.first(powerSave=60 if PATIENCE > 2 else 10, iso=400)
        faults = []
        for keys, want in [("MEDIA_PLAY_PAUSE", "PLAYBACK"), ("DPAD_LEFT", "PLAYBACK"), ("ZOOM_OUT", "PLAYBACK"), ("BACK", "PICTURE"), ("MEDIA_PLAY_PAUSE", "PLAYBACK"), ("MENU", "PLAYBACK"), ("MEDIA_PLAY_PAUSE", "PICTURE"), ("MENU", "MENU Camera Settings 1, Shoot Mode"), ("MEDIA_PLAY_PAUSE", "PLAYBACK")]:
            if wrong := self.after([keys], dict(open=want, iso="400", dark="false")):
                faults.append(f"{keys}: {wrong}")
        time.sleep(63 if PATIENCE > 2 else 14)
        if self.look().get("dark") != "true":
            faults.append("playback does not sleep")
        if wrong := self.after(["DPAD_LEFT"], dict(open="PLAYBACK", dark="false")):
            faults.append(f"awake: {wrong}")
        taken, files = len(self.printed()), self.saved()
        self.shell("input keyevent KEYCODE_CAMERA")
        self.come(taken + 1)
        if wrong := self.after([], dict(open="PICTURE", ready="true", unsaved="0"), 20):
            faults.append(f"after the photo: {wrong}")
        if (photos := len(self.printed()) - taken) != 1 or self.saved() != files + 1:
            faults.append(f"{photos} photos instead of 1, {self.saved() - files} saved")
        return self.say("playing", faults)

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

    def red(self, good=lambda p: p == (255, 0, 0), left=0):
        """How many points of live view have the colour of peaking, in the grey half of the picture. The other half has a red bar."""
        time.sleep(1.5)
        with tempfile.TemporaryDirectory() as t:
            subprocess.run([sys.executable, f"{os.path.dirname(os.path.abspath(__file__))}/android_shell.py", self.name, "screen", f"{t}/s.png"], timeout=30 * PATIENCE, check=True, stdout=subprocess.DEVNULL)
            return sum(good(p) for p in Image.open(f"{t}/s.png").convert("RGB").crop((left, 60, 540, 175)).get_flattened_data())

    def peaking(self):
        """The screen of the emulator is up to ten seconds late, so this waits for what has to come. The bar whose edges count is not always in sight, so nothing marked has to be seen three times."""
        self.start(pick("P", focus=MF))
        stop, right, wrong = until(20), 0, [1]
        while time.time() < stop and right <= 100:
            right = self.red()
        self.shell("input keyevent " + " ".join(["KEYCODE_NAVIGATE_PREVIOUS"] * 10 + ["KEYCODE_BACK"]))  # half a dioptre away
        stop = until(25)
        while time.time() < stop and any(wrong[-3:]):
            wrong.append(self.red())
        good = right > 100 and not any(wrong[-3:])
        print("good" if good else "BAD ", "peaking", f"{right} points marked with the right distance, then {wrong[1:]}", flush=True)
        return good

    def custom(self):
        """Measures the middle of the picture with the centre button, then takes a photo with that. The lamp of the stand-in has 5200 K."""
        before = len(self.printed())
        self.start(WHITE + ["DPAD_RIGHT"] * 12 + ["DPAD_CENTER", "DPAD_CENTER"])
        time.sleep(4)
        self.shell("input keyevent KEYCODE_CAMERA")
        stop = until(25)
        while time.time() < stop and len(self.printed()) == before:
            time.sleep(0.3)
        got = self.printed()[before:]
        good = len(got) == 1 and near(got[0]["red"], 684) and near(got[0]["blue"], 433) and got[0]["white"] == 0
        print("good" if good else "BAD ", "custom", "" if good else f"\n   got  {got}", flush=True)
        return good

    def reset(self):
        """Every white balance has a fine tuning of its own, and Camera Settings Reset forgets all of them."""
        self.first(white=1, amber=2, amber5=4, green5=-3)  # AWB and Daylight
        faults = [f"after {keys}: {wrong}, not {want}" for keys, want in [
            (WHITE, dict(open="DIAL white", white="AWB", amber="A2", green="0")),
            (["DPAD_RIGHT"], dict(white="Daylight", amber="A4", green="M3")),
            (["DPAD_LEFT"], dict(white="AWB", amber="A2", green="0")),
            (["MENU", "DPAD_LEFT", "DPAD_UP", "DPAD_CENTER", "DPAD_DOWN", "DPAD_CENTER", "MENU"], dict(open="PICTURE", white="AWB", amber="0")),
            (WHITE + ["DPAD_RIGHT"], dict(white="Daylight", amber="0", green="0")),
        ] if (wrong := self.after(keys, want))]
        return self.say("reset", faults)

    def closer(self):
        look = lambda: re.findall(r"closer (\d+ at \d+ \d+)", open(f"{a.ROOT}/{self.name}.log", errors="replace").read())
        before = len(look())
        self.start(pick("P", focus=MF) + ["NAVIGATE_NEXT"])  # two times larger, and back after 2 s
        time.sleep(6)
        self.shell("; sleep 1.5; ".join("input keyevent KEYCODE_" + k for k in ["DPAD_CENTER", "DPAD_CENTER", "DPAD_RIGHT", "DPAD_CENTER"]))  # the stand-in only sees what stays for a picture
        want, stop = ["2 at 500 500", "0 at 0 0", "2 at 500 500", "4 at 500 500", "4 at 550 500", "0 at 0 0"], until(15)
        while time.time() < stop and look()[before:] != want:
            time.sleep(0.5)
        good = look()[before:] == want
        print("good" if good else "BAD ", "closer", "" if good else f"\n   got  {look()[before:]}\n   want {want}", flush=True)
        return good

    def closers(self):
        return re.findall(r"closer (\d+ at \d+ \d+)", open(f"{a.ROOT}/{self.name}.log", errors="replace").read())

    def holds(self):
        return [int(h) for h in re.findall(r"live view holds (\d+)", open(f"{a.ROOT}/{self.name}.log", errors="replace").read())]

    def half(self):
        """Holds the shutter button half way until let_go(), and returns when the app knows it. No fixed time: a busy machine needs seconds for each key."""
        self.press("half:90000 > /dev/null 2>&1 &")
        return not self.after([], dict(half="true"), 30)

    def let_go(self):
        a.shell(self.name, "kill $(pidof press)")

    def held(self, case, keys, rest, then, want, closer=None, hold=None):
        """The keys, then half a press, so many seconds for the focus, more keys, and the photo while the button is still held. closer: what the magnifier has to do. hold: whether live view keeps the exposure."""
        before, looks = len(self.printed()), len(self.closers())
        self.start(keys)
        arrived = self.half()
        time.sleep(rest)
        if then:  # none that Android handles itself, as WAKEUP: then it lets go of the held button
            self.shell(f"input keyevent {' '.join('KEYCODE_' + k for k in then)}; sleep 3", 60)
        self.shell("input keyevent KEYCODE_CAMERA", 60)
        stop = until(40)
        while time.time() < stop and len(self.printed()) <= before:
            time.sleep(0.3)
        self.let_go()
        got = self.printed()[before:]
        good = arrived and len(got) == 1 and all(near(got[0][k], v) for k, v in want.items() if k != "off") and (closer is None or zooms(self.closers()[looks:]) == zooms(closer)) and hold in (None, self.holds()[-1])
        print("good" if good else "BAD ", case, "" if good else f"\n   got  {got} {self.closers()[looks:]} {self.holds()[-1:]} half press {arrived}\n   want {want} {closer} {hold}\n   the app: {self.look()}", flush=True)
        return good

    def focused(self, case):
        keys, want = FOCUS[case]
        look = lambda: re.findall(r"focus at (\d+) (\d+)\n(?:photo \d+ (?!focus).*\n)*photo \d+ focus: mode (\d+), size (\d+) (\d+), on (\d+), early (\d+), by (-?\d+), live view holds (\d+)", open(f"{a.ROOT}/{self.name}.log", errors="replace").read())
        before = len(look())
        self.start(keys)
        self.shell("sleep 1.2; input keyevent KEYCODE_CAMERA", 60)
        stop = until(60)  # a slow machine is still busy with the keys
        while time.time() < stop and len(look()) <= before:
            time.sleep(0.3)
        got = [dict(zip("x y mode size high on early by hold".split(), map(int, m))) for m in look()[before:]]
        good = len(got) == 1 and all(abs(got[0][k] - v) <= 1 if v > 1 else got[0][k] == v for k, v in want.items())  # Android's pixels of the photo are finer than thousandths, but not a multiple
        print("good" if good else "BAD ", case, "" if good else f"\n   got  {got}\n   want {want}", flush=True)
        return good

    def af_s(self):
        """Half a press holds the exposure, and in AF-A no longer once the subject has moved and the camera follows it."""
        return self.held("af-s", pick("P"), 6, [], photo(20005, 510, 350), hold=1)

    def af_a(self):
        return self.held("af-a", pick("P", focus=AF_A), 14, [], photo(20005, 510, 350), hold=0)

    def log(self):
        return open(f"{a.ROOT}/{self.name}.log", errors="replace").read()

    def green(self, x, y, half):
        """Whether there is a green frame around this place of live view, on a screen that may be ten seconds late."""
        stop, box = until(15), (max(x - half, 0), max(y - half, 0), x + half, y + half)
        with tempfile.TemporaryDirectory() as t:
            while time.time() < stop:
                subprocess.run([sys.executable, f"{os.path.dirname(os.path.abspath(__file__))}/android_shell.py", self.name, "screen", f"{t}/s.png"], timeout=30 * PATIENCE, check=True, stdout=subprocess.DEVNULL)
                if sum(g > 200 and r < 120 and b < 120 for r, g, b in Image.open(f"{t}/s.png").convert("RGB").crop(box).get_flattened_data()) > 60:
                    return True
        return False

    def drawn_face(self, *at):
        a.shell(self.name, f"echo {' '.join(map(str, at))} > /dev/a5100/face" if at else "rm -f /dev/a5100/face")

    def wait(self, pattern, seconds, since):
        """The first match in what the stand-in has printed since then."""
        stop = until(seconds)
        while not (m := re.search(pattern, self.log()[since:])) and time.time() < stop:
            time.sleep(0.3)
        return m

    def face(self):
        """A drawn face is found, the focus is on it, and it is forgotten when it has gone."""
        begin = len(self.log())
        self.drawn_face(420, 190, 45)
        self.start(pick("P"))
        found = self.wait(r"face 1 of 1 at (\d+) (\d+), size (\d+)", 20, begin)
        self.half()
        framed = self.green(420, 190, 75)
        self.let_go()
        self.drawn_face()
        gone = self.wait(r"face 0 of 0", 20, begin)
        good = bool(found and gone and framed) and abs(int(found[1]) - 656) < 30 and abs(int(found[2]) - 528) < 50
        print("good" if good else "BAD ", "face", "" if good else f"found {found and found.groups()}, green {framed}, gone {bool(gone)}", flush=True)
        return good

    def lock(self):
        """Center Lock-on AF: the centre button begins it, and it stays with what moves away. The app also starts with it."""
        self.first(lockOn=1)
        starts = self.look().get("ready") == "true"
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
        good = bool(starts and began and photo and gone) and photo[1] == "1" and abs(int(photo[2]) - 687) < 30 and abs(int(photo[3]) - 600) < 45
        print("good" if good else "BAD ", "lock", "" if good else f"starts with it {starts}, began {bool(began)}, in the photo {photo and photo.groups()}, lost {bool(gone)}", flush=True)
        return good

    def dmf(self):
        return self.held("dmf", pick("P", focus=DMF), 6, ["NAVIGATE_NEXT"] * 8 + ["NAVIGATE_PREVIOUS"] * 2, photo(20005, 510, 350, distance=1120), ["2 at 500 500", "0 at 0 0"])

    def looks(self):
        """What the photo is asked for, for each of LOOKS. Then live view: the bars in its lower half must lose their colour with black and white."""
        printed = lambda: [list(map(int, re.findall(r"-?\d+", l))) for l in re.findall(r"photo \d+ looks: (.*)", open(f"{a.ROOT}/{self.name}.log", errors="replace").read())]
        good = True
        for case, (keys, want) in LOOKS.items():
            before = len(printed())
            self.first(**keys) if isinstance(keys, dict) else self.start(keys)
            self.shell("sleep 1.2; input keyevent KEYCODE_CAMERA")
            stop = until(20)  # a photo that comes later would count for the next case
            while time.time() < stop and len(printed()) == before:
                time.sleep(0.3)
            good &= self.say(case, [] if printed()[before:] == [want] else [f"got {printed()[before:]}, not {want}"])
        for case, style, want in ("live view in colour", 0, True), ("live view in black and white", 5, False):
            self.first(style=style)
            stop, coloured = until(12), -1
            while time.time() < stop and (coloured > 20000) != want or coloured < 0:
                with tempfile.TemporaryDirectory() as t:
                    subprocess.run([sys.executable, f"{os.path.dirname(os.path.abspath(__file__))}/android_shell.py", self.name, "screen", f"{t}/s.png"], timeout=30 * PATIENCE, check=True, stdout=subprocess.DEVNULL)
                    coloured = sum(max(p) - min(p) > 60 for p in Image.open(f"{t}/s.png").convert("RGB").crop((0, 190, 540, 350)).get_flattened_data())
            good &= self.say(case, [] if (coloured > 20000) == want else [f"{coloured} coloured points"])
        return good

    def pictures(self):
        """The files in the photo folder. One that is not complete is hidden."""
        return set(re.findall(r"\S+\.(?:JPG|DNG)", self.android("ls /data/media/0/DCIM/Card/*MSDCF")))

    def types(self):
        """What Android's list of photos says about them: {name: type}. Out of a copy: a second program that opens the list itself takes the newest changes away from Android, which then can delete nothing."""
        text = self.android("cd /data/local/tmp; cp /data/data/com.android.providers.media.module/databases/external.db* .; sqlite3 external.db \"select _display_name, mime_type from files where mime_type like 'image/%'\"; rm -f external.db*")
        return dict(re.findall(r"(\S+)\|(image/\S+)", text))

    def soon(self, true, seconds):
        stop = until(seconds)
        while not (got := true()) and time.time() < stop:
            time.sleep(0.5)
        return got

    def shown(self, x, y):
        """The colour of a place of the screen."""
        with tempfile.TemporaryDirectory() as t:
            subprocess.run([sys.executable, f"{os.path.dirname(os.path.abspath(__file__))}/android_shell.py", self.name, "screen", f"{t}/s.png"], timeout=30 * PATIENCE, check=True, stdout=subprocess.DEVNULL)
            return Image.open(f"{t}/s.png").convert("RGB").getpixel((x, y))

    def changed(self, new):
        """Those of these files that are not what the camera has made"""
        sums = {k: s for s, k in re.findall(r"([0-9a-f]{32})  .*/(\S+)", self.android(f"md5sum {' '.join('/data/media/0/DCIM/Card/*MSDCF/' + k for k in new)}"))}
        given = {k.upper(): s for s, k in re.findall(r"([0-9a-f]{32})  .*/test(\.\S+)", a.shell(self.name, "md5sum /usr/share/camera/test.*")[1])}
        return [k for k in new if sums.get(k) != given[k[-4:]]]

    def too_early(self):
        """Presses while the camera takes a photo, which lasts 4 s here. Three of them are photos later, and only one if the photographer then does something else or half presses the button and lets it go."""
        faults, press = [], "half:120 wait=20 full:60 wait=180 "
        self.first(mode=3, time=4000000)
        for what, steps, photos in ("six presses", press * 6, 4), ("four presses and half a press", press * 4 + "half:100 wait=200", 2), ("four presses and the wheel", press * 4 + "wheel=1 wait=200", 2):
            before = len(self.printed())
            self.press(steps, 40)
            self.come(before + photos)
            self.come(before + photos + 1)  # one too many would come now
            if (got := len(self.printed()) - before) != photos:
                faults.append(f"{what}: {got} photos, not {photos}")
            if wrong := self.after([], dict(unsaved="0", ready="true", half="false"), 30):
                faults.append(f"{what}: {wrong}")
        return self.say("too-early", faults)

    def full_card(self):
        """The card has room for one photo with its raw picture and half of the next. The first one is whole. Nothing is left of the second, and the app says so. With room again it goes on."""
        card, before, faults = movie_test.CARD, self.pictures(), []
        self.first(quality=302)
        both = sum(int(n) for n in self.beside("stat -c %s /usr/share/camera/test.*").split() if n.isdigit()) >> 10
        self.android("logcat -c")
        self.beside(f"truncate -s $(($(df -k {card} | tail -1 | awk '{{print $4}}') - {both + 900}))K {card}/fill; sync")
        try:
            self.quickly(2)
            if wrong := self.after([], dict(unsaved="0", ready="true"), 40):
                faults.append(f"after two photos: {wrong}")
            new = self.pictures() - before
            if sorted(k[-4:] for k in new) != [".DNG", ".JPG"] or len({k[:-4] for k in new}) != 1 or self.changed(new):
                faults.append(f"files {sorted(new)}, changed {self.changed(new)}")
            if (said := self.android("logcat -d -s a5100:E").count(": not saved")) != 1:
                faults.append(f"said {said} times that a photo is not saved")
            if left := self.android("ls /dev/a5100/raw; ls -A /data/media/0/DCIM/Card/*MSDCF | grep pending").split():
                faults.append(f"left: {left}")
        finally:
            self.beside(f"rm -f {card}/fill")
        self.quickly(1)
        if not self.soon(lambda: len(self.pictures() - before) == len(new) + 2, 40):
            faults.append(f"with room again: {sorted(self.pictures() - before)}")
        return self.say("full-card", faults)

    def with_raw(self, case, quality, ends, photos=1):
        """Each photo becomes files with these ends. Playback shows them as one photo, enlarges it, and deletes all of them."""
        # The test's pictures all have one old date, movies have the clock's: one of an earlier case would stay the last in Playback
        self.shell("content delete --uri content://media/external/file --where \"_display_name like '%.MP4'\"")
        begin, before, faults = len(self.log()), self.pictures(), []
        types = {".DNG": "image/x-adobe-dng", ".JPG": "image/jpeg"}
        fresh = lambda: self.pictures() - before
        a.shell(self.name, "echo > /dev/a5100/raw/9.dng; chmod 666 /dev/a5100/raw/9.dng")  # as if the app had been ended before it saved a photo
        self.first(quality=quality)
        self.scene(f"8000 0 0 1000 {2 if photos == 1 else 12}")  # several files are made at the same time
        time.sleep(1)
        self.quickly(photos)
        self.soon(lambda: len(fresh()) >= len(ends) * photos, 20 + 10 * photos)
        self.scene("8000 0 0 1000 2")
        new = fresh()
        stems = sorted({k[:-4] for k in new})
        if (heard := re.findall(r"photo \d+ raw: (\d)", self.log()[begin:])) != [str(quality - 300)] * photos:
            faults.append(f"the camera heard {heard}")
        if sorted(new) != sorted(s + e for s in stems for e in ends) or len(stems) != photos:
            return self.say(case, faults + [f"files {sorted(new)}"])
        if not self.soon(lambda: {(k, types[k[-4:]]) for k in new} <= set(self.types().items()), 15):
            faults.append(f"Android's list has {self.types()}")
        if wrong := self.changed(new):
            faults.append(f"changed on the way: {wrong}")
        if left := self.android("ls /dev/a5100/raw").split():
            faults.append(f"still in memory: {left}")
        # The picture in test.dng is a chart, with yellow where test.jpg is green
        want = (lambda c: min(c[:2]) > 200 > 160 > c[2]) if ".JPG" not in ends else lambda c: c[1] > 200 > 60 > max(c[0], c[2])
        self.android(f"rm -f /data/data/{APP}/shared_prefs/playback.xml")
        self.android(f"kill -9 $(pidof {APP})")  # it keeps the settings of an earlier case in its memory
        self.shell(f"am start -W -n {APP}/.PhotosActivity > /dev/null")
        for what, keys, at in ("", "sleep 1", (150, 90)), (", enlarged", "input keyevent KEYCODE_ZOOM_IN KEYCODE_DPAD_LEFT KEYCODE_DPAD_UP; sleep 2", None):
            self.shell(keys)
            if at and not self.soon(lambda: want(self.shown(*at)), 30):
                faults.append(f"Playback shows {self.shown(*at)}{what}")
        if case == "raw" and not self.soon(lambda: re.search(r"part of \S+\.DNG in quarters", self.android("logcat -d -s a5100")), 20):
            faults.append("it is not enlarged out of the JPEG file in the DNG file")
        for i in range(photos):
            if i:
                self.shell(f"am force-stop {APP}; am start -W -n {APP}/.PhotosActivity > /dev/null; sleep 2")  # the newest again
            else:
                self.shell("input keyevent KEYCODE_MENU; sleep 1")  # leaves the enlarged photo
            self.shell("input keyevent KEYCODE_HELP; sleep 1.5; input keyevent KEYCODE_DPAD_UP KEYCODE_DPAD_CENTER")
            if not self.soon(lambda: len(fresh()) == len(ends) * (photos - i - 1), 15):
                faults.append(f"after deleting {i + 1}: {sorted(fresh())}")
        return self.say(case, faults)

    def raw(self):
        return self.with_raw("raw", 301, [".DNG"])

    def rawjpeg(self):
        return self.with_raw("rawjpeg", 302, [".DNG", ".JPG"])

    def rawrow(self):
        return self.with_raw("rawrow", 302, [".DNG", ".JPG"], 3)

    def run(self, case):
        keys, want, *more = CASES[case]
        presses, scene = more + [1, None][len(more):]
        if scene:
            self.scene(scene)
        before = len(self.printed())
        self.start(keys)
        self.shell(("sleep 4; " if scene else "sleep 1.2; ") + "; sleep 0.8; ".join(["input keyevent KEYCODE_CAMERA"] * presses), 60)
        stop = until(20 + 6 * len(want))  # a photo that comes later would count for the next case
        while time.time() < stop and len(self.printed()) < before + len(want):
            time.sleep(0.3)
        time.sleep(1)  # one too many would come now
        got = self.printed()[before:]
        if scene:
            self.scene("8000 0 0 1000")
        good = len(got) == len(want) and all(near(g[k], v) if k != "off" else v is None or g[k] == v for g, w in zip(got, want) for k, v in w.items())
        print("good" if good else "BAD ", case, "" if good else f"\n   got  {got}\n   want {want}\n   the app: {self.look()}", flush=True)
        return good


if __name__ == "__main__":
    m = Machine(sys.argv[1])
    m.shell("settings put system screen_off_timeout 1800000")
    m.android("cmd media.camera set-watchdog 0")  # an emulated camera may need longer than the 10 s after which Android ends its camera service
    m.android("; ".join(f"pm grant {APP} android.permission.{p}" for p in ("CAMERA", "READ_MEDIA_IMAGES", "READ_MEDIA_VIDEO")))
    results = [m.focused(c) if c in FOCUS else m.run(c) if c in CASES else movie_test.CASES[c](m) if c in movie_test.CASES else getattr(m, c.replace("-", "_"))() for c in sys.argv[2:] or [*CASES, *FOCUS, *OTHERS, *movie_test.CASES]]
    print(f"{sum(results)} of {len(results)} good")
    sys.exit(not all(results))
