#!/usr/bin/env python3
"""Rotates photos as playback does (Turn.java), on this computer: turn_test.py. The 12 bytes that change have to give the right orientation, and everything else in the file has to stay as it was."""
import os, subprocess, sys, tempfile
from PIL import Image

P = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
SDK = os.environ.get("ANDROID_HOME", os.path.expanduser("~/Android/Sdk")) + "/platforms/android-34/android.jar"
MAIN = """package local.a5100.camera;
import java.nio.file.*;
public class Try {
    public static void main(String[] a) throws Exception {
        for (String f : a) for (int d = 0; d < 360; d += 90) {
            byte[] all = Files.readAllBytes(Paths.get(f)), head = java.util.Arrays.copyOf(all, Turn.HEAD);
            System.out.print(Turn.put(head, Math.min(all.length, head.length), d) + " ");
            System.arraycopy(head, 0, all, 0, Math.min(all.length, head.length));
            Files.write(Paths.get(f + "." + d), all);
        }
    }
}"""

with tempfile.TemporaryDirectory() as t:
    subprocess.run(["gcc", "-O2", "-o", f"{t}/test_photo", f"{P}/tools/test_photo.c"], check=True)
    subprocess.run([f"{t}/test_photo", f"{t}/ours.jpg"], input=bytes([128, 110]) * 24000000, check=True)
    noted = Image.Exif()
    noted[0x10F], noted[0x112], noted[0x131] = "somebody", 6, "their program"
    picture = Image.new("RGB", (64, 48), "red")
    picture.save(f"{t}/noted.jpg", exif=noted)  # the other byte order, and with a note
    picture.save(f"{t}/none.jpg")  # no details at all
    os.makedirs(f"{t}/local/a5100/camera")
    open(f"{t}/local/a5100/camera/Try.java", "w").write(MAIN)
    subprocess.run(["javac", "-nowarn", "-cp", SDK, "-d", f"{t}/classes", f"{t}/local/a5100/camera/Try.java", f"{P}/mainline/android/app/src/local/a5100/camera/Turn.java"], check=True)
    names = ["ours", "noted", "none"]
    places = list(map(int, subprocess.run(["java", "-cp", f"{t}/classes:{SDK}", "local.a5100.camera.Try", *(f"{t}/{n}.jpg" for n in names)], check=True, capture_output=True, text=True).stdout.split()))
    bad = 0
    for n, name in enumerate(names):
        before = open(f"{t}/{name}.jpg", "rb").read()
        old = dict(Image.open(f"{t}/{name}.jpg").getexif())
        for i, (degrees, note) in enumerate(((0, 1), (90, 6), (180, 3), (270, 8))):
            at, after = places[n * 4 + i], open(f"{t}/{name}.jpg.{degrees}", "rb").read()
            if name == "none":
                good = at == -1 and after == before
            else:
                new = dict(Image.open(f"{t}/{name}.jpg.{degrees}").getexif())
                good = new.pop(0x112, 0) == note and at > 0 and after[:at] + after[at + 12:] == before[:at] + before[at + 12:] and all(old[k] == v for k, v in new.items()) and set(old) - set(new) <= {0x112, 0x131}
                good &= name != "noted" or new[0x131] == "their program"
            bad += not good
            print("good" if good else "BAD ", name, degrees, f"at {at}")
sys.exit(bad > 0)
