#!/usr/bin/env python3
"""Works playback (PhotosActivity.java) in the emulator with its buttons: puts photos into the machine, presses keys, looks at the screen and counts the files that are left.

playback_test.py NAME [CASE ..]    NAME: the machine of android_card.sh try, as for camera_app_test.py. It deletes the photos of the machine.
Each photo has a colour of its own in the upper left quarter, white in the lower right one and grey in the others. Three are from one day and three from the next."""
import functools, http.server, os, shutil, subprocess, sys, tempfile, threading, time
from PIL import Image, ImageChops
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_shell as a

APP, FOLDER, HERE = "local.a5100.camera", "/data/media/0/DCIM/Camera", os.path.dirname(os.path.abspath(__file__))
WIDTH, HEIGHT = 6000, 4000
COLOURS = {"red": (255, 0, 0), "green": (0, 160, 0), "blue": (0, 0, 255), "yellow": (230, 230, 0), "pink": (230, 0, 230), "cyan": (0, 230, 230)}
TAKEN = {"red": "2026:12:27 10:00", "green": "2026:12:27 10:01", "blue": "2026:12:27 10:02", "yellow": "2026:12:28 10:00", "pink": "2026:12:28 10:01", "cyan": "2026:12:28 10:02"}
SIX = [c + ".jpg" for c in COLOURS]
OUTSIDE, MOVIE = "/data/media/0/Pictures/outside.jpg", "/data/media/0/Movies/movie.mp4"  # the camera app saves movies there

MINE = "(relative_path LIKE 'DCIM/%' or relative_path LIKE 'Movies/%') and media_type in (1,3)"


class Wrong(Exception):
    pass


def insert(name):
    movie = name.endswith("mp4")
    return (f"content insert --uri content://media/external/{'video' if movie else 'images'}/media --bind _display_name:s:{name} --bind relative_path:s:{'Movies' if movie else 'DCIM/Camera'}/ "
            f"--bind mime_type:s:{'video/mp4' if movie else 'image/jpeg'} --bind owner_package_name:s:{APP}")


def write_photo(path, pixels, taken):
    """As from the camera, with its encoder. pixels: uyvy"""
    subprocess.run([f"{os.path.dirname(path)}/test_photo", path], input=pixels, check=True)
    data = open(path, "rb").read()
    open(path, "wb").write(data.replace(b"2026:12:28 23:20:00", taken.encode() + b":00"))


def make_photo(path, colour):
    r, g, b = COLOURS[colour]
    y, u, v = (int(min(255, x)) for x in (.299 * r + .587 * g + .114 * b, 128 - .169 * r - .331 * g + .5 * b, 128 + .5 * r - .419 * g - .081 * b))
    own, grey, white = (bytes(p) * (WIDTH // 4) for p in ([u, y, v, y], [128, 110, 128, 110], [128, 255, 128, 255]))
    write_photo(path, (own + grey) * (HEIGHT // 2) + (grey + white) * (HEIGHT // 2), TAKEN[colour])


class Machine:
    def __init__(self, name):
        self.name = name
        self.fresh = False  # whether the six photos are there as they were made
        self.folder = tempfile.mkdtemp()
        subprocess.run(["gcc", "-O2", "-o", f"{self.folder}/test_photo", f"{HERE}/test_photo.c"], check=True)
        handler = functools.partial(type("Quiet", (http.server.SimpleHTTPRequestHandler,), {"log_message": lambda *_: None}), directory=self.folder)
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)  # the machine sees it as 10.0.2.2
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        shutil.copy(f"{HERE}/../build/press", self.folder)
        self.host(f"wget -q -O /run/press http://10.0.2.2:{self.server.server_port}/press; chmod 755 /run/press")

    def host(self, command, seconds=60):
        """Beside Android, as root."""
        code, text = a.shell(self.name, command, seconds)
        if code is None:
            sys.exit(f"no answer: {command}")
        return text

    def user(self, command, seconds=90):
        """In Android as the user of its shell, with the words that Java programs need from the first Java program."""
        quoted = command.replace("'", "'\\''")
        return self.host("E=$(tr '\\0' '\\n' < /proc/$(pgrep -f '^zygote' | head -1)/environ | grep -E '^(ANDROID|BOOT|DEX|SYSTEM|STAND)[A-Z0-9_]*=' | tr '\\n' ' '); "
                         f"env PATH=/system/bin:/vendor/bin $E /usr/bin/nsenter -t {a.INIT} -r -m -p -i -u -S 2000 -G 2000 /system/bin/sh -c '{quoted}'", seconds)

    def files(self):
        return sorted(self.host(f"ls {FOLDER}").split())

    def put(self, *names):
        """Only these files are there afterwards. The entries come first and name the app as the owner, as if it had saved them: Android asks before an app deletes what is not its own."""
        self.user(f"am force-stop {APP}; content delete --uri content://media/external/file --where \"{MINE}\"")
        self.host(f"mkdir -p {FOLDER}; rm -rf {FOLDER}/*; rm -f {OUTSIDE} {MOVIE}")
        self.user("; ".join(insert(name) for name in names), 200)
        for name in names:
            self.fill(name, MOVIE if name.endswith("mp4") else f"{FOLDER}/{name}")
        self.user("content call --uri content://media --method scan_volume --arg external_primary")

    def fill(self, name, path):
        self.host(f"wget -q -O - http://10.0.2.2:{self.server.server_port}/{name} > {path}")

    def look(self):
        path = f"{self.folder}/screen.png"
        subprocess.run([sys.executable, f"{HERE}/android_shell.py", self.name, "screen", path], timeout=30, check=True, stdout=subprocess.DEVNULL)
        return Image.open(path).convert("RGB")

    def wait_for(self, true, seconds=20):
        """The screen, as soon as it is as wanted, or None."""
        stop = time.time() + seconds
        while time.time() < stop:
            s = self.look()
            if true(s):
                return s
            time.sleep(.5)

    def keys(self, *keys):
        """Presses of the camera's buttons, as its drivers report them (mainline/initramfs/press.c). An answer only counts when its question is on the screen, so each gets some time."""
        said = self.host("/run/press " + " wait=700 ".join(keys), 90)
        if "device" in said or "button" in said:
            sys.exit(f"press: {said}")

    def start(self):
        """From its first settings."""
        self.user(f"am force-stop {APP}")
        self.host(f"rm -f /data/data/{APP}/shared_prefs/playback.xml")
        self.again()

    def again(self):
        self.user(f"am force-stop {APP}; input keyevent KEYCODE_WAKEUP; am start -W -n {APP}/.PhotosActivity > /dev/null")

    def see(self, true, what, seconds=25):
        """The screen has to become like this."""
        s = self.wait_for(true, seconds)
        if s is None:
            shutil.copy(f"{self.folder}/screen.png", f"{a.ROOT}/playback-wrong.png")
            raise Wrong(f"not seen: {what}. The screen is in build/android/playback-wrong.png")
        return s

    def left(self, want):
        """These files have to be left, also some seconds later."""
        stop = time.time() + 15
        while time.time() < stop and self.files() != sorted(want):
            time.sleep(.5)
        time.sleep(2)
        if self.files() != sorted(want):
            raise Wrong(f"files left: {self.files()}, wanted: {sorted(want)}")


def differs(one, other):
    """How many points of two screens are not the same."""
    return sum(max(p) > 24 for p in ImageChops.difference(one, other).get_flattened_data())


def enlarged(m):
    """A photo is only deleted by a press after a question that can be seen, also while it is enlarged."""
    m.start()
    m.keys("right", "centre", "tele")
    before = m.wait_for(lambda s: any(max(abs(a - b) for a, b in zip(s.getpixel((100, 60)), c)) < 40 for c in COLOURS.values()))
    if before is None:
        raise Wrong("no enlarged photo")
    time.sleep(6)  # until it is sharp
    before = m.look()
    m.keys("menu")
    asked = m.wait_for(lambda s: differs(s, before) > 2000, 8)
    m.keys("centre")
    time.sleep(3)
    left = len(m.files())
    if left < 6 and asked is None:
        raise Wrong(f"{left} of 6 photos left, and no question on the screen")


CASES = {f.__name__: f for f in (enlarged,)}

if __name__ == "__main__":
    m = Machine(sys.argv[1])
    for c in COLOURS:
        make_photo(f"{m.folder}/{c}.jpg", c)
    m.user(f"settings put system screen_off_timeout 1800000; pm grant {APP} android.permission.READ_MEDIA_IMAGES; pm grant {APP} android.permission.READ_MEDIA_VIDEO; pm grant {APP} android.permission.CAMERA")
    names, bad = sys.argv[2:] or list(CASES), 0
    for name in names:
        if not m.fresh:
            m.put(*SIX)
            m.fresh = True
        try:
            CASES[name](m)
            print("good", name, flush=True)
        except Wrong as e:
            bad += 1
            m.fresh = False
            print("BAD ", name, e, flush=True)
    print(f"{len(names) - bad} of {len(names)} good")
    sys.exit(bad > 0)
