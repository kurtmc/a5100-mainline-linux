#!/usr/bin/env python3
"""Put Java functions into Android's framework.jar in place of its own ones: android_java.py IN.jar OUT.jar

mainline/android/java/Kept.java says what they do. The files in its folder stubs only tell the compiler what Android has there. Nothing of them gets into the jar.
tools/AndroidJava.java changes the jar, with a library from the Android SDK's command line tools. Android's own functions stay in it under another name, and two classes get one more field."""
import glob, os, re, subprocess, sys, tempfile, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE = HERE + "/../mainline/android/java"
SDK = os.environ.get("ANDROID_HOME", os.path.expanduser("~/Android/Sdk"))


def newest(pattern):
    return max(glob.glob(f"{SDK}/{pattern}"), key=lambda p: [int(x) for x in re.findall(r"\d+", p[len(SDK):])])


def main(old, new):
    android, tools = newest("platforms/android-34/android.jar"), newest("build-tools/*")
    libraries = ":".join(p for n in ("smali-dexlib2", "smali-util", "guava", "failureaccess", "jsr305") for p in glob.glob(f"{SDK}/cmdline-tools/latest/lib/external/**/{n}-*.jar", recursive=True))
    with tempfile.TemporaryDirectory() as t:
        run = lambda *words: subprocess.run([str(w) for w in words], check=True)
        run("javac", "-nowarn", "-Xlint:-options", "-Xlint:-unchecked", "-source", 11, "-target", 11, "-encoding", "utf-8", "-cp", android, "-sourcepath", SOURCE + "/stubs", "-implicit:none", "-d", t + "/classes", SOURCE + "/Kept.java")
        run(tools + "/d8", "--release", "--min-api", 33, "--lib", android, "--classpath", SOURCE + "/stubs", "--output", t, *glob.glob(t + "/classes/**/*.class", recursive=True))
        os.rename(t + "/classes.dex", t + "/kept.dex")
        os.mkdir(t + "/dex")
        run("java", "-cp", libraries, HERE + "/AndroidJava.java", old, t + "/kept.dex", t + "/dex")
        with zipfile.ZipFile(old) as a, zipfile.ZipFile(t + "/jar", "w") as b:
            for e in a.infolist():
                changed = f"{t}/dex/{e.filename}"
                b.writestr(e, open(changed, "rb").read() if os.path.isfile(changed) else a.read(e))
            last = f"classes{1 + sum(n.endswith('.dex') for n in a.namelist())}.dex"
            b.writestr(zipfile.ZipInfo(last, (2008, 1, 1, 0, 0, 0)), open(t + "/kept.dex", "rb").read())
        run(tools + "/zipalign", "-f", 4, t + "/jar", new)


if __name__ == "__main__":
    main(*sys.argv[1:])
