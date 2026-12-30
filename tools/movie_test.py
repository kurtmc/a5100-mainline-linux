"""Movies in the emulated camera, for camera_app_test.py: makes some with the camera's buttons, gets the files, lets ffmpeg decode every picture and compares the times with the pictures.

The stand-in for the camera moves a white bar 16 points to the right with every picture, so each picture says which one it is. If some are left out, the times have to show that.
movie        a movie with a photo in between, which must be refused, and exposure compensation, which must be seen. The focus follows, although it is set to AF-S
movie_slow   the encoder takes 300 ms longer for each picture. The movie has fewer pictures, with the right times
movie_left   the app leaves the screen, movie_full the card gets full: in both cases the movie ends and is whole"""
import hashlib, json, re, socket, subprocess, tempfile, threading, time
import numpy as np
import android_shell as a

CARD = "/data/a5100/card"  # the memory card's folder DCIM, which Android's photo list calls DCIM/Card. Only this path is the same inside and outside of Android
W, H = 640, 360


def user(m, command):
    """In Android as the user of its shell, with the words that a Java program needs"""
    quoted = command.replace("'", "'\\''")
    return m.beside(f"""E=$(tr '\\0' '\\n' < /proc/$(pgrep -f '^zygote' | head -1)/environ | grep -E '^(ANDROID|BOOT|DEX|SYSTEM|STAND)[A-Z0-9_]*=' | tr '\\n' ' ')
env PATH=/system/bin:/vendor/bin $E /usr/bin/nsenter -t {a.INIT} -r -m -p -i -u -S 2000 -G 2000 /system/bin/sh -c '{quoted}'""", 150)


def pull(m, path):
    """The machine sees this computer as 10.0.2.2."""
    with socket.create_server(("127.0.0.1", 0)) as s:
        s.settimeout(60)
        got = []

        def take():
            c = s.accept()[0]
            with c, c.makefile("rb") as f:
                got.append(f.read())

        t = threading.Thread(target=take, daemon=True)
        t.start()
        want = re.search(r"^[0-9a-f]{32}", m.beside(f"md5sum {path}; nc 10.0.2.2 {s.getsockname()[1]} < {path}", 90), re.M)
        t.join(10)
    return got[0] if want and got and hashlib.md5(got[0]).hexdigest() == want[0] else None


def begin(m, *keys):
    m.android(f"logcat -c; rm -f {CARD}/*MSDCF/*.MP4")
    m.start([*keys, "BACK"] if keys else ["BACK", "BACK"])
    time.sleep(1.5)
    m.shell("input keyevent KEYCODE_MEDIA_RECORD")


def end(m, seconds=90):
    """Waits for the file and looks at it. Returns what look() found, the time between the two presses by the clock of the app, which gets the keys late here, and how many pictures were left out."""
    stop, log = time.time() + seconds, ""
    while "saved a movie" not in log or " missed" not in log:
        if time.time() > stop:
            raise Wrong("no movie was saved: " + log[-300:])
        time.sleep(1)
        log = m.android("logcat -d -s a5100 a5100-camera")
    row = re.search(r"_display_name=(DSC\d{5}\.MP4), relative_path=DCIM/Card/(\S+), duration=(\d+), mime_type=video/mp4, is_pending=0", user(m, f"content query --uri {re.findall(r'content:\S+', log)[-1]} --projection _display_name:relative_path:duration:mime_type:is_pending"))
    if not row:
        raise Wrong("it is not in Android's collection")
    data = pull(m, f"{CARD}/{row[2]}{row[1]}")
    if not data:
        raise Wrong("the file did not arrive whole")
    open(a.ROOT + "/../movie_test.mp4", "wb").write(data)  # the last one, to look at if something is wrong
    return *look(data, int(row[3])), int(re.findall(r"movie ends after (\d+) ms", log)[-1]) / 1000, int(re.findall(r"(\d+) missed", log)[-1])


class Wrong(Exception):
    pass


def look(data, long):
    """The time in s, the brightness and the sharpness of every picture, and by how much its time does not fit to where the bar is. long: what Android says, in ms"""
    with tempfile.NamedTemporaryFile(suffix=".mp4") as f:
        f.write(data)
        f.flush()
        asked = subprocess.run(["ffprobe", "-v", "error", "-show_streams", "-show_packets", "-of", "json", f.name], capture_output=True, text=True)
        about = json.loads(asked.stdout or "{}")
        if not about.get("streams"):
            raise Wrong(f"ffprobe cannot read these {len(data)} bytes, {data[:60]}: {asked.stderr[:200]}")
        got = subprocess.run(["ffmpeg", "-v", "error", "-err_detect", "explode", "-i", f.name, "-map", "0:v", "-fps_mode", "passthrough", "-enc_time_base", "1/90000", "-f", "rawvideo", "-pix_fmt", "gray", "-"], capture_output=True)
        heard = subprocess.run(["ffmpeg", "-v", "error", "-err_detect", "explode", "-i", f.name, "-map", "0:a?", "-f", "wav", "-"], capture_output=True).stderr if len(about["streams"]) > 1 else b""
    if got.stderr or got.returncode or heard:
        raise Wrong("ffmpeg: " + (got.stderr + heard).decode()[:300])
    s = about["streams"]
    if len(s) == 2:  # with sound, if the machine has a microphone
        end = float(s[1]["start_time"]) + float(s[1]["duration"])
        if (s[1]["codec_name"], s[1]["sample_rate"], s[1]["channels"]) != ("aac", "48000", 2) or abs(end - long / 1000) > 1:
            raise Wrong(f"the sound is not right: {s[1]}")
        print(f"     sound from {s[1]['start_time']} s to {end:.2f} s of {long / 1000:.2f}")
    if len(s) > 2 or (s[0]["codec_name"], s[0]["width"], s[0]["height"], s[0]["color_range"]) != ("h264", W, H, "pc"):
        raise Wrong(f"not the right kind of file: {s}")
    pictures = np.frombuffer(got.stdout, np.uint8).reshape(-1, H, W)
    times = np.array([float(p["pts_time"]) for p in about["packets"] if p["stream_index"] == 0])
    if len(pictures) != len(times) or len(times) < 8:
        raise Wrong(f"{len(pictures)} pictures, {len(times)} times")
    if abs(long / 1000 - times[-1]) > 1.5:
        raise Wrong(f"Android says it is {long} ms long, the last picture is at {times[-1]} s")
    bright = pictures.mean((1, 2))
    lines = np.concatenate([pictures[:, 60:120].mean(1), pictures[:, 240:300].mean(1)], 1)  # one in each half
    off = np.full(len(times), np.nan)
    for i in range(len(times)):
        same = lines[np.abs(bright - bright[i]) < 2]
        if len(same) > 7:  # without the bar the picture is always the same
            other = np.abs(lines[i] - np.median(same, 0)).reshape(2, W).sum(0)
            at = np.convolve(other, np.ones(16), "valid").argmax()
            if at < W - 18:  # else a part of it is behind the edge
                off[i] = at * 4 / W - times[i]
    off -= np.nanmedian(np.unwrap(off[~np.isnan(off)], period=4))
    return times, bright, np.abs(np.diff(lines[:, W:], axis=1)).max(1), (off + 2) % 4 - 2


def say(case, text, **checks):
    wrong = [k for k, v in checks.items() if not v]
    print("BAD " if wrong else "good", case, text, f"Wrong: {wrong}" if wrong else "", flush=True)
    return not wrong


def check(case, got, **more):
    times, bright, sharp, off, long, missed = got
    known = off[~np.isnan(off) & (sharp > 35)]  # out of focus the bar is wider, so it seems to be later
    return say(case, f"{len(times)} pictures in {times[-1]:.1f} s, {long:.1f} s between the presses, {missed} left out, times at most {np.abs(known).max() * 1000:.0f} ms off",
               times=(np.diff(times) > 0).all() and len(known) > 0.6 * len(times) and np.abs(known).max() < 0.05, length=abs(times[-1] - long) < 1, **more)


def movie(m):
    photos = len(m.printed())
    begin(m)
    time.sleep(3)
    m.shell("input keyevent KEYCODE_CAMERA")
    time.sleep(1)
    m.shell("input keyevent " + " ".join(["KEYCODE_DPAD_DOWN"] + ["KEYCODE_DPAD_RIGHT"] * 6))
    time.sleep(3)
    m.shell("input keyevent KEYCODE_MEDIA_RECORD")
    got = end(m)
    times, bright, sharp, off, long, missed = got
    n = len(times) // 5
    return check("movie", got, photo_refused=len(m.printed()) == photos, brighter=bright[-n:].mean() > bright[:n].mean() * 1.2, few_left_out=missed < len(times) / 5, sharp=np.median(sharp[-n:]) > 60)


def movie_slow(m):
    m.android("setprop debug.a5100.film.slow 300")
    try:
        begin(m)
        time.sleep(8)
        m.shell("input keyevent KEYCODE_MEDIA_RECORD")
        got = end(m)
    finally:
        m.android("setprop debug.a5100.film.slow 0")
    return check("movie_slow", got, many_left_out=got[5] > len(got[0]) / 5)


def movie_left(m):
    begin(m)
    time.sleep(4)
    m.shell("input keyevent KEYCODE_HOME")
    return check("movie_left", end(m))


def movie_full(m):
    free = lambda: int(m.beside(f"df -m {CARD} | tail -1").split()[3])
    m.beside(f"truncate -s {free() - 110}M {CARD}/fill1; sync")
    try:
        begin(m)
        time.sleep(4)
        m.beside(f"truncate -s {free() - 20}M {CARD}/fill2; sync")
        got = end(m)  # nobody presses the button again
    finally:
        m.beside(f"rm -f {CARD}/fill1 {CARD}/fill2")
    return check("movie_full", got)


def caught(case):
    def run(m):
        try:
            return case(m)
        except Wrong as e:
            return say(case.__name__, str(e), file=False)
    return run


CASES = {f.__name__: caught(f) for f in (movie, movie_slow, movie_left, movie_full)}
