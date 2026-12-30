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

    def settle(self, m, busy=30, seconds=90):
        """Waits until the processors were busy for less than so many percent of 2 s. A fixed time is not enough: while nothing is counted, the emulated machine is much slower than its clock. Live view never lets it be quiet: there 12 s have to do"""
        out = m.root(f"""i=0; while [ $i -lt {seconds // 2} ]; do set -- $(grep '^cpu ' /proc/stat); a=$(($2+$3+$4+$7+$8)); b=$(($5+$6)); sleep 2; set -- $(grep '^cpu ' /proc/stat); a=$(($2+$3+$4+$7+$8-a)); b=$(($5+$6-b)); [ $((100*a)) -lt $(({busy}*(a+b+1))) ] && break; i=$((i+1)); done; echo settled after $i""", seconds + 30)
        if number(out) >= seconds // 2 and seconds > 12:
            print(f"   the machine was still more than {busy}% busy after {seconds} s", flush=True)

    def app(self, m, **settings):
        """The a5100 app with these settings, and live view in it. Without Power Save, which would end live view after a minute."""
        lines = "".join(f'<int name="{k}" value="{v}" />' for k, v in (dict(powerSave=0) | settings).items())
        d = f"/data/data/{APP}"
        m.user(f"am force-stop {APP}")
        m.inside(f"mkdir -p {d}/shared_prefs; echo '<?xml version=\"1.0\" encoding=\"utf-8\"?><map>{lines}</map>' > {d}/shared_prefs/settings.xml; chown -R $(stat -c %u:%g {d}) {d}/shared_prefs; chmod 771 {d}/shared_prefs; chmod 660 {d}/shared_prefs/settings.xml")
        m.user(f"input keyevent KEYCODE_WAKEUP; am start -W -n {APP}/.CameraActivity > /dev/null; for i in $(seq 60); do dumpsys activity {APP}/.CameraActivity | grep -q 'a5100 ready: true' && break; sleep 0.5; done", 90)
        self.settle(m, 60, 12)

    def state(self, m):
        return dict(re.findall(r"a5100 (\w+): ([^\r\n]*)", m.user(f"dumpsys activity {APP}/.CameraActivity")))


class Idle(Workload):
    """The home screen, and nothing happens. Cost per second"""

    def ready(self, m):
        m.user("input keyevent KEYCODE_WAKEUP KEYCODE_HOME")
        self.settle(m)

    def go(self, m, seconds=15):
        out = m.root(f"{UPTIME}; sleep {seconds}; {UPTIME}", seconds + 20).split()
        took = float(out[1]) - float(out[0]) if len(out) == 2 else 0
        return result(took, "seconds", faults=["it did not wait" if took < seconds else ""])


class Start(Workload):
    """An app that does not run is started, with its files in memory. Cost per start"""

    def __init__(self, activity):
        self.activity, self.package = activity, activity.split("/")[0]

    def once(self, m):
        m.user(f"am start -W -n {self.activity}", 60)  # now its files are in memory
        self.settle(m, 60)

    def ready(self, m):
        m.user(f"input keyevent KEYCODE_WAKEUP KEYCODE_HOME; sleep 1; am force-stop {self.package}")
        self.settle(m)

    def go(self, m):
        out = m.user(f"pidof {self.package}; am start -W -n {self.activity}", 60)
        state, time, status = (re.search(rf"{word}: (\w+)", out) for word in ("LaunchState", "TotalTime", "Status"))
        return result(1, "start", int(time[1]) if time else None, [state[1] if state else "?"], [
            f"not a cold start: {' '.join(out.split())[:200]}" if not state or state[1] != "COLD" else "", "not started" if not status or status[1] != "ok" else "", "it was still running" if out.split()[:1] and out.split()[0].isdigit() else ""])


class Flick(Workload):
    """The list of Settings, flicked up and down three times. Cost per picture that Settings drew"""
    # Below the search bar, which ends at 96. If the machine is too slow to make a movement between finger down and finger up, Android takes a flick for a tap. So the first flicks, which are not counted, get the camera's clock, too, and look() tells whether the list is still there
    UP, DOWN, FLICKS = "320 270 320 110", "320 130 320 290", 3

    def look(self, m):
        return re.search(r"settings\.(Settings|homepage\.SettingsHomepageActivity)\}", m.user("dumpsys window | grep mCurrentFocus")) is not None

    def once(self, m):
        m.user(f"input keyevent KEYCODE_WAKEUP; am force-stop {SETTINGS}; am start -W -n {SETTINGS}/.Settings > /dev/null", 90)
        self.settle(m)
        m.count()
        self.flick(m, 1)
        m.pause()

    def flick(self, m, times):
        m.user(f"for i in $(seq {times}); do cmd input swipe {self.UP} 60; sleep 1; cmd input swipe {self.DOWN} 60; sleep 1; done", 60)

    def ready(self, m):
        m.user(f"am start -W -n {SETTINGS}/.Settings > /dev/null", 60)
        if not self.look(m):
            self.once(m)
        self.settle(m)
        m.user(f"dumpsys gfxinfo {SETTINGS} reset > /dev/null")

    def go(self, m):
        self.flick(m, self.FLICKS)
        m.pause()
        out = m.user(f"dumpsys gfxinfo {SETTINGS}")
        drawn = number((re.findall(r"Total frames rendered: \d+", out) or ["0"])[0], 0)
        late = re.findall(r"(\d+)th percentile: (\d+)ms", out)[:4]
        return result(drawn, "pictures", None, [f"{p}% within {ms} ms" for p, ms in late if p in ("50", "90")],
                      ["Settings drew only %d pictures" % drawn if drawn < 5 * 2 * self.FLICKS else "", "the list of Settings is not in front any more: it was a tap" if not self.look(m) else ""])


class Drag(Flick):
    """The list of Settings, pulled up and down four times with a slow finger: the same steps as in the camera's profile of 29 Dec"""

    def flick(self, m, times):
        m.user(f"for i in $(seq {4 if times > 1 else 1}); do cmd input swipe 320 270 320 90 900; cmd input swipe 320 90 320 270 900; done", 90)


class Live(Workload):
    """The a5100 app shows live view, and nobody touches anything. Cost per second"""

    def once(self, m):
        self.app(m)

    def ready(self, m):
        m.user(f"am start -W -n {APP}/.CameraActivity > /dev/null")
        self.settle(m, 60, 12)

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
        m.user(f"am start -W -n {APP}/.CameraActivity > /dev/null")
        self.settle(m, 60, 12)
        m.inside("logcat -c")  # as root: the user shell here is not in the group that may read what others log

    def go(self, m):
        m.press(" ".join(["menu wait=700 down wait=300 right wait=400 down wait=300 right wait=400 menu wait=600"] * self.ROUNDS), 60)
        m.pause()
        lines = re.findall(r"a5100-keys: (\w+): (\d+) ms, worked (\d+) us", m.inside("logcat -d -s a5100-keys"))
        late, worked = sorted(int(l[1]) for l in lines), sorted(int(l[2]) for l in lines)
        opened = sorted(int(l[1]) for l in lines if l[0] == "MENU")
        want, state = self.PRESSES * self.ROUNDS, self.state(m)
        return result(want, "presses", None, [f"drawn after {late[len(late) // 2]} ms (Menu {opened[len(opened) // 2]}), main thread {worked[len(worked) // 2] / 1000:.1f} ms" if lines and opened else ""],
                      [f"only {len(lines)} of {want} presses were answered" if len(lines) < want * 0.8 else "", f"the menu is still open: {state.get('open')}" if state.get("open") != "PICTURE" else ""])


class Photo(Workload):
    """The shutter button all the way down, until the photo is in the folder. Cost per photo, with the live view that goes on meanwhile"""
    # Only what the shell can do itself: ls and grep ten times a second would cost more than the photo
    FILES = "set -- /data/media/0/DCIM/Card/*MSDCF/*.[JjDd][PpNn][Gg] /data/media/0/DCIM/Camera/*.[JjDd][PpNn][Gg]"

    def once(self, m):
        self.app(m)
        self.go(m)

    def ready(self, m):
        m.user(f"am start -W -n {APP}/.CameraActivity > /dev/null")
        self.settle(m, 60, 12)
        self.before = number(m.inside(f"{self.FILES}; echo $#"))

    def go(self, m):
        if not hasattr(self, "before"):
            self.ready(m)
        begin = number(m.root(UPTIME))
        m.press("full:300", 10)
        out = m.inside(f"i=0; while [ $i -lt 75 ]; do {self.FILES}; [ $# -gt {self.before:.0f} ] && break; sleep 0.2; i=$((i+1)); done; echo after $# $({UPTIME})", 40).split()
        after, end = (int(out[-2]), float(out[-1])) if len(out) >= 3 else (-1, 0)
        m.pause()
        size = m.inside("ls -l $(ls -t /data/media/0/DCIM/Card/*MSDCF/* | head -1)")
        return result(max(after - self.before, 0), "photos", None, [" ".join(size.split()[4:5]) + " bytes", f"in the folder {1000 * (end - begin):.0f} ms after the order to press"],
                      ["no photo" if after <= self.before or self.before < 0 else "", "the file is empty" if not re.search(r"\s[1-9]\d{4,}\s", size) else ""])


ALL = {"idle": Idle(), "settings": Start(f"{SETTINGS}/.Settings"), "app": Start(f"{APP}/.CameraActivity"), "flick": Flick(), "drag": Drag(), "live": Live(), "menu": Menu(), "photo": Photo()}
