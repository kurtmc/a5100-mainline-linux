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


def user(name, command, seconds=120):
    """As the user shell, because am refuses to work for root."""
    code, text = a.shell(name, f"nsenter -t {a.INIT} -r -m -p -i -u -S 2000 -G 2000 /system/bin/sh -c '{a.ENVIRONMENT} {command}'", seconds)
    if code is None:
        sys.exit(f"{name} does not answer")
    return text


def faults(name):
    return re.findall(r"am_(?:crash|anr).*com\.android\.settings,.*", user(name, "logcat -b events -d -s am_crash am_anr"))


if __name__ == "__main__":
    name, bad = sys.argv[1], 0
    before = faults(name)
    for page in sys.argv[2:] or PAGES:
        said = user(name, f"am start -W --activity-clear-task -n com.android.settings/.Settings\\${page}{'Dashboard' if page in DASHBOARDS else ''}Activity 2>&1")
        time.sleep(5)  # some ask for their services only after the first picture
        front = user(name, "dumpsys activity activities | grep -m1 ResumedActivity:")
        after = faults(name)
        new, before = after[len(before):], after
        wrong = new[0][:300] if new else "" if "Status: ok" in said else said.strip()[-300:]
        bad += bool(wrong)
        print("BAD ", page, wrong) if wrong else print("good", page, "" if "com.android.settings/" in front else "(closed itself)", flush=True)
    print(f"{bad} pages crash" if bad else "no page crashes")
    sys.exit(bad > 0)
