"""What a person waits for, as scripts that run the same way in the emulated machine (cost.py) and on the camera (camera.py).

A workload has ready(m), before each run and not counted, and go(m), which is counted and returns {"work": how much was done, "unit": of what, "time": ms as Android measured it or None, "notes": [..], "faults": [..]}. A run with faults does not count.
m has root(command, seconds), beside Android, inside(command, seconds), as root in Android, user(command, seconds), as its user shell, and press(steps, seconds), for the camera's buttons (mainline/initramfs/press.c)."""
import re

APP, SETTINGS = "local.a5100.camera", "com.android.settings"
UPTIME = "cut -d' ' -f1 /proc/uptime"


def number(text, default=-1.0):
    found = re.findall(r"-?\d+(?:\.\d+)?", text)
    return float(found[-1]) if found else default


def result(work, unit, time=None, notes=(), faults=()):
    return dict(work=work, unit=unit, time=time, notes=list(notes), faults=[f for f in faults if f])


class Workload:
    seconds = 60  # of the machine's clock, at most

    def once(self, m):
        """Before the first run"""

    def ready(self, m):
        pass

    def app(self, m, **settings):
        """The a5100 app with these settings, and live view in it. Without Power Save, which would end live view after a minute."""
        lines = "".join(f'<int name="{k}" value="{v}" />' for k, v in (dict(powerSave=0) | settings).items())
        d = f"/data/data/{APP}"
        m.user(f"am force-stop {APP}")
        m.inside(f"mkdir -p {d}/shared_prefs; echo '<?xml version=\"1.0\" encoding=\"utf-8\"?><map>{lines}</map>' > {d}/shared_prefs/settings.xml; chown -R $(stat -c %u:%g {d}) {d}/shared_prefs; chmod 771 {d}/shared_prefs; chmod 660 {d}/shared_prefs/settings.xml")
        m.user(f"input keyevent KEYCODE_WAKEUP; am start -W -n {APP}/.CameraActivity > /dev/null; for i in $(seq 60); do dumpsys activity {APP}/.CameraActivity | grep -q 'a5100 ready: true' && break; sleep 0.5; done; sleep 2", 90)

    def state(self, m):
        return dict(re.findall(r"a5100 (\w+): ([^\r\n]*)", m.user(f"dumpsys activity {APP}/.CameraActivity")))


class Idle(Workload):
    """The home screen, and nothing happens. Cost per second"""

    def ready(self, m):
        m.user("input keyevent KEYCODE_WAKEUP KEYCODE_HOME; sleep 6")

    def go(self, m, seconds=15):
        out = m.root(f"{UPTIME}; sleep {seconds}; {UPTIME}", seconds + 20).split()
        took = float(out[1]) - float(out[0]) if len(out) == 2 else 0
        return result(took, "seconds", faults=["it did not wait" if took < seconds else ""])


class Start(Workload):
    """An app that does not run is started, with its files in memory. Cost per start"""

    def __init__(self, activity):
        self.activity, self.package = activity, activity.split("/")[0]

    def once(self, m):
        m.user(f"am start -W -n {self.activity}; sleep 2", 60)  # now its files are in memory

    def ready(self, m):
        m.user(f"input keyevent KEYCODE_WAKEUP KEYCODE_HOME; sleep 2; am force-stop {self.package}; sleep 2")

    def go(self, m):
        out = m.user(f"pidof {self.package}; am start -W -n {self.activity}", 60)
        state, time, status = (re.search(rf"{word}: (\w+)", out) for word in ("LaunchState", "TotalTime", "Status"))
        return result(1, "start", int(time[1]) if time else None, [state[1] if state else "?"], [
            f"not a cold start: {' '.join(out.split())[:200]}" if not state or state[1] != "COLD" else "", "not started" if not status or status[1] != "ok" else "", "it was still running" if out.split()[:1] and out.split()[0].isdigit() else ""])


class Flick(Workload):
    """The list of Settings, flicked up and down three times. Cost per picture that Settings drew"""

    def once(self, m):
        m.user(f"input keyevent KEYCODE_WAKEUP; am force-stop {SETTINGS}; am start -W -n {SETTINGS}/.Settings; sleep 3; for i in 1 2; do cmd input swipe 320 270 320 90 60; sleep 1; cmd input swipe 320 90 320 270 60; sleep 1; done", 90)

    def ready(self, m):
        m.user(f"am start -W -n {SETTINGS}/.Settings; sleep 2; dumpsys gfxinfo {SETTINGS} reset > /dev/null", 60)

    def go(self, m):
        m.user("for i in 1 2 3; do cmd input swipe 320 270 320 90 60; sleep 0.6; cmd input swipe 320 90 320 270 60; sleep 0.6; done", 60)
        m.pause()
        out = m.user(f"dumpsys gfxinfo {SETTINGS}")
        drawn = number((re.findall(r"Total frames rendered: \d+", out) or ["0"])[0], 0)
        late = re.findall(r"(\d+)th percentile: (\d+)ms", out)[:4]
        return result(drawn, "pictures", None, [f"{p}% within {ms} ms" for p, ms in late if p in ("50", "90")], ["Settings drew only %d pictures" % drawn if drawn < 40 else ""])


class Live(Workload):
    """The a5100 app shows live view, and nobody touches anything. Cost per second"""

    def once(self, m):
        self.app(m)

    def ready(self, m):
        m.user(f"am start -W -n {APP}/.CameraActivity > /dev/null; sleep 2")

    def go(self, m, seconds=6):
        newest = f"{UPTIME}; od -An -tu4 -j60 -N4 /dev/a5100/live"
        out = m.root(f"{newest}; sleep {seconds}; {newest}", seconds + 20).split()
        if len(out) != 4:
            return result(0, "seconds", faults=[f"no live view: {out}"])
        took, pictures = float(out[2]) - float(out[0]), int(out[3]) - int(out[1])
        m.pause()
        state = self.state(m)
        return result(took, "seconds", None, [f"{pictures / took:.1f} live pictures a second"], ["too few live pictures" if pictures < 5 * took else "", f"the app is not in live view: {state.get('open')}" if state.get("open") != "PICTURE" or state.get("ready") != "true" else ""])


class Menu(Workload):
    """In the a5100 app: Menu, a line down, a page on, a line down, a page on, Menu. Cost per press"""
    PRESSES, ROUNDS = 6, 3

    def once(self, m):
        m.user("setprop log.tag.a5100-keys DEBUG")
        self.app(m)
        self.go(m)

    def ready(self, m):
        m.user(f"am start -W -n {APP}/.CameraActivity > /dev/null; sleep 1; logcat -c")

    def go(self, m):
        m.press(" ".join(["menu wait=700 down wait=300 right wait=400 down wait=300 right wait=400 menu wait=600"] * self.ROUNDS), 60)
        m.pause()
        lines = re.findall(r"a5100-keys: (\w+): (\d+) ms, worked (\d+) us", m.user("logcat -d -s a5100-keys"))
        late, worked = sorted(int(l[1]) for l in lines), sorted(int(l[2]) for l in lines)
        opened = sorted(int(l[1]) for l in lines if l[0] == "MENU")
        want, state = self.PRESSES * self.ROUNDS, self.state(m)
        return result(want, "presses", None, [f"drawn after {late[len(late) // 2]} ms (Menu {opened[len(opened) // 2]}), main thread {worked[len(worked) // 2] / 1000:.1f} ms" if lines and opened else ""],
                      [f"only {len(lines)} of {want} presses were answered" if len(lines) < want * 0.8 else "", f"the menu is still open: {state.get('open')}" if state.get("open") != "PICTURE" else ""])


class Photo(Workload):
    """The shutter button all the way down, until the photo is in the folder. Cost per photo"""
    FILES = "ls /data/media/0/DCIM/Card/*MSDCF /data/media/0/DCIM/Camera 2> /dev/null | grep -ciE '(jpg|dng)$'"

    def once(self, m):
        self.app(m)
        self.go(m)

    def ready(self, m):
        m.user(f"am start -W -n {APP}/.CameraActivity > /dev/null; sleep 3")

    def go(self, m):
        # The files' names do not change while they are written: the last one of them must have stopped growing, too
        out = m.inside(f"""n=$({self.FILES}); t=$({UPTIME}); echo go > /dev/null; echo before $n $t""").split()
        before = int(out[1]) if len(out) == 3 else -1
        m.press("full:300", 10)
        out = m.inside(f"for i in $(seq 150); do n=$({self.FILES}); [ $n -gt {before} ] && break; sleep 0.1; done; echo after $n $({UPTIME})", 40).split()
        after = int(out[1]) if len(out) == 3 else -1
        time = (float(out[2]) if len(out) == 3 else 0)
        m.pause()
        size = m.inside("ls -l $(ls -t /data/media/0/DCIM/Card/*MSDCF/* | head -1)")
        return result(max(after - before, 0), "photos", None, [" ".join(size.split()[4:5]) + " bytes"], ["no photo" if after <= before or before < 0 else "", "the file is empty" if not re.search(r"\s[1-9]\d{4,}\s", size) else ""])


ALL = {"idle": Idle(), "settings": Start(f"{SETTINGS}/.Settings"), "app": Start(f"{APP}/.CameraActivity"), "flick": Flick(), "live": Live(), "menu": Menu(), "photo": Photo()}
