#!/usr/bin/env python3
"""Talk to a running android_emulator.sh.

android_shell.py NAME sh COMMAND [SECONDS]   run a command as root beside Android
android_shell.py NAME in COMMAND [SECONDS]   run a command inside Android
android_shell.py NAME as-shell "COMMAND"    the same as the user shell, for am and settings
android_shell.py NAME screen FILE.png        save the screen
android_shell.py NAME touch X,Y[-X,Y] [MS]   touch the emulated screen, or move the finger from one place to another (android_card.sh only)
android_shell.py NAME wait REGEX SECONDS     wait until the log has a line that matches"""
import fcntl, json, os, re, socket, subprocess, sys, time

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "android")
INIT = "$(grep -slE '^NSpid:\\s[0-9]+\\s1$' /proc/[0-9]*/status | head -1 | cut -d/ -f3)"  # the first process of Android's own namespace
# Ends every program of another mount namespace, until none is left: one that starts while the list is read would keep the card busy.
EMPTY = """me=$(readlink /proc/self/ns/mnt); for i in 1 2 3 4 5 6 7 8; do n=; for p in /proc/[0-9]*; do [ "$(readlink $p/ns/mnt)" != "$me" ] && readlink $p/exe > /dev/null && { n=1; kill -9 ${p#/proc/}; }; done 2> /dev/null; [ "$n" ] || break; sleep 1; done"""  # the kernel's own threads have no exe

# Java programs end without a word if these are not set
ENVIRONMENT = r"""export PATH=/system/bin:/vendor/bin $(tr "\\0" "\\n" < /proc/$(pidof zygote | cut -d" " -f1)/environ | grep -E "^(ANDROID|BOOT|DEX|SYSTEM|STAND)[A-Z0-9_]*=");"""


def talk(path, data, end, seconds):
    with open(path + ".turn", "w") as turn:
        fcntl.flock(turn, fcntl.LOCK_EX)  # one talk at a time: a second one would wait in the machine's queue and time out there
        return _talk(path, data, end, seconds)


def _talk(path, data, end, seconds):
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


def touch(name, way, ms):
    """A finger on the 640x360 screen, from the first point to the last."""
    points = [tuple(int(v) for v in p.split(",")) for p in way.split("-")]
    s = socket.socket(socket.AF_UNIX)
    s.connect(f"{ROOT}/{name}.qmp")
    s.settimeout(5)
    f = s.makefile("rw")

    def ask(command, **arguments):
        f.write(json.dumps({"execute": command, "arguments": arguments}) + "\n")
        f.flush()
        while True:
            answer = json.loads(f.readline())
            if "error" in answer:
                sys.exit(answer["error"]["desc"])
            if "return" in answer:
                return

    def finger(kind, x, y):
        mtt = lambda **more: {"type": "mtt", "data": {"type": kind, "slot": 0, "tracking-id": 1 if kind != "end" else -1, **more}}
        events = [mtt(axis="x", value=0)] if kind != "data" else []
        if kind != "end":
            kind = "data"
            events += [mtt(axis="x", value=x * 32767 // 640), mtt(axis="y", value=y * 32767 // 360)]
        ask("input-send-event", events=events + [{"type": "btn", "data": {"button": "touch", "down": kind != "end"}}])

    f.readline()
    ask("qmp_capabilities")
    finger("begin", *points[0])
    steps = max(1, ms // 20) if len(points) > 1 else 1
    for i in range(1, steps + 1):
        time.sleep(ms / 1000 / steps)
        if len(points) > 1:
            finger("data", *(a + (b - a) * i // steps for a, b in zip(points[0], points[-1])))
    finger("end", 0, 0)


if __name__ == "__main__":
    name, what, arg = sys.argv[1:4]
    seconds = float(sys.argv[4]) if len(sys.argv) > 4 else 20.0
    if what == "screen":
        ppm = os.path.abspath(f"{ROOT}/{name}.ppm")
        talk(f"{ROOT}/{name}.mon", f"screendump {ppm}\n".encode(), rb"never", 1.5)
        subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", ppm, arg], check=True)
    elif what == "touch":
        touch(name, arg, int(sys.argv[4]) if len(sys.argv) > 4 else 80)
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
        if what in ("in", "as-shell"):  # am and settings do not work as root
            quoted = arg.replace("'", "'\\''")
            arg = f"nsenter -t {INIT} -r -m -p -i -u {"-S 2000 -G 2000 " if what == "as-shell" else ""}/system/bin/sh -c '{ENVIRONMENT} {quoted}'"
        code, text = shell(name, arg, seconds)
        print(text, end="")
        sys.exit("no answer" if code is None else code)
