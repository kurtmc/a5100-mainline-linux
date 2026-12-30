#!/usr/bin/env python3
"""How many pictures a second can the camera encode for a movie? One command, about 50 s: movie_speed.py [MACHINE]

Without MACHINE it asks the camera, with Android running (tools/android_camera.py start). MACHINE is one of tools/android_card.sh try, whose numbers only say how the encoders compare.
First our own encoders (mainline/initramfs/moviespeed.c, built by tools/build_helpers.sh), then those of Android that can do 640x360 (MovieSpeed.java). For the numbers of a movie in the app: the camera app must not be
in front, or live view takes its part of the processor. That is the more honest measurement, so do both."""
import glob, os, subprocess, sys, tempfile

P = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, P + "/tools")
import android_shell as a

OURS, SECONDS = 4, 7


def dex():
    sdk = os.environ.get("ANDROID_HOME", os.path.expanduser("~/Android/Sdk"))
    jar, tools = sdk + "/platforms/android-34/android.jar", sdk + "/build-tools/35.0.1"
    with tempfile.TemporaryDirectory() as t:
        subprocess.run(["javac", "-nowarn", "-Xlint:-options", "-source", "8", "-target", "8", "-bootclasspath", jar, "-d", t, P + "/tools/MovieSpeed.java"], check=True)
        subprocess.run([tools + "/d8", "--release", "--min-api", "33", "--lib", jar, "--output", t, *glob.glob(t + "/*.class")], check=True)
        return open(t + "/classes.dex", "rb").read()


def machine(name):
    import base64

    def push(data, path):
        a.shell(name, f"rm -f {path}")
        text = base64.b64encode(data).decode()
        for i in range(0, len(text), 3000):  # the console takes no longer lines
            a.shell(name, f"echo {text[i:i + 3000]} | base64 -d >> {path}")

    return push, lambda command, seconds: a.shell(name, command, seconds)[1]


def camera():
    import camsh
    cam = camsh.Camera()
    return cam.push, lambda command, seconds: cam.run(command, seconds)[1].decode(errors="replace")


push, run = machine(sys.argv[1]) if len(sys.argv) > 1 else camera()
data = run(f"echo /proc/{a.INIT}/root/data/local/tmp", 20).split()[-1]
push(open(P + "/build/moviespeed", "rb").read(), "/tmp/moviespeed")
push(dex(), data + "/moviespeed.dex")
print(run(f"chmod 755 /tmp/moviespeed; /tmp/moviespeed {OURS}; rm /tmp/moviespeed", 60).strip(), flush=True)
java = f"{a.ENVIRONMENT} CLASSPATH=/data/local/tmp/moviespeed.dex app_process /system/bin MovieSpeed {SECONDS}".replace("'", "'\\''")
print(run(f"nsenter -t {a.INIT} -r -m -p -i -u /system/bin/sh -c '{java}' 2>&1; rm {data}/moviespeed.dex", 90).strip())
