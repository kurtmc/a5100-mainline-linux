#!/usr/bin/env python3
"""Talk to a running android_emulator.sh.

android_shell.py NAME sh COMMAND [SECONDS]   run a command as root beside Android
android_shell.py NAME in COMMAND [SECONDS]   run a command inside Android
android_shell.py NAME screen FILE.png        save the screen
android_shell.py NAME wait REGEX SECONDS     wait until the log has a line that matches"""
import os, re, socket, subprocess, sys, time

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "android")
INIT = "$(awk '$1 == \"NSpid:\" && $3 == 1 { split(FILENAME, f, \"/\"); print f[3] }' /proc/[0-9]*/status 2>/dev/null | head -1)"  # the first process of Android's own namespace

# Java programs end without a word if these are not set
ENVIRONMENT = r"""export PATH=/system/bin:/vendor/bin $(tr "\\0" "\\n" < /proc/$(pidof zygote | cut -d" " -f1)/environ | grep -E "^(ANDROID|BOOT|DEX|SYSTEM|STAND)[A-Z0-9_]*=");"""


def talk(path, data, end, seconds):
    s = socket.socket(socket.AF_UNIX)
    s.connect(path)
    s.settimeout(0.5)
    s.sendall(data)
    got, stop = b"", time.time() + seconds
    while time.time() < stop and not re.search(end, got):
        try:
            part = s.recv(65536)
            if not part:
                break
            got += part
        except socket.timeout:
            if path.endswith(".sh"):
                s.sendall(b"\n")
    s.close()
    return got


def shell(name, command, seconds=20.0):
    mark = f"end{time.time_ns()}"
    got = talk(f"{ROOT}/{name}.sh", f"{command}\necho {mark}-$?\n".encode(), rf"{mark}-(\d+)".encode(), seconds)
    text = got.decode(errors="replace").replace("\r", "")
    found = re.search(rf"{mark}-(\d+)", text)
    return (int(found[1]) if found else None), (text[:found.start()] if found else text)


if __name__ == "__main__":
    name, what, arg = sys.argv[1:4]
    seconds = float(sys.argv[4]) if len(sys.argv) > 4 else 20.0
    if what == "screen":
        ppm = os.path.abspath(f"{ROOT}/{name}.ppm")
        talk(f"{ROOT}/{name}.mon", f"screendump {ppm}\n".encode(), rb"never", 1.5)
        subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", ppm, arg], check=True)
    elif what == "wait":
        stop = time.time() + seconds
        while time.time() < stop:
            path = f"{ROOT}/{name}.log"
            lines = [l for l in open(path, errors="replace") if re.search(arg, l)] if os.path.exists(path) else []
            if lines:
                sys.exit(print(lines[0].rstrip()))
            time.sleep(0.5)
        sys.exit(f"nothing matched {arg!r} in {seconds:.0f} s")
    else:
        if what == "in":
            quoted = arg.replace("'", "'\\''")
            arg = f"nsenter -t {INIT} -r -m -p -i -u /system/bin/sh -c '{ENVIRONMENT} {quoted}'"
        code, text = shell(name, arg, seconds)
        print(text, end="")
        sys.exit("no answer" if code is None else code)
