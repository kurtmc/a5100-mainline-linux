#!/usr/bin/env python3
"""Listens to the emulated camera: which sounds come from its speaker, when, and what an app hears from its microphones.

sound_test.py NAME [CASE ..]    NAME: the machine of android_card.sh try, started with SOUND=1 and a.camera=test. tools/ear.c is at the other end of its sound card and makes a WAV file.
focus        a photo in AF-S: two short beeps when the focus is found, and the photo comes. In AF-C, and where the focus is not found, there is none
timer        the self-timer counts, faster in the last two seconds. A second press ends that
keys         the menu, its lines and values, and what cannot be set now
off          the same without Audio signals: the speaker gets nothing. Volume 0: the same
volume       each step of Volume Settings is 4 dB
one          a card with one channel gets the same sound
microphones  AudioRecord with 48000 Hz in stereo and mono, and with 16000 Hz. Wind Noise Reduct. leaves a tenth of a deep tone
movie        playback of a movie with a tone, louder with the up button
"cost" is no test: it prints what silence, beeps and music cost the processors, in ticks of 10 ms by program, and in instructions if COUNT is the file of the plugin tools/instructions.c."""
import base64, glob, gzip, io, os, re, subprocess, sys, tempfile, time, wave
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_shell as a
import camera_app_test as app

RATE = 48000
# What each sound is: length in ms, and Hz at the beginning and at the end of each part that is followed by silence
FOCUS = [(35, 2960, 2960)] * 2
SECOND = LAST = [(55, 2093, 2093)]
SELECT, BACK, MENU = [(50, 1568, 2093)], [(50, 2093, 1568)], [(55, 1319, 2093)]
UP, DOWN = [(14, 1760, 1760)], [(14, 1480, 1480)]
CANNOT = [(60, 988, 988), (80, 988, 988)]

FOCUSES = "half:4000 wait=3500 full:300 wait=500"  # half pressed until also a slow machine has said that it is sharp, then a photo


def dex():
    sdk = os.environ.get("ANDROID_HOME", os.path.expanduser("~/Android/Sdk"))
    jar, tools = sdk + "/platforms/android-34/android.jar", sdk + "/build-tools/35.0.1"
    with tempfile.TemporaryDirectory() as t:
        subprocess.run(["javac", "-nowarn", "-Xlint:-options", "-source", "8", "-target", "8", "-bootclasspath", jar, "-d", t, os.path.dirname(os.path.abspath(__file__)) + "/Sound.java"], check=True)
        subprocess.run([tools + "/d8", "--release", "--min-api", "33", "--lib", jar, "--output", t, *glob.glob(t + "/*.class")], check=True)
        return open(t + "/classes.dex", "rb").read()


def parts(sound):
    """[(ms from the beginning, length in ms, Hz at its beginning, Hz at its end, loudest value)] of what is not silent."""
    loud = np.abs(sound).max(axis=1) > 60
    at = np.flatnonzero(loud)
    if not len(at):
        return []
    cuts = np.flatnonzero(np.diff(at) > RATE // 100)  # 10 ms of silence
    result = []
    for begin, end in zip(np.r_[at[0], at[cuts + 1]], np.r_[at[cuts], at[-1]] + 1):
        one = sound[begin:end].max(axis=1) if sound.shape[1] == 1 else sound[begin:end].mean(axis=1)

        def hz(x):
            return round(np.abs(np.fft.rfft(x * np.hanning(len(x)), RATE)).argmax())
        n = RATE * 12 // 1000
        result.append((begin / 48, (end - begin) / 48, hz(one[:n]), hz(one[-n:]), int(np.abs(one).max())))
    return result


class Machine(app.Machine):
    def __init__(self, name):
        super().__init__(name)
        self.press("wait=1")  # it is sent to the machine now, not while something listens

    def beside(self, command, seconds=30):
        return a.shell(self.name, command, seconds)[1]

    def pull(self, path):
        text = self.beside(f"gzip -c {path} | base64 -w 3200; md5sum {path}", 60)
        want = re.search(r"([0-9a-f]{32})  ", text)
        data = gzip.decompress(base64.b64decode("".join(x for x in text.splitlines() if re.fullmatch(r"[A-Za-z0-9+/]+=*", x))))
        import hashlib
        if hashlib.md5(data).hexdigest() != want[1]:
            raise ValueError("the file did not arrive whole")
        return data

    def push(self, data, path):
        self.beside(f"rm -f {path}")
        text = base64.b64encode(data).decode()
        for i in range(0, len(text), 3000):
            self.beside(f"echo {text[i:i + 3000]} | base64 -d >> {path}")

    def hear(self, do, more=2, channels=2):
        """Records while "do" does something, and "more" seconds after it. Returns the sound, and the kernel's clock in ms when that began."""
        self.beside(f"rm -f /run/ear.*; (/dev/ear hear 200 /run/ear.wav {channels} > /run/ear.out 2>&1 &); until grep -q from /run/ear.out; do sleep 0.1; done")
        do()
        time.sleep(more)
        out = self.beside("kill -INT $(pidof ear); until grep -q gaps /run/ear.out; do pidof ear > /dev/null || break; sleep 0.1; done; cat /run/ear.out", 60)
        if not (found := re.search(r"from (\d+)\s+(\d+) gaps", out)):
            raise ValueError("the ear says: " + out)
        with wave.open(io.BytesIO(self.pull("/run/ear.wav"))) as w:
            sound = np.frombuffer(w.readframes(w.getnframes()), np.int16).astype(int).reshape(-1, channels)
        return sound, int(found[1]) / 1000

    def photo(self, steps):
        """Presses, and waits until the photo is there."""
        before = len(self.printed())
        self.press(steps)
        stop = app.until(40)
        while time.time() < stop and len(self.printed()) == before:
            time.sleep(0.3)

    def asked(self):
        """The last sound that the app asked for, and when on the kernel's clock, in ms."""
        name, _, us = self.look().get("sound", "").partition(" ")
        return name, int(us or 0) / 1000

    @staticmethod
    def differs(got, want):
        """Whether these parts are something else than what is wanted."""
        return len(got) != len(want) or any(abs(g[1] - w[0]) > 6 or abs(g[2] - w[1]) > w[1] * .05 or abs(g[3] - w[2]) > w[2] * .05 for g, w in zip(got, want))

    @staticmethod
    def mend(got, ms):
        """Puts sounds of so many ms together again that have a hole. A machine that computes slower than the sound plays cannot always avoid that. Returns them and the number of holes."""
        whole = []
        for g in got:
            if whole and whole[-1][1] < ms - 6 and whole[-1][1] + g[1] < ms + 6 and g[0] - whole[-1][0] < 300 and abs(g[2] - whole[-1][3]) < 100:
                w = whole[-1]
                whole[-1] = w[0], w[1] + g[1], w[2], g[3], max(w[4], g[4])
            else:
                whole.append(g)
        return whole, len(got) - len(whole)

    @staticmethod
    def short(got):
        return [f"{g[0]:.0f}: {g[1]:.0f} ms, {g[2]} to {g[3]} Hz, {g[4]}" for g in got]

    def late(self, sound, since):
        """How many ms after the app asked for its last sound it was heard. It has to be the last one."""
        name, at = self.asked()
        begins = [since + p[0] for p in parts(sound)]
        return name, min((b - at for b in begins if b >= at - 1), default=None)

    def focus(self):
        self.first()
        faults, before = [], len(self.printed())
        sound, since = self.hear(lambda: self.photo(FOCUSES))
        got = parts(sound)
        if self.differs(got, FOCUS):
            faults.append(f"heard {self.short(got)}")
        name, late = self.late(sound, since)
        if name != "FOCUS" or late is None or late > 120:  # the emulator is slow, and other machines run beside it
            faults.append(f"{name} was heard after {late} ms")
        if len(self.printed()) != before + 1:
            faults.append(f"{len(self.printed()) - before} photos")
        print(f"   heard {late or 0:.0f} ms after the frame was green")
        sound, _ = self.hear(lambda: self.shell("input tap 100 100"))
        if got := parts(sound):
            faults.append(f"nothing is sharp there: {self.short(got)}")
        self.first(focus=1)
        sound, _ = self.hear(lambda: self.photo(FOCUSES))
        if got := parts(sound):
            faults.append(f"AF-C: {self.short(got)}")
        return self.say("focus", faults)

    def timer(self):
        faults, before = [], len(self.printed())
        self.first(drive=2, timer=10, focus=2)
        sound, _ = self.hear(lambda: self.photo("shoot"))
        got, holes = self.mend(parts(sound), 55)
        if holes:
            print(f"   {holes} holes in the countdown")
        if holes and app.PATIENCE < 3:
            faults.append(f"{holes} holes")
        if self.differs(got, SECOND * 8 + LAST * 10):
            faults.append(f"10 s: {self.short(got)}")
        steps = np.diff([g[0] for g in got])
        if len(steps) != 17 or np.abs(steps[:8] - 1000).max() > 150 or np.abs(steps[8:] - 200).max() > (2 if app.PATIENCE < 3 else 15):
            faults.append(f"steps of {np.round(steps)} ms")
        if len(self.printed()) != before + 1:
            faults.append("no photo")
        self.first(drive=2, timer=2, focus=2)
        sound, _ = self.hear(lambda: self.press("shoot wait=300 shoot"))
        got, _ = self.mend(parts(sound), 55)
        if not 1 <= len(got) <= 8 or self.differs([g for g in got[:-1]], LAST * (len(got) - 1)):  # the last one may be cut
            faults.append(f"ended by hand: {self.short(got)}")
        return self.say("timer", faults)

    def keys(self):
        self.first()
        faults = []
        steps = [("menu", MENU), ("down", DOWN), ("centre", CANNOT), ("up", UP), ("centre", SELECT), ("wheel=1", DOWN), ("wheel=-1", UP), ("menu", BACK), ("menu", BACK), ("down", SELECT), ("left", UP)]
        sound, _ = self.hear(lambda: self.press(" wait=1000 ".join(k for k, _ in steps)))
        heard = []
        for p in parts(sound):  # what follows within 0.3 s belongs together
            if heard and p[0] - heard[-1][-1][0] < 300:
                heard[-1].append(p)
            else:
                heard.append([p])
        for i, (key, want) in enumerate(steps):
            if i >= len(heard) or self.differs(heard[i], want):
                faults.append(f"{key}: {self.short(heard[i]) if i < len(heard) else 'nothing'}, not {want}")
        return self.say("keys", faults)

    def quiet(self, what):
        sound, _ = self.hear(lambda: self.photo("menu wait=600 down wait=600 centre wait=600 menu wait=600 " + FOCUSES))
        return [f"{what}: {self.short(parts(sound)) or 'a noise'}"] if sound.any() else []

    def off(self):
        self.first(signals=0)
        faults = self.quiet("off")
        self.first()
        self.shell(f"input keyevent {' '.join('KEYCODE_' + k for k in app.pick('P', volume=-4))}")
        if (v := self.look()["volume"]) != "0":
            faults.append(f"volume {v}")
        faults += self.quiet("volume 0")
        self.shell("cmd media_session volume --stream 3 --set 4")
        return self.say("off", faults)

    def volume(self):
        self.first()
        faults, loud = [], {}
        for v in 7, 4, 1:
            self.shell(f"cmd media_session volume --stream 3 --set {v}; am start -W -n {app.APP}/.PhotosActivity > /dev/null; am start -W -n {app.APP}/.CameraActivity > /dev/null")
            if (now := self.after([], dict(volume=str(v)))):
                faults.append(f"the menu says {now}")
            sound, _ = self.hear(lambda: self.press("menu wait=1000 menu"))
            loud[v] = np.abs(sound).max()
        self.shell("cmd media_session volume --stream 3 --set 4")
        for v in 4, 1:
            db = 20 * np.log10(max(1, loud[v]) / max(1, loud[7]))
            if abs(db - (v - 7) * 4) > 1:
                faults.append(f"step {v} is {db:.1f} dB below 7")
        if not 12000 < loud[7] < 20000:
            faults.append(f"loudest {loud}")
        return self.say("volume", faults)

    def one(self):
        self.first()
        sound, _ = self.hear(lambda: self.photo(FOCUSES), channels=1)
        got = parts(sound)
        return self.say("one", [self.short(got)] if self.differs(got, FOCUS) else [])

    @staticmethod
    def program(words):
        """Sound.java as Android's shell user. That one may not read what zygote's environment is, and without it Java programs end without a word."""
        return "export $(tr '\\0' '\\n' < $(grep -slaE '^zygote' /proc/[0-9]*/cmdline | head -1 | sed s/cmdline/environ/) | grep -E '^(ANDROID|BOOT|DEX|SYSTEM|STAND)[A-Z0-9_]*='); " \
            f"CLASSPATH=/data/local/tmp/sound.dex nsenter -t {a.INIT} -r -m -p -i -u -S 2000 -G 2000 /system/bin/app_process /system/bin Sound {words} 2>&1"

    def java(self, words, seconds=60):
        if not getattr(self, "pushed", False):
            data = f"/proc/{a.INIT}/root/data/local/tmp"
            self.push(dex(), f"{data}/sound.dex")
            self.beside(f"chmod 644 {data}/sound.dex")
            self.pushed = True
        return self.beside(self.program(words), seconds)

    def microphones(self):
        faults = []

        def record(channels, rate, *hz, wind=0):
            self.beside(f"rm -f /run/said; (/dev/ear say 300 {' '.join(map(str, hz))} > /run/said 2>&1 &)")  # until it is stopped: a busy machine needs long to start what records
            out = self.java(f"record 3 {channels} {rate} /data/local/tmp/recorded {wind}")
            self.beside("killall ear; while pidof ear > /dev/null; do sleep 0.2; done")
            if "recorded" not in out:
                faults.append(out.strip()[-300:])
                return np.zeros((1, channels))
            print("   " + out.strip().replace("\n", "\n   "))
            got = np.frombuffer(self.pull(f"/proc/{a.INIT}/root/data/local/tmp/recorded"), np.int16).reshape(-1, channels)[rate:]  # without the first second
            return got

        def check(name, got, rate, *want):
            """want: Hz and loudness of each channel."""
            if len(got) < 2:
                return
            for i, (hz, loud) in enumerate(want):
                x = got[:, i]
                f = np.abs(np.fft.rfft(x * np.hanning(len(x)))).argmax() * rate / len(x)
                clean = np.abs(np.diff(x.astype(int))).max() < loud * 2 * np.pi * hz / rate * 1.3 + 30  # a gap would be a jump
                if abs(f - hz) > 3 or not .85 < np.abs(x).max() / loud < 1.15 or not clean:
                    faults.append(f"{name}, channel {i}: {f:.0f} Hz, loudest {np.abs(x).max()}, greatest step {np.abs(np.diff(x.astype(int))).max()}, not {hz} Hz and {loud}")
        self.shell("cmd media_session volume --stream 3 --set 4")
        check("stereo", record(2, 48000, 1000, 1500), 48000, (1000, 8000), (1500, 8000))
        check("mono", record(1, 48000, 1000), 48000, (1000, 8000))
        check("16000 Hz", record(1, 16000, 1000), 16000, (1000, 8000))
        for hz, left in (40, 800), (1000, 7900):
            check(f"wind, {hz} Hz", record(2, 48000, hz, wind=1), 48000, (hz, left), (hz, left))
        return self.say("microphones", faults)

    def movie(self):
        name, faults = "A5100_sound.mp4", []
        with tempfile.TemporaryDirectory() as t:
            subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc=size=320x180:rate=10", "-f", "lavfi", "-i", "sine=frequency=700:sample_rate=48000", "-t", "20", "-c:v", "mpeg4", "-b:v", "60k", "-c:a", "aac", "-b:a", "64k", f"{t}/{name}"], check=True)
            self.push(open(f"{t}/{name}", "rb").read(), f"/data/media/0/DCIM/{name}")
        self.beside(f"chown 1023:1023 /data/media/0/DCIM/{name}; chmod 664 /data/media/0/DCIM/{name}")
        self.shell(f"content call --uri content://media --method scan_file --arg /storage/emulated/0/DCIM/{name} > /dev/null")
        stop, row = app.until(10), None
        while not row and time.time() < stop:
            row = re.search(r"_id=(\d+)", self.shell(f"content query --uri content://media/external/video/media --projection _id --where \"_display_name='{name}'\""))
            time.sleep(1)
        if not row:
            return self.say("movie", ["Android does not know the file"])
        self.shell(f"am force-stop {app.APP}; am start -W -n {app.APP}/.PhotosActivity -d content://media/external/video/media/{row[1]} > /dev/null; sleep 2")
        sound, _ = self.hear(lambda: self.press("centre wait=6000 up wait=8000", 60))
        got = [p for p in parts(sound) if p[1] > 500]
        at = np.abs(sound).max(axis=1)[:len(sound) // (RATE // 10) * (RATE // 10)].reshape(-1, RATE // 10).max(axis=1)
        if not got or abs(got[0][2] - 700) > 15:
            faults.append(f"heard {self.short(got)}")
        else:
            plays = at[at > 60]
            db = 20 * np.log10(np.median(plays[-15:]) / np.median(plays[5:20]))
            if abs(db - 4) > 1:
                faults.append(f"{db:.1f} dB more after one step")
        self.shell(f"am force-stop {app.APP}; rm -f /storage/emulated/0/DCIM/{name}; cmd media_session volume --stream 3 --set 4")
        return self.say("movie", faults)

    def ticks(self):
        """How long each program has computed until now, in ticks of 10 ms."""
        found = re.findall(r"^\d+ \((.*?)\) \S+(?: -?\d+){10} (\d+) (\d+)", self.beside("cat /proc/[0-9]*/stat 2> /dev/null"), re.M)
        sums = {}
        for name, user, system in found:
            sums[name] = sums.get(name, 0) + int(user) + int(system)
        return sums

    def cost(self):
        count = lambda: int(open(os.environ["COUNT"]).read()) if "COUNT" in os.environ else 0
        self.shell(f"am force-stop {app.APP}")
        with tempfile.TemporaryDirectory() as t:
            source = ["-f", "lavfi", "-i", "aevalsrc='.2*sin(300*t*2*PI)+.2*sin(1700*t*2*PI)+.05*random(0)|.2*sin(440*t*2*PI)+.05*random(1)':s=44100", "-t", "40"]
            for name, how in ("a.m4a", ["-c:a", "aac", "-b:a", "128k"]), ("a.mp3", ["-b:a", "128k"]), ("48.m4a", ["-ar", "48000", "-c:a", "aac", "-b:a", "128k"]):
                subprocess.run(["ffmpeg", "-v", "error", *source, *how, f"{t}/{name}"], check=True)
                self.push(open(f"{t}/{name}", "rb").read(), f"/proc/{a.INIT}/root/data/local/tmp/{name}")
        self.beside(f"chmod 644 /proc/{a.INIT}/root/data/local/tmp/*")
        self.java("beeps 1")
        tone = lambda words: lambda: self.beside(f"({self.program(words)} > /dev/null &); sleep 6")
        for name, begin in ("nothing", lambda: 0), ("nothing", lambda: 0), ("silence, 48000 Hz", tone("noise 25 48000 0")), ("a beep every second", tone("beeps 25")), ("numbers, 48000 Hz", tone("noise 25 48000 1000")), ("numbers, 44100 Hz", tone("noise 25 44100 1000")), \
                ("AAC, 48000 Hz", tone("play /data/local/tmp/48.m4a 25")), ("AAC, 44100 Hz", tone("play /data/local/tmp/a.m4a 25")), ("MP3, 44100 Hz", tone("play /data/local/tmp/a.mp3 25")), ("nothing", lambda: time.sleep(5)):
            begin()
            before, n, since = self.ticks(), count(), time.time()
            time.sleep(12)
            n, seconds, after = count() - n, time.time() - since, self.ticks()
            most = sorted(((after[k] - before.get(k, 0), k) for k in after), reverse=True)[:7]
            print(f"{name}: {n / seconds / 1e6:.1f} million instructions a second. Ticks in {seconds:.0f} s:", ", ".join(f"{k} {v}" for v, k in most), flush=True)
            time.sleep(12)  # until it has ended
        return True


CASES = ["focus", "timer", "keys", "off", "volume", "one", "microphones", "movie"]
if __name__ == "__main__":
    m = Machine(sys.argv[1])
    bad = [c for c in sys.argv[2:] or CASES if not getattr(m, c)()]
    sys.exit("BAD: " + " ".join(bad) if bad else print("all good"))
