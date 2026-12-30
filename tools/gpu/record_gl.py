#!/usr/bin/env python3
"""Records what Android's programs ask of OpenGL ES (tools/gpu/record_gl.c), in an emulated machine that runs.
The recordings contain what is on the screen: never publish them.

record_gl.py build             makes build/gpu/librecord_gl.so
record_gl.py on MACHINE        puts it into the machine. Each program that starts from now on is recorded
record_gl.py get MACHINE DIR   takes the recordings out
record_gl.py off MACHINE"""
import glob, io, os, socket, subprocess, sys, tarfile

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
sys.path.insert(0, os.path.join(ROOT, "tools"))
import android_shell

LIBRARY = f"{ROOT}/build/gpu/librecord_gl.so"
INSIDE = "/proc/$A/root/data/local"
FIND = f"A={android_shell.INIT}; "


def inside(machine, command):
    """As root in Android"""
    return subprocess.run([sys.executable, "-B", f"{ROOT}/tools/android_shell.py", machine, "in", command, "60"], capture_output=True, text=True).stdout


def talk(machine, command, data=None):
    """Runs a command beside Android with a connection to this computer as its input (data) or its output."""
    server = socket.create_server(("127.0.0.1", 0))
    server.settimeout(60)
    port = server.getsockname()[1]
    way = f"nc 10.0.2.2 {port} < /dev/null | ({command})" if data else f"({command}) | nc 10.0.2.2 {port}"
    android_shell.shell(machine, FIND + f"({way}) > /dev/null 2>&1 &")
    s, _ = server.accept()
    s.settimeout(60)
    if data:
        s.sendall(data)
        s.close()
        return b""
    got = io.BytesIO()
    while part := s.recv(1 << 16):
        got.write(part)
    return got.getvalue()


def main(what, machine=None, folder=None):
    if what == "build":
        ndk = os.environ.get("NDK") or sorted(glob.glob(os.path.expanduser("~/Android/Sdk/ndk/*")))[-1]
        subprocess.run([f"{ndk}/toolchains/llvm/prebuilt/linux-x86_64/bin/clang", "--target=armv7a-linux-androideabi33", "-mcpu=cortex-a5", "-mfpu=vfpv4-d16", "-mfloat-abi=softfp", "-O2", "-shared", "-fPIC",
                        "-Wall", "-Wno-unused-function", "-DEGL_EGLEXT_PROTOTYPES", f"-I{ROOT}/build/gpu/gl", f"-I{ROOT}/tools/gpu", "-o", LIBRARY, f"{ROOT}/tools/gpu/record_gl.c", "-llog"], check=True)
    elif what == "on":
        android_shell.shell(machine, FIND + f"mkdir -p {INSIDE}/debug/gles {INSIDE}/tmp/gl; chmod 777 {INSIDE}/tmp/gl; chmod 755 {INSIDE}/debug {INSIDE}/debug/gles")
        talk(machine, f"cat > {INSIDE}/debug/gles/librecord_gl.so; chmod 644 {INSIDE}/debug/gles/*", open(LIBRARY, "rb").read())
        print(android_shell.shell(machine, "sleep 1; " + FIND + f"ls -l {INSIDE}/debug/gles")[1])
        print(inside(machine, "setprop debug.gles.layers librecord_gl.so; getprop debug.gles.layers"))
    elif what == "get":
        os.makedirs(folder, exist_ok=True)
        with tarfile.open(fileobj=io.BytesIO(talk(machine, f"tar czf - -C {INSIDE}/tmp/gl .")), mode="r:gz") as t:
            t.extractall(folder, filter="data")
        for name in sorted(os.listdir(folder)):
            print(name, os.path.getsize(f"{folder}/{name}"))
    elif what == "off":
        print(inside(machine, "setprop debug.gles.layers ''; rm -rf /data/local/debug/gles /data/local/tmp/gl"))


if __name__ == "__main__":
    main(*sys.argv[1:]) if len(sys.argv) > 1 else print(__doc__)
