#!/usr/bin/env python3
"""Works playback (PhotosActivity.java) in the emulator with its buttons: puts photos and a movie into the machine, presses keys, looks at the screen and counts the files that are left.

playback_test.py NAME [CASE ..]    NAME: the machine of android_card.sh try, as for camera_app_test.py. It deletes the photos of the machine.
Each photo has a colour of its own in the upper left quarter, white in the lower right one and grey in the others. Three are from one day and three from the next."""
import base64, functools, http.server, io, os, re, shutil, subprocess, sys, tempfile, threading, time
from PIL import Image, ImageChops, ImageFilter, ImageOps, ImageStat
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_shell as a

APP, FOLDER, HERE = "local.a5100.camera", "/data/media/0/DCIM/Camera", os.path.dirname(os.path.abspath(__file__))
WIDTH, HEIGHT = 6000, 4000
COLOURS = {"red": (255, 0, 0), "green": (0, 160, 0), "blue": (0, 0, 255), "yellow": (230, 230, 0), "pink": (230, 0, 230), "cyan": (0, 230, 230)}
TAKEN = {"red": "2026:12:27 10:00", "green": "2026:12:27 10:01", "blue": "2026:12:27 10:02", "yellow": "2026:12:28 10:00", "pink": "2026:12:28 10:01", "cyan": "2026:12:28 10:02"}
SIX = [c + ".jpg" for c in COLOURS]
ORANGE, GREY, WHITE, BLACK = (255, 140, 26), (110, 110, 110), (255, 255, 255), (0, 0, 0)
PATIENCE = max(1, int(os.environ.get("PATIENCE", 2)) / 2)  # as for camera_app_test.py: on a busy computer one Java program needs 50 s, and Android's first look at its 250 sounds more than 5 minutes
BAR, CELL = 52, 147  # the index with 12 images, see PhotosActivity.java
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

    def host(self, command, seconds=120):
        """Beside Android, as root."""
        code, text = a.shell(self.name, command, seconds * PATIENCE)
        if code is None:
            sys.exit(f"no answer: {command}")
        return text

    def user(self, command, seconds=300):
        """In Android as the user of its shell, with the words that Java programs need from the first Java program."""
        quoted = command.replace("'", "'\\''")
        return self.host("E=$(tr '\\0' '\\n' < /proc/$(pgrep -f '^zygote' | head -1)/environ | grep -E '^(ANDROID|BOOT|DEX|SYSTEM|STAND)[A-Z0-9_]*=' | tr '\\n' ' '); "
                         f"env PATH=/system/bin:/vendor/bin $E /usr/bin/nsenter -t {a.INIT} -r -m -p -i -u -S 2000 -G 2000 /system/bin/sh -c '{quoted}'", seconds)

    def files(self):
        return sorted(self.host(f"ls {FOLDER} | cat").split())  # cat: without colours

    def put(self, *names):
        """Only these files are there afterwards. The entries come first and name the app as the owner, as if it had saved them: Android asks before an app deletes what is not its own."""
        self.user(f"am force-stop {APP}; content delete --uri content://media/external/file --where \"{MINE}\"")
        self.host(f"mkdir -p {FOLDER}; chown 1023:1023 {FOLDER}; chmod 770 {FOLDER}; rm -rf {FOLDER}/*; rm -f {OUTSIDE} {MOVIE}")  # as Android makes it. In a folder of root's it forgets a photo, but its file stays
        self.user("; ".join(insert(name) for name in names))  # not at once: with six Java programs more, the machine's Android fell over
        for name in names:
            self.fill(name, MOVIE if name.endswith("mp4") else f"{FOLDER}/{name}")
        self.user("content call --uri content://media --method scan_volume --arg external_primary")

    def fill(self, name, path):
        self.host(f"wget -q -O - http://10.0.2.2:{self.server.server_port}/{name} > {path}; chown 1023:1023 {path}; chmod 660 {path}")  # Android writes into it when a photo is rotated

    def keep_log(self, name):
        """What Android said until this case failed, for whoever looks for the reason."""
        with open(f"{a.ROOT}/playback-{self.name}-{name}-{time.strftime('%H%M')}.log", "w") as f:
            f.write(self.host(f"/usr/bin/nsenter -t {a.INIT} -r -m -p -i -u /system/bin/logcat -d -v time -b all -t 3000"))

    def look(self):
        path = f"{self.folder}/screen.png"
        subprocess.run([sys.executable, f"{HERE}/android_shell.py", self.name, "screen", path], timeout=30, check=True, stdout=subprocess.DEVNULL)
        return Image.open(path).convert("RGB")

    def snapshot(self):
        """The screen as Android itself takes it, for example for its list of the last apps."""
        self.user("screencap -p /data/local/tmp/snapshot.png")
        text = self.host(f"base64 /proc/{a.INIT}/root/data/local/tmp/snapshot.png | tr -d '\\n'; echo; rm /proc/{a.INIT}/root/data/local/tmp/snapshot.png")
        return Image.open(io.BytesIO(base64.b64decode(max(text.split(), key=len)))).convert("RGB")

    def wait_for(self, true, seconds=20):
        """The screen, as soon as it is as wanted, or None."""
        stop = time.time() + seconds * PATIENCE
        while time.time() < stop:
            s = self.look()
            if true(s):
                return s
            time.sleep(.5)

    def keys(self, *keys):
        """Presses of the camera's buttons, as its drivers report them (mainline/initramfs/press.c). An answer only counts when its question is on the screen, so each gets some time."""
        said = self.host("/run/press " + " wait=700 ".join(keys))
        if "device" in said or "button" in said:
            sys.exit(f"press: {said}")

    def start(self):
        """From its first settings."""
        self.user(f"am force-stop {APP}")
        self.host(f"rm -f /data/data/{APP}/shared_prefs/playback.xml")
        self.again()

    def again(self):
        """With CAMERA=1 playback is the one that the playback button opens over live view. All cases hold there, too."""
        inside = os.environ.get("CAMERA")
        self.user(f"am force-stop {APP}; input keyevent KEYCODE_WAKEUP; am start -W -n {APP}/.{'CameraActivity' if inside else 'PhotosActivity'} > /dev/null")
        if inside:
            self.user(f"for i in $(seq 60); do dumpsys activity {APP}/.CameraActivity | grep -q 'a5100 ready: true' && break; sleep 0.5; done; input keyevent KEYCODE_MEDIA_PLAY_PAUSE")

    def see(self, true, what, seconds=60):
        """The screen has to become like this."""
        s = self.wait_for(true, seconds)
        if s is None:
            shutil.copy(f"{self.folder}/screen.png", f"{a.ROOT}/playback-wrong.png")
            raise Wrong(f"not seen: {what}. The screen is in build/android/playback-wrong.png")
        return s

    def left(self, want):
        """These files have to be left, also some seconds later."""
        stop = time.time() + 15 * PATIENCE
        while time.time() < stop and self.files() != sorted(want):
            time.sleep(.5)
        time.sleep(2)
        if self.files() != sorted(want):
            raise Wrong(f"files left: {self.files()}, wanted: {sorted(want)}")


def near(s, x, y, colour):
    """Whether the screen has this colour at this place."""
    return max(abs(a - b) for a, b in zip(s.getpixel((x, y)), colour)) < 40


def differs(one, other):
    """How many points of two screens are not the same."""
    return sum(max(p) > 24 for p in ImageChops.difference(one, other).get_flattened_data())


def every(*tests):
    return lambda s: all(t(s) for t in tests)


def shows(name):
    """One photo on the whole screen."""
    return lambda s: near(s, 185, 90, COLOURS[name]) and near(s, 455, 90, GREY) and near(s, 455, 270, WHITE)


def strips(s):
    """Facts above and below the photo, on a dark ground."""
    return near(s, 400, 8, (41, 41, 41)) and near(s, 260, 350, (41, 41, 41))


def filled(name):
    return lambda s: all(near(s, x, y, COLOURS[name]) for x, y in ((200, 60), (500, 60), (500, 300)))


def cell(name, row, column, chosen=False):
    """A photo in the index with 12 images, and whether it has the frame."""
    x, y = BAR + CELL * column, 98 * row
    return lambda s: near(s, x + 40, y + 30, COLOURS[name]) and any(near(s, x + 60, y + d, ORANGE) for d in (0, 1)) == chosen  # the frame begins between two lines of the screen


def lines(many, at):
    """A menu or a question with so many lines, and which one is chosen (Choice.java)."""
    y = 360 - 38 * many
    return lambda s: near(s, 93, y + 38 * at + 19, ORANGE) and near(s, 540, y - 30, (20, 20, 20))


def said(s):
    """Something is written in the middle of the screen."""
    return near(s, 320, 162, (40, 40, 40))


CANCEL = lines(2, 1)


def changes(case):
    """The next case needs its photos again."""
    def then(m):
        m.fresh = False
        case(m)
    then.__name__ = case.__name__
    return then


def moves(m):
    """The last photo comes first. Left goes to the older ones, right and the wheel to the next, and after the last comes the first."""
    m.start()
    m.see(shows("cyan"), "the last photo")
    for key, name in ("left", "pink"), ("wheel=-1", "yellow"), ("wheel=1", "pink"), ("right", "cyan"), ("right", "red"), ("left", "cyan"):
        m.keys(key)
        m.see(shows(name), f"{name} after {key}")


def display(m):
    """The up button: facts, then the histogram with the white part blinking, then only the picture."""
    m.start()
    sharp_edge = lambda s: near(s, 317, 90, COLOURS["cyan"]) and near(s, 323, 90, GREY)  # not the small picture that comes first
    facts = m.see(every(shows("cyan"), strips, sharp_edge), "strips with facts above and below")
    m.keys("up")
    histogram = lambda s: near(s, 100, 60, COLOURS["cyan"]) and near(s, 400, 8, (40, 40, 40)) and near(s, 300, 300, BLACK)
    m.see(every(histogram, lambda s: near(s, 300, 200, WHITE)), "the histogram")
    m.see(every(histogram, lambda s: near(s, 300, 200, BLACK)), "the white part of the picture black in turn")
    m.see(every(histogram, lambda s: near(s, 300, 200, WHITE)), "the white part white again")
    m.keys("up")
    m.see(every(shows("cyan"), lambda s: near(s, 400, 8, GREY) and near(s, 260, 350, GREY)), "only the picture")
    m.keys("up")
    m.see(lambda s: differs(s, facts) < 1500, "the facts again")


def enlarged(m):
    """Zoom lever, arrows and wheel. And a photo is only deleted by a press after a question that can be seen: on 3420079 Menu asked here, but nothing was on the screen."""
    m.start()
    m.keys("tele", "tele", "tele", *["left", "up"] * 2)
    m.see(filled("cyan"), "the arrows move the part")
    m.keys("wheel=-1")
    m.see(filled("pink"), "the wheel shows the same part of another photo")
    m.keys("menu", "centre")
    m.see(shows("pink"), "Menu leaves the enlarged photo")
    m.left(SIX)
    m.keys("tele", "help")
    m.see(CANCEL, "a question over the enlarged photo")
    m.keys("centre")
    m.left(SIX)
    m.keys("centre")
    m.see(shows("pink"), "the centre button leaves the enlarged photo")
    m.keys("tele", "wide", "wide")
    m.see(cell("pink", 1, 1, True), "the index after zooming out")


@changes
def sharp(m):
    """The parts of a photo that are decoded one by one have to make the right picture, also in a rotated photo. Each is compared with what this computer makes of the file."""
    m.put("bars.jpg", "side.jpg")
    m.start()
    for name in "side.jpg", "bars.jpg":
        photo = ImageOps.exif_transpose(Image.open(f"{m.folder}/{name}")).convert("RGB")
        w, h = photo.size
        whole = photo.resize((360 * w // h, 360))
        want = Image.new("RGB", (640, 360))
        want.paste(whole, ((640 - whole.width) // 2, 0))
        m.see(lambda s: off(s.crop((0, 40, 640, 320)), want.crop((0, 40, 640, 320))) < 4, f"{name} whole and sharp")
        m.keys("tele", "tele", "up")
        high = h // 4  # a quarter of it is on the screen, and the middle has moved by an eighth of the photo
        wide = min(w, high * 640 // 360)
        x, y = (w - wide) // 2, h * 375 // 1000 - high // 2
        piece = photo.crop((x, y, x + wide, y + high)).resize((360 * wide // high, 360))
        want.paste(piece, ((640 - piece.width) // 2, 0))
        m.see(lambda s: off(s.crop((160, 0, 600, 300)), want.crop((160, 0, 600, 300))) < 4, f"{name} enlarged and sharp")
        m.keys("centre", "left")


def off(screen, want):
    """How far the screen is from a picture, in 255ths. The graphics chip has 16 steps for each colour, makes those in between from a pattern of points, and rounds up a little (mainline/mesa/chip/chip.c)."""
    soft = ImageFilter.BoxBlur(2)
    return sum(ImageStat.Stat(ImageChops.difference(screen.filter(soft), want.point(lambda v: min(255, round(v * 17 / 16 - 1))).filter(soft))).mean) / 3


def openings(m):
    """The photo is made for the whole screen, also when Playback opens while Android's bars are still there."""
    for _ in range(6):
        m.host(f"/usr/bin/nsenter -t {a.INIT} -r -m -p -i -u /system/bin/logcat -c")
        m.start()
        m.see(shows("cyan"), "the last photo")
        stop, sizes = time.time() + 60 * PATIENCE, []
        while not sizes and time.time() < stop:
            time.sleep(1)
            sizes = re.findall(r"decoded cyan.jpg.* for (\d+x\d+) in", m.host(f"/usr/bin/nsenter -t {a.INIT} -r -m -p -i -u /system/bin/logcat -d -s a5100"))
        if set(sizes) != {"540x360"}:
            raise Wrong(f"the photo was made for {sizes}")


def index(m):
    """12 images in rows of days, 30 images, the arrows, and the bar with the days."""
    m.start()
    m.keys("wide")
    m.see(every(cell("red", 0, 0), cell("green", 0, 1), cell("blue", 0, 2), cell("yellow", 1, 0), cell("pink", 1, 1), cell("cyan", 1, 2, True)), "both days")
    m.keys("up")
    m.see(cell("blue", 0, 2, True), "the one above")
    m.keys("wheel=1")
    m.see(cell("yellow", 1, 0, True), "the wheel goes on to the next row")
    m.keys("left")
    m.see(lambda s: near(s, 4, 300, (64, 64, 64)), "the bar")
    m.keys("up", "right")
    m.see(cell("red", 0, 0, True), "the day before")
    m.keys("wide")
    m.see(lambda s: near(s, BAR + 98 * 2 + 25, 20, COLOURS["blue"]) and near(s, BAR + 25, 65 + 20, COLOURS["yellow"]), "30 images")
    m.again()
    m.keys("wide")
    m.see(lambda s: near(s, BAR + 98 * 2 + 25, 20, COLOURS["blue"]), "30 images also after a new start")
    m.keys("tele", "up", "centre")
    m.see(shows("blue"), "the chosen one")


@changes
def one(m):
    """The ? button deletes what is on the screen, if somebody goes to Delete first."""
    m.start()
    m.keys("left", "help")
    m.see(CANCEL, "the question")
    m.keys("menu", "centre", "help", "help", "help", "centre")
    m.left(SIX)
    m.keys("help", "up")
    m.see(lines(2, 0), "Delete chosen")
    m.keys("centre")
    m.left([f for f in SIX if f != "pink.jpg"])
    m.see(shows("cyan"), "the next photo")


@changes
def several(m):
    """Marks two and deletes them. The rest stays."""
    m.start()
    m.keys("menu", "centre")
    m.see(lines(3, 0), "what to delete")
    m.keys("down", "centre")
    m.see(cell("cyan", 1, 2, True), "the index")
    m.keys("centre", "up", "left", "centre", "left", "centre", "centre", "menu")  # cyan and green, red and not red
    m.see(CANCEL, "the question")
    m.keys("up", "centre")
    m.left(["blue.jpg", "pink.jpg", "red.jpg", "yellow.jpg"])


@changes
def day(m):
    """All of a day, but not the protected ones, and nothing outside of the folder for cameras."""
    m.host(f"cp {FOLDER}/red.jpg {OUTSIDE}; chown 1023:1023 {OUTSIDE}")
    m.user("content call --uri content://media --method scan_volume --arg external_primary")
    m.start()
    m.keys("left", "menu", *["down"] * 4)
    m.see(lines(6, 4), "the menu")
    m.keys("centre")
    m.see(lines(4, 0), "what to protect")
    m.keys("centre")
    m.see(said, "that it is protected")
    m.see(shows("pink"), "pink without words")
    m.keys("help")
    m.see(said, "that it is protected, and no question")
    m.keys("up", "centre")
    m.left(SIX)
    m.start()
    m.keys("menu", "centre", "up", "centre")
    m.see(CANCEL, "the question")
    m.user("content update --uri content://media/external/images/media --bind is_favorite:i:1 --where \"_display_name='yellow.jpg'\"")  # protected by another program, and playback does not know
    m.keys("up", "centre")
    m.left(["blue.jpg", "green.jpg", "pink.jpg", "red.jpg", "yellow.jpg"])
    if "outside.jpg" not in m.host(f"ls {OUTSIDE}"):
        raise Wrong("the photo outside of the folder is gone")
    m.see(shows("pink"), "the last one that is left of the day")
    m.keys("menu", *["down"] * 4, "centre", "centre")
    m.see(said, "that it is no longer protected")
    m.keys("help", "up", "centre")
    m.left(["blue.jpg", "green.jpg", "red.jpg", "yellow.jpg"])


@changes
def rotate(m):
    """A quarter to the left for each press. The file keeps its length and says so, and other programs of Android know it."""
    size = m.host(f"stat -c %s {FOLDER}/cyan.jpg")
    left = lambda s: near(s, 260, 270, COLOURS["cyan"]) and near(s, 380, 90, WHITE) and near(s, 260, 90, GREY)
    m.start()
    m.keys("menu", *["down"] * 3, "centre", "centre")
    m.see(left, "the photo turned to the left")
    m.again()
    m.see(left, "the same after a new start")
    m.keys("tele", *["left", "down"] * 2)
    m.see(lambda s: near(s, 200, 200, COLOURS["cyan"]) and near(s, 300, 60, COLOURS["cyan"]), "the lower left part enlarged")
    m.keys("centre", "menu", *["down"] * 3, "centre", "centre")
    m.see(lambda s: near(s, 455, 270, COLOURS["cyan"]) and near(s, 185, 90, WHITE), "the photo upside down")
    if m.host(f"stat -c %s {FOLDER}/cyan.jpg") != size:
        raise Wrong("the file has another length")
    row = m.user("content query --uri content://media/external/images/media --projection orientation --where \"_display_name='cyan.jpg'\"")
    if "orientation=180" not in row:
        raise Wrong("Android does not know: " + row)


def slides(m):
    """The slide show: each photo for a second, all of them once."""
    m.start()
    m.keys("menu", "down", "down", "centre")
    m.see(lines(3, 0), "the settings")
    m.keys("down", "down", "left", "up", "up", "centre")
    seen, looks, begin, stop = [], 0, time.time(), time.time() + 60 * PATIENCE
    while time.time() < stop and "pink" not in seen:
        s, looks = m.look(), looks + 1
        seen += [c for c in COLOURS if shows(c)(s) and near(s, 400, 8, GREY) and c not in seen]
    each = (time.time() - begin) / looks
    m.see(every(shows("pink"), strips), "the facts of the last one, after the end")
    if len(seen) < (4 if each < 2 else 3 if each < 3 else 2):  # it goes on every second, and to look takes longer
        raise Wrong(f"seen: {seen}")


@changes
def movie(m):
    """Plays, rests, goes picture by picture, and is over."""
    m.put("red.jpg", "movie.mp4")
    draws = m.host("pidof surfaceflinger")
    m.start()
    mark = lambda s: near(s, 320, 180, WHITE) and near(s, 320, 20, BLACK) and near(s, 320, 350, BLACK) and picture_number(s) is not None
    m.see(mark, "a picture of the movie with the mark of a movie")
    m.keys("centre")
    plays = lambda s: near(s, 480, 347, WHITE) and not near(s, 480, 343, WHITE) and picture_number(s) is not None  # the line that shows how far it is
    first = picture_number(m.see(plays, "the movie"))
    m.see(lambda s: plays(s) and picture_number(s) > first, "a later picture")
    m.keys("centre")
    rests = None
    for _ in range(10):
        time.sleep(2)
        before, rests = rests, picture_number(m.see(plays, "the movie at rest"))
        if before == rests:
            break
    else:
        raise Wrong("it does not rest")
    if picture_number(m.snapshot()) != rests:  # this one SurfaceFlinger draws itself. A picture that it cannot read once ended all of Android
        raise Wrong("a snapshot does not show the movie")
    for keys, by in (["wheel=1"], 1), (["wheel=1", "wheel=1"], 3), (["wheel=-1"], 2), (["right"], 127), (["left", "wheel=-1"], 1):
        m.keys(*keys)
        m.see(lambda s: picture_number(s) == rests + by, f"picture {rests + by} after {keys}")
    m.keys("tele", "centre", *["right"] * 3)  # and the last seconds by itself: a press after the end is for the next photo
    m.see(mark, "the end of the movie")
    m.keys("centre")
    m.see(plays, "the movie from its beginning")
    m.keys("menu")
    m.see(mark, "no movie after Menu")
    m.keys("right")
    m.see(shows("red"), "the next photo")
    if m.host("pidof surfaceflinger") != draws:
        raise Wrong("SurfaceFlinger ended")


def make_movie(path):
    """20 s at 25 pictures a second. Two bars say which picture it is: the lower one takes a step for each, the upper one for each 32."""
    ffmpeg = subprocess.Popen(f"ffmpeg -loglevel error -y -f rawvideo -pix_fmt gray -s 640x360 -r 25 -i - -metadata creation_time=2026-12-29T10:00:00Z -c:v libx264 -profile:v baseline -pix_fmt yuv420p -g 25 {path}".split(), stdin=subprocess.PIPE)
    for n in range(500):
        rows = [bytearray(640) for _ in range(2)]
        rows[0][n // 32 * 20:n // 32 * 20 + 20] = rows[1][n % 32 * 20:n % 32 * 20 + 20] = b"\xff" * 20
        ffmpeg.stdin.write(bytes(rows[0]) * 180 + bytes(rows[1]) * 180)
    ffmpeg.stdin.close()
    ffmpeg.wait()


def picture_number(s):
    steps = [[x for x in range(32) if near(s, x * 20 + 10, y, WHITE)] for y in (90, 270)]
    return steps[0][0] * 32 + steps[1][0] if [len(x) for x in steps] == [1, 1] else None


def camera(m):
    """Half a press of the shutter button goes back to taking photos, also while a question waits. That is gone afterwards."""
    m.start()
    m.see(shows("cyan"), "the last photo")
    m.keys("help")
    m.see(CANCEL, "the question")
    m.keys("half")
    stop = time.time() + 90 * PATIENCE
    while time.time() < stop and "CameraActivity" not in m.user("dumpsys activity activities | grep -i topResumedActivity"):
        time.sleep(1)
    if time.time() >= stop:
        raise Wrong("the camera is not on the screen")
    time.sleep(3)
    m.keys("play")
    m.see(shows("cyan"), "the photo without the question")
    m.left(SIX)


CASES = {f.__name__: f for f in (moves, display, enlarged, sharp, openings, index, one, several, day, rotate, slides, movie, camera)}

if __name__ == "__main__":
    m = Machine(sys.argv[1])
    for c in COLOURS:
        make_photo(f"{m.folder}/{c}.jpg", c)
    write_photo(f"{m.folder}/bars.jpg", subprocess.run("ffmpeg -loglevel error -f lavfi -i testsrc2=size=6000x4000 -frames:v 1 -pix_fmt uyvy422 -f rawvideo -".split(), capture_output=True, check=True).stdout, "2026:12:27 10:00")
    side = bytearray(open(f"{m.folder}/bars.jpg", "rb").read())
    side[46:58] = bytes([0x12, 1, 3, 0, 1, 0, 0, 0, 8, 0, 0, 0])  # rotated as Turn.java does it, see turn_test.py
    open(f"{m.folder}/side.jpg", "wb").write(side.replace(b"2026:12:27 10:00", b"2026:12:27 10:01"))
    make_movie(f"{m.folder}/movie.mp4")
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
            m.keep_log(name)
    print(f"{len(names) - bad} of {len(names)} good")
    sys.exit(bad > 0)
