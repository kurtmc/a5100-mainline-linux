"""Movies in the emulated camera, for camera_app_test.py: makes some with the camera's buttons, gets the files, lets ffmpeg decode every picture and compares the times with the pictures.

The stand-in for the camera moves a white bar 16 points to the right with every picture, so each picture says which one it is. If some are left out, the times have to show that.
movie        a movie with a photo in between, which must be refused, and exposure compensation, which must be seen. The focus follows, although it is set to AF-S
movie_slow   the encoder takes 300 ms longer for each picture. The movie has fewer pictures, with the right times
movie_left   the app leaves the screen, movie_full the card gets full: in both cases the movie ends and is whole"""
import base64, hashlib, json, re, subprocess, tempfile, time
import numpy as np

FOLDER = "/data/media/0/Movies"  # as the system around Android sees it
W, H = 640, 360


def pull(m, path):
    """The console gives lines of at most 4096 characters, so the file comes as many of them, and the checksum tells whether one was lost."""
    want, data, size = m.beside(f"md5sum {path}")[:32], b"", 192000
    while len(data) % size == 0:
        part = b"".join(base64.b64decode(x) for x in m.beside(f"dd if={path} bs={size} skip={len(data) // size} count=1 2>/dev/null | base64 | tr -d '\\n' | fold -w 3200; echo", 60).splitlines() if re.fullmatch(r"[A-Za-z0-9+/]{4,}=*", x))
        if not part:
            break
        data += part
    return data if hashlib.md5(data).hexdigest() == want else None


def begin(m, *keys):
    """Starts the app and the movie. Returns when the button was pressed."""
    m.android(f"rm -f {FOLDER.replace('/data/media/0', '/storage/emulated/0')}/A5100_*")
    m.beside(f"rm -f {FOLDER}/A5100_*")
    m.start([*keys, "BACK"] if keys else ["BACK", "BACK"])
    time.sleep(1.5)
    m.shell("input keyevent KEYCODE_MEDIA_RECORD")


def end(m, seconds=25):
    """Waits for the file and checks it. Returns the time, the number, the brightness and the sharpness of every picture, or a text that says what is wrong."""
    stop = time.time() + seconds
    while time.time() < stop:
        found = re.findall(r"Row: \d+ _display_name=(A5100_\w+\.mp4), duration=(\d+), mime_type=video/mp4, is_pending=0", m.shell("content query --uri content://media/external/video/media --projection _display_name:duration:mime_type:is_pending"))
        if found:
            break
        time.sleep(1)
    else:
        return "no movie in Android's collection"
    data = pull(m, f"{FOLDER}/{found[-1][0]}")
    if not data:
        return "the file did not arrive whole"
    with tempfile.NamedTemporaryFile(suffix=".mp4") as f:
        f.write(data)
        f.flush()
        about = json.loads(subprocess.run(["ffprobe", "-v", "error", "-show_streams", "-show_packets", "-of", "json", f.name], capture_output=True, text=True).stdout)
        got = subprocess.run(["ffmpeg", "-v", "error", "-err_detect", "explode", "-i", f.name, "-fps_mode", "passthrough", "-f", "rawvideo", "-pix_fmt", "gray", "-"], capture_output=True)
    if got.stderr or got.returncode:
        return "ffmpeg: " + got.stderr.decode()[:300]
    s = about["streams"]
    if len(s) != 1 or (s[0]["codec_name"], s[0]["width"], s[0]["height"], s[0]["color_range"]) != ("h264", W, H, "pc"):
        return f"not the right kind of file: {s}"
    pictures = np.frombuffer(got.stdout, np.uint8).reshape(-1, H, W)
    times = np.array([float(p["pts_time"]) for p in about["packets"]])
    if len(pictures) != len(times) or len(times) < 3:
        return f"{len(pictures)} pictures, {len(times)} times"
    if abs(int(found[-1][1]) / 1000 - times[-1]) > 1.5:
        return f"Android says it is {found[-1][1]} ms long, the last picture is at {times[-1]} s"
    lines = np.stack([pictures[:, 60:120].mean(1), pictures[:, 240:300].mean(1)], 1)  # one in each half
    cells = lines.reshape(len(lines), 2, W // 16, 16).mean(3)
    bar = np.abs(cells - np.median(cells, 0)).sum(1).argmax(1)
    steps = np.diff(bar) % (W // 16)
    return times, np.concatenate([[0], np.cumsum(steps)]), pictures.mean((1, 2)), np.abs(np.diff(lines[:, 1], axis=1)).max(1)


def clock(times, numbers):
    """Do the times fit to the pictures? The stand-in makes them at an even pace, more or less."""
    pace = (times[-1] - times[0]) / (numbers[-1] - numbers[0])
    off = np.abs(np.diff(times) - np.diff(numbers) * pace).max()
    return off < 0.09 and (np.diff(times) > 0).all(), f"{len(times)} of {numbers[-1] + 1} pictures in {times[-1]:.1f} s, one each {pace * 1000:.0f} ms, at most {off * 1000:.0f} ms off"


def say(good, case, text):
    print("good" if good else "BAD ", case, text, flush=True)
    return bool(good)


def movie(m):
    photos = len(m.printed())
    begin(m)
    time.sleep(3)
    m.shell("input keyevent KEYCODE_CAMERA")
    time.sleep(1)
    m.shell("input keyevent KEYCODE_DPAD_DOWN KEYCODE_DPAD_RIGHT KEYCODE_DPAD_RIGHT KEYCODE_DPAD_RIGHT KEYCODE_DPAD_RIGHT KEYCODE_DPAD_RIGHT KEYCODE_DPAD_RIGHT")
    time.sleep(3)
    m.shell("input keyevent KEYCODE_MEDIA_RECORD")
    got = end(m)
    long = int((re.findall(r"movie ends after (\d+) ms", m.shell("logcat -d -s a5100")) or [0])[-1]) / 1000  # by the clock of the app, which gets the keys late here
    if isinstance(got, str):
        return say(False, "movie", got)
    times, numbers, bright, sharp = got
    good, text = clock(times, numbers)
    n = len(times) // 5
    checks = {"times": good, "length": abs(times[-1] - long) < 1.5, "photo refused": len(m.printed()) == photos, "brighter": bright[-n:].mean() > bright[:n].mean() * 1.2, "few left out": len(times) > 0.8 * numbers[-1], "sharp": np.median(sharp[-n:]) > 60}
    return say(all(checks.values()), "movie", f"{text}, {long:.1f} s by the clock. Wrong: {[k for k, v in checks.items() if not v]}")


def movie_slow(m):
    m.android("setprop debug.a5100.film.slow 300")
    try:
        begin(m)
        time.sleep(8)
        m.shell("input keyevent KEYCODE_MEDIA_RECORD")
        got = end(m)
    finally:
        m.android("setprop debug.a5100.film.slow 0")
    if isinstance(got, str):
        return say(False, "movie_slow", got)
    good, text = clock(*got[:2])
    return say(good and 6 < got[0][-1] < 12 and len(got[0]) < 0.6 * got[1][-1], "movie_slow", text)


def movie_left(m):
    begin(m)
    time.sleep(4)
    m.shell("input keyevent KEYCODE_HOME")
    got = end(m)
    return say(*(False, "movie_left", got) if isinstance(got, str) else (clock(*got[:2])[0] and got[0][-1] > 2, "movie_left", clock(*got[:2])[1]))


def movie_full(m):
    free = lambda: int(m.beside("df -m /data | tail -1").split()[3])
    m.beside(f"fallocate -l {free() - 110}M /data/fill1; sync")
    try:
        begin(m)
        time.sleep(4)
        m.beside(f"fallocate -l {free() - 20}M /data/fill2; sync")
        got = end(m)
    finally:
        m.beside("rm -f /data/fill1 /data/fill2")
    m.shell("input keyevent KEYCODE_BACK")
    return say(*(False, "movie_full", got) if isinstance(got, str) else (clock(*got[:2])[0] and got[0][-1] > 2, "movie_full", clock(*got[:2])[1]))


CASES = {"movie": movie, "movie_slow": movie_slow, "movie_left": movie_left, "movie_full": movie_full}
