#!/usr/bin/env python3
"""Uses Android as people do, and puts the programs for the graphics chip that this needed behind the end of the driver's library, so that nobody has to wait for them. Then it does all of it again and counts.

collect.py NAME LIBRARY OUT [WORD..]   NAME: a running machine of android_card.sh try, whose gpu.erofs has LIBRARY (libgallium_dri.so) and everything else as it will be on the card: another libhwui.so needs other
                                       programs. OUT: LIBRARY with the programs, for the card. LIBRARY can have programs from an earlier run already, then only new ones are added.
                                       With words only the steps whose names have one of them in it, for a try. OUT is written after each step, and what is in it already stays.
                                       Somebody creates OUT.enough: this round ends after the step, and the second one does the same steps.
collect.py NAME --count LIBRARY        only the second half, for a machine that has LIBRARY with its programs
The last line says how many programs there are, how many the second round used, and how many it still had to translate. Those are listed before it, and are in OUT, too. Ends with 2 if there were any, with 1 if something went wrong, an app that crashed too.
Each step says which window was in front at its end.
TURN='COMMAND' waits until this machine has its turn, if several share the computer.

It starts Android's part of the machine again twice, deletes the programs that the apps have saved, and leaves photos and a movie behind: not for a camera with somebody's own things on it."""
import base64, hashlib, os, re, socket, subprocess, sys, time
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path[:0] = [HERE, os.path.dirname(HERE)]
import android_shell as a, ready

CRASHES = "logcat -b events -v epoch -d -s am_crash am_anr | grep am_"    # only root gets an answer: the user shell of nsenter lacks the group for the log
KEPT, DRIVER, SAVED = "/dev/programs", "/vendor/lib/libgallium_dri.so", "/data/user*/*/*/code_cache/com.android.*.shaders_cache"
APP, SETTINGS, FILES, GALLERY = "local.a5100.camera", "com.android.settings", "com.android.documentsui", "com.android.gallery3d"


def keys(*names, wait=0.6): return "; ".join(f"input keyevent KEYCODE_{k}; sleep {wait}" for n in names for k in n.split()) + "; "
def start(what, wait=5): return f"am start -W {what} > /dev/null; sleep {wait}; "
def tap(x, y, wait=3): return f"input tap {x} {y}; sleep {wait}; "
def screen(name): return start("-a android.settings." + name, 4) + PULL


PULL = "cmd input swipe 320 270 320 90 250; sleep 1.5; cmd input swipe 320 90 320 300 250; sleep 1.5; cmd input swipe 320 110 320 330 900; sleep 1.5; "  # the last one stretches the list
HOME, BACK = keys("HOME", wait=3), keys("BACK", wait=2)
CAMERA = start(f"-n {APP}/.CameraActivity", 10)
STEPS = {     # what is used most comes first, so that an early end helps the most
    "home screen": HOME + keys("DPAD_RIGHT DPAD_RIGHT DPAD_DOWN DPAD_LEFT DPAD_UP") + PULL,
    "camera": CAMERA + "sleep 5; " + keys("DPAD_UP DPAD_UP DPAD_UP DPAD_UP", wait=2),
    "camera, menu": CAMERA + keys("MENU", wait=2) + keys("DPAD_DOWN DPAD_DOWN DPAD_CENTER DPAD_DOWN BACK", *["DPAD_RIGHT DPAD_DOWN"] * 12) + keys("MENU"),
    "camera, function row": CAMERA + keys("BACK", wait=2) + keys("DPAD_RIGHT DPAD_RIGHT DPAD_DOWN DPAD_CENTER DPAD_DOWN DPAD_CENTER") + keys("FOCUS"),
    "camera, dials": CAMERA + keys("DPAD_RIGHT", wait=2) + keys("DPAD_DOWN DPAD_DOWN DPAD_CENTER") + keys("DPAD_LEFT", wait=2) + keys("DPAD_DOWN DPAD_CENTER") + keys("DPAD_DOWN", wait=2) + keys("DPAD_DOWN DPAD_CENTER") + keys("FOCUS"),
    "camera, photos": CAMERA + keys("CAMERA CAMERA", wait=9) + tap(320, 180),
    "camera, movie": CAMERA + keys("MEDIA_RECORD", wait=12) + keys("MEDIA_RECORD", wait=6),
    "playback": CAMERA + keys("MEDIA_PLAY_PAUSE", wait=8) + keys("DPAD_UP DPAD_UP DPAD_RIGHT DPAD_RIGHT", wait=3) + keys("ZOOM_IN ZOOM_IN ZOOM_IN DPAD_RIGHT DPAD_DOWN MENU", wait=2) + keys("ZOOM_OUT ZOOM_OUT DPAD_RIGHT DPAD_DOWN NAVIGATE_NEXT DPAD_CENTER", wait=2),
    "playback, menu and deleting": start(f"-n {APP}/.PhotosActivity", 6) + keys("MENU", wait=2) + keys("DPAD_DOWN DPAD_CENTER", wait=2) + keys("MENU", wait=2) + keys("HELP", wait=2) + keys("BACK", wait=2),
    "playback, movie": start(f"-n {APP}/.PhotosActivity", 6) + "for i in 1 2 3; do input keyevent KEYCODE_DPAD_CENTER; sleep 5; input keyevent KEYCODE_DPAD_CENTER; sleep 1; input keyevent KEYCODE_DPAD_LEFT; sleep 3; done; ",
    "Settings": start(f"-n {SETTINGS}/.Settings", 6) + PULL * 2 + tap(320, 200, 5) + PULL + BACK + tap(320, 260, 5) + BACK,
    "Settings, search and keyboard": screen("APP_SEARCH_SETTINGS") + "input text wi; sleep 5; " + PULL + tap(200, 330) + tap(320, 320) + BACK * 3,
    "notification shade": HOME + "cmd notification post -S bigtext -t Title tag1 'a longer text for the shade' > /dev/null; cmd notification post -t Second tag2 text > /dev/null; sleep 6; cmd statusbar expand-notifications; sleep 5; " + PULL + "cmd statusbar expand-settings; sleep 5; " + PULL
        + tap(120, 120) + tap(120, 120) + "cmd statusbar collapse; sleep 3; cmd input swipe 320 2 320 300 400; sleep 4; cmd input swipe 320 300 320 20 300; sleep 3; ",
    "Files": start(f"-n {FILES}/.LauncherActivity", 9) + PULL + tap(24, 40, 4) + BACK + tap(320, 200, 5) + PULL + "cmd input swipe 320 200 320 201 1200; sleep 4; " + BACK * 3,
    "Gallery": f"pm revoke {GALLERY} android.permission.READ_MEDIA_IMAGES; " + start(f"-n {GALLERY}/com.android.gallery3d.app.GalleryActivity", 9) + PULL + tap(420, 260, 5) + tap(160, 180, 6) + tap(320, 180, 5) + "cmd input swipe 500 180 100 180 200; sleep 4; " + keys("MENU", wait=3) + BACK * 3,
    "volume": start(f"-n {SETTINGS}/.Settings", 5) + keys("VOLUME_UP VOLUME_UP VOLUME_DOWN", wait=2) + "sleep 5; ",
    "recent apps": keys("APP_SWITCH", wait=5) + "cmd input swipe 200 180 450 180 300; sleep 3; cmd input swipe 320 200 320 20 200; sleep 3; " + HOME,
    "power": "input keyevent --longpress KEYCODE_POWER; sleep 5; " + BACK + keys("SLEEP", wait=4) + keys("WAKEUP", wait=5) + "cmd window dismiss-keyguard; sleep 4; " + HOME,
    "screenshot": keys("SYSRQ", wait=9) + HOME,
    "permission dialog": "pm revoke org.lineageos.aperture android.permission.CAMERA; pm revoke org.lineageos.aperture android.permission.RECORD_AUDIO; " + start("-n org.lineageos.aperture/.CameraActivity", 9) + tap(320, 230, 8) + tap(320, 230, 8) + HOME,
    "browser": start("-a android.intent.action.VIEW -d about:blank org.lineageos.jelly", 10) + tap(300, 40) + BACK + keys("MENU", wait=3) + BACK,
    "choosing an app": start("-a android.intent.action.SEND -t text/plain --es android.intent.extra.TEXT words", 6) + PULL + BACK + start(f"-a android.intent.action.DELETE -d package:org.lineageos.jelly", 6) + BACK,
    "dark": "cmd uimode night yes; sleep 6; " + start(f"-n {SETTINGS}/.Settings", 6) + PULL + "cmd statusbar expand-settings; sleep 5; cmd statusbar collapse; sleep 2; " + start(f"-n {FILES}/.LauncherActivity", 7) + PULL + "cmd uimode night no; sleep 6; ",
    "upright": "settings put system accelerometer_rotation 0; settings put system user_rotation 1; " + start(f"-n {SETTINGS}/.Settings", 8) + PULL + "settings put system user_rotation 0; sleep 6; " + PULL + HOME,
    **{f"Settings, {n.lower().replace('_', ' ')}": screen(n) + tap(560, 200) + tap(320, 180, 4) + BACK * 2 for n in "WIRELESS_SETTINGS WIFI_SETTINGS BLUETOOTH_SETTINGS DISPLAY_SETTINGS SOUND_SETTINGS MANAGE_ALL_APPLICATIONS_SETTINGS "
       "INTERNAL_STORAGE_SETTINGS BATTERY_SAVER_SETTINGS LOCATION_SOURCE_SETTINGS SECURITY_SETTINGS DATE_SETTINGS LOCALE_SETTINGS ACCESSIBILITY_SETTINGS DEVICE_INFO_SETTINGS NOTIFICATION_SETTINGS APPLICATION_DEVELOPMENT_SETTINGS".split()},
    "one app's page": start(f"-a android.settings.APPLICATION_DETAILS_SETTINGS -d package:{GALLERY}", 5) + PULL + tap(480, 200, 4) + BACK * 2,
}


class Machine:
    def __init__(self, name):
        self.name = name

    def beside(self, command, seconds=20):
        """A short command outside Android, (its result, what it says)"""
        os.environ.get("TURN") and subprocess.run(os.environ["TURN"], shell=True)
        return a.shell(self.name, command, seconds)

    def android(self, command, user=False, tries=100):
        """A command in Android that may take long. It runs alone, and this only asks whether it has ended: so the machine can stand still meanwhile"""
        mark = str(time.time_ns()); text = base64.b64encode((a.ENVIRONMENT + " " + command).encode()).decode()
        self.beside(f"rm -f /run/collect*; : > /run/collect.64")
        for i in range(0, len(text), 3000): self.beside(f"echo {text[i:i + 3000]} >> /run/collect.64")
        self.beside(f"base64 -d /run/collect.64 > /run/collect.sh; i={a.INIT}; (nsenter -t $i -r -m -p -i -u {'-S 2000 -G 2000 ' if user else ''}/system/bin/sh -c \"$(cat /run/collect.sh)\" > /run/collect.out 2>&1 < /dev/null; echo {mark}-$? > /run/collect.end) > /dev/null 2>&1 &")
        for _ in range(tries):
            time.sleep(2); _, said = self.beside("cat /run/collect.end")
            if found := re.search(rf"^{mark}-(\d+)", said, re.M): return self.beside("cat /run/collect.out")[1]
        print(f"   no end after {tries} questions: {command[:80]}", flush=True); return ""

    def through(self, command, data=None):
        """The network: the machine's console passes only 20 kB a second. What `command` gives, or `data` for it"""
        with socket.create_server(("127.0.0.1", 0)) as server:
            net = "n=eth0; ip link set $n up; ip rule | grep -q ^1: || ip rule add pref 1 to 10.0.2.0/24 lookup main; ip addr show $n | grep -q 10.0.2.15 || ip addr add 10.0.2.15/24 dev $n; "; port = server.getsockname()[1]
            self.beside(net + (f"({command}) 2> /dev/null | nc 10.0.2.2 {port} > /dev/null 2>&1 &" if data is None else f"(nc 10.0.2.2 {port} < /dev/null | {command}) > /dev/null 2>&1 &"))
            server.settimeout(1800); s = server.accept()[0]; s.settimeout(1800); got = b""
            if data is not None: s.sendall(data); s.shutdown(socket.SHUT_WR)       # it ends here before all has arrived there
            while part := s.recv(1 << 20): got += part
            return got

    def kept(self):
        """What the driver has written down since Android started"""
        for _ in range(5):
            path = f"{OUT}.kept"; open(path, "wb").write(self.through(f"cat $(ls -d /proc/*/root{KEPT} | head -1)"))
            try: return path, ready.kept(path)
            except SystemExit as e: print("   once more:", e, flush=True); time.sleep(5)       # somebody was just writing
        sys.exit(1)

    def again(self):
        """Android starts again without a saved program, and writes down each one from the first on"""
        before = self.android("pidof system_server"); print("Android starts again", flush=True)
        self.android(f"setprop debug.mesa.sug.keep {KEPT}; : > {KEPT}; chmod 666 {KEPT}; stop; sleep 3; rm -f {SAVED}; c=$(getprop | sed -n 's/^\\[init.svc.\\(.*composer[^]]*\\)\\]: \\[running\\]/\\1/p' | head -1); [ -n \"$c\" ] && setprop ctl.restart $c; sleep 2; start")
        for _ in range(400):
            time.sleep(5); now = self.android(f"echo server=$(pidof system_server) ui=$(pidof com.android.systemui) home=$(pidof {APP}); dumpsys window 2>/dev/null | grep mCurrentFocus")
            if re.search(r"server=\d+ ui=\d+ home=\d+", now) and "/" in now.split("mCurrentFocus")[-1] and f"server={before.strip()} " not in now: break
        else: sys.exit("Android did not come up again: " + now)
        self.android("sleep 20; input keyevent KEYCODE_WAKEUP; cmd window dismiss-keyguard; settings put system accelerometer_rotation 0", True)

    def app(self, command):
        """The camera app's settings: kept before the first step, and put back after each one that changes them, because the next one shall find the usual ones"""
        self.android(f"d=/data/user/0/{APP}/shared_prefs k=/data/local/tmp/collect-settings; {command}")

    def use(self, steps, plain, items):
        """Goes through the steps, (those that were done, the file with what the driver wrote down, those in which an app crashed or hung). What is new goes into OUT after each step, so an early end loses nothing. The file OUT.enough ends it"""
        self.app("[ -e $k ] || cp -a $d $k || mkdir $k"); known = set(self.android(CRASHES).splitlines()); failed = []
        done = []; os.path.exists(OUT + ".enough") and os.remove(OUT + ".enough")
        for name in ["starting"] + steps:
            began = time.time(); at = ""
            if name != "starting":
                said = self.android("input keyevent KEYCODE_WAKEUP; " + STEPS[name] + "dumpsys window | grep mCurrentFocus; input keyevent KEYCODE_HOME; sleep 1", True, 400); done.append(name)
                at = "".join(re.findall(r"mCurrentFocus=.* (\S+)\}", said)); bad = [l for l in self.android(CRASHES).splitlines() if "am_" in l and l not in known]; known |= set(bad)
                if bad: failed.append(name); at += "".join("\n      FAILED " + l for l in bad)[:600]
                if name.startswith("camera"): self.app("kill $(pidof " + APP + "); rm -rf $d; cp -a $k $d")
            path, now = self.kept(); new = {k: v for k, v in now.items() if k not in items}; items |= new
            if new and OUT != LIBRARY: open(OUT + ".new", "wb").write(ready.joined(plain, items)); os.replace(OUT + ".new", OUT)
            print(f"   {name}: {sum(map(bool, new.values()))} new pieces, {sum(map(len, new.values()))} bytes ({time.time() - began:.0f} s) {at}", flush=True)
            if os.path.exists(OUT + ".enough"): print("   that is enough"); break
        return done, path, failed


if __name__ == "__main__":
    if len(sys.argv) < 4: sys.exit(__doc__)
    only = sys.argv[2] == "--count"; LIBRARY, OUT = (sys.argv[3], sys.argv[3]) if only else sys.argv[2:4]; words, began = sys.argv[4:], time.time(); m = Machine(sys.argv[1])
    steps = [n for n in STEPS if not words or any(w in n for w in words)]; plain, items = ready.split(open(LIBRARY, "rb").read()); inside = m.android(f"md5sum {DRIVER}")
    if not any(hashlib.md5(open(f, "rb").read()).hexdigest() in inside for f in {LIBRARY, OUT} if os.path.exists(f)): sys.exit(f"the machine has another driver than {LIBRARY}: {inside}")
    if not only:
        old, more = ready.split(open(OUT, "rb").read()) if os.path.exists(OUT) else (b"", {})
        if old.startswith(plain): items = more | items       # of a run that was ended. Not from another build of Mesa: its programs would only take up room
        if KEPT not in m.android("getprop debug.mesa.sug.keep"): m.again()      # else a run was ended here: it goes on
        steps, _, _ = m.use(steps, plain, items); data = ready.joined(plain, items); print(f"{len(items)} items collected after {(time.time() - began) / 60:.0f} minutes", flush=True)
        to = "/data/local/tmp/driver-with-programs.so"; m.beside(f"rm -f {to}"); m.through(f"cat > {to}; chmod 755 {to}", data)
        said = m.android(f"until [ $(stat -c %s {to}) = {len(data)} ]; do sleep 1; done; sleep 1; mount --bind {to} {DRIVER}; md5sum {DRIVER}")
        if hashlib.md5(data).hexdigest() not in said: sys.exit("the new library did not arrive: " + said)
    had = dict(items); m.again(); _, path, failed = m.use(steps, plain, items); missing = ready.count(had, [path])
    if failed: print(f"an app crashed or hung in {len(failed)} steps, so these count for nothing: {', '.join(failed)}")
    print(f"it took {(time.time() - began) / 60:.0f} minutes"); sys.exit(1 if failed else 2 if missing else 0)
