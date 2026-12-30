#!/usr/bin/env python3
"""Opens the pages of Android's Settings one after another in the emulator. None may crash: many of them ask for a service that a feature line or an app brings, and both have been removed for speed.

settings_pages_test.py NAME [PAGE ..]    NAME: the machine of android_card.sh try, as for camera_app_test.py
A page that closes itself is only named. "Data usage" does so on a camera without a telephone."""
import os, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_shell as a

PAGES = """Network NetworkProviderSettings WifiSettings DataUsageSummary ConnectedDevice App ManageApplications ConfigureNotificationSettings PowerUsageSummary Storage SoundSettings
DisplaySettings AccessibilitySettings Security Privacy LocationSettings Account System MyDeviceInfo""".split()
DASHBOARDS = "Network ConnectedDevice App Storage Security Privacy Account System".split()


def android(name, command, who="", seconds=120):
    """A command inside Android, as root or as the user in who."""
    code, text = a.shell(name, f"nsenter -t {a.INIT} -r -m -p -i -u {who} /system/bin/sh -c '{a.ENVIRONMENT} {command}'", seconds)
    if code is None:
        sys.exit(f"{name} does not answer")
    return text


def start(name, page):
    """am refuses to work for root, so this is the user shell. It can wait for good for a page that has crashed."""
    return android(name, f"timeout -s KILL 90 am start -W --activity-clear-task -n com.android.settings/.Settings\\${page}{'Dashboard' if page in DASHBOARDS else ''}Activity 2>&1", "-S 2000 -G 2000")


def faults(name):
    """All crashes of Settings that the log still has. As root: the log shows anybody else only their own lines, without a word about it."""
    return re.findall(r".*am_(?:crash|anr).*com\.android\.settings,.*", android(name, "logcat -b events -d -s am_crash am_anr"))


def end(name):
    """With it goes the window "Settings keeps stopping", behind which no other page starts."""
    android(name, "am force-stop com.android.settings", "-S 2000 -G 2000")


def sees_a_crash(name):
    end(name)
    before = faults(name)
    start(name, "MyDeviceInfo")
    android(name, "am crash com.android.settings", "-S 2000 -G 2000")
    for _ in range(10):
        time.sleep(3)
        if set(faults(name)) - set(before):
            end(name)
            return True
    return False


if __name__ == "__main__":
    name, bad = sys.argv[1], 0
    if not sees_a_crash(name):
        sys.exit("BAD  Settings was crashed on purpose and this test did not see it")
    print("a crash on purpose is seen", flush=True)
    before = faults(name)
    for page in sys.argv[2:] or PAGES:
        said = start(name, page)
        time.sleep(5)  # some ask for their services only after the first picture
        front = android(name, "dumpsys activity activities | grep -m1 ResumedActivity:")
        after = faults(name)
        new, before = [l for l in after if l not in before], after
        wrong = new[0][:300] if new else "" if "Status: ok" in said else said.strip()[-300:] or "does not come within 90 s"
        if wrong:
            bad += 1
            end(name)
        print(*(["BAD ", page, wrong] if wrong else ["good", page, "" if "com.android.settings/" in front else "(closed itself)"]), flush=True)
    print(f"{bad} pages crash" if bad else "no page crashes")
    sys.exit(bad > 0)
