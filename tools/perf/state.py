#!/usr/bin/env python3
"""Keeps the state of a running emulated machine and goes on from it later, which takes seconds instead of the minutes (on a busy computer half an hour) that Android needs to start.

state.py save NAME FILE     stops the machine NAME (android_card.sh try) for a moment and writes FILE.memory, FILE.disk and FILE.words. The machine then goes on
    --end                   ends the machine instead, and its disk becomes FILE.disk
state.py load NAME FILE     a machine from it, in the background, for LIFE=SECONDS (2400). --plugin=cost.so: with this plugin. --keep: with a disk of its own, for another "save". Else its changes are lost at the end
Only for the same kernel, the same card and the same amount of memory: whoever changes one of these needs a real start."""
import json, os, re, shutil, signal, socket, subprocess, sys, time
ROOT = os.getcwd() if os.path.exists("tools/android_card.sh") else os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
AT = f"{ROOT}/build/android"


def qmp(name):
    s = socket.socket(socket.AF_UNIX)
    s.connect(f"{AT}/{name}.qmp")
    f = s.makefile("rw")
    f.readline()

    def ask(command, **arguments):
        f.write(json.dumps({"execute": command, "arguments": arguments}) + "\n")
        f.flush()
        while True:
            answer = json.loads(f.readline())
            if "error" in answer:
                sys.exit(f"{command}: {answer['error']['desc']}")
            if "return" in answer:
                return answer["return"]
    ask("qmp_capabilities")
    return ask


def migrated(ask):
    while (state := ask("query-migrate").get("status")) not in ("completed", "failed"):
        time.sleep(0.2)
    if state == "failed":
        sys.exit("the state was not written")


def copy(a, b):
    subprocess.run(["cp", "--sparse=always", "--reflink=auto", a, b], check=True)


def save(name, to, end):
    words = None
    for p in filter(str.isdigit, os.listdir("/proc")):
        try:
            w = open(f"/proc/{p}/cmdline").read().split("\0")[:-1]
        except OSError:
            continue
        if w and w[0].endswith("qemu-system-arm") and f"file:{AT}/{name}.log" in w:
            words = w
    if not words:
        sys.exit(f"{name} does not run")
    ask = qmp(name)
    ran = ask("query-status")["running"]  # else it stands still because other machines have their turn
    json.dump(words, open(f"{to}.words", "w"))
    ask("stop")
    try:
        ask("migrate", uri=f"file:{to}.memory")
        migrated(ask)
        if not end:
            copy(f"{AT}/{name}.img", f"{to}.disk")
        if ask("query-status")["running"]:  # whoever lets machines take turns has let this one go on: its disk is already newer than its memory
            os.remove(f"{to}.memory")
            sys.exit("the machine was started again meanwhile. Nothing is saved, try again")
    except BaseException:
        if ran:
            ask("cont")
        raise
    if end:
        ask("quit")
        time.sleep(2)
        copy(f"{AT}/{name}.img", f"{to}.disk")  # not renamed: FILE may be on another disk
        os.remove(f"{AT}/{name}.img")
    elif ran:
        ask("cont")


def load(name, of, plugin, keep):
    words = json.load(open(f"{of}.words"))
    old = os.path.dirname(re.search(r"file:(.*)\.log", " ".join(words))[1])
    before = re.search(r"file:.*/(\w+)\.log", " ".join(words))[1]
    words = [w.replace(f"{old}/{before}.", f"{AT}/{name}.").replace(f"{old}/{before}-", f"{AT}/{name}-") for w in words]
    ram = next((m[1] for w in words if (m := re.search(r"mem-path=([^,]+)", w))), None)
    gpu = os.path.dirname(ram)
    shared = f"/dev/shm/a5100-swarm-{os.path.basename(ROOT)}"
    os.makedirs(shared, exist_ok=True)
    if os.path.realpath(gpu) != shared:
        shutil.rmtree(gpu, ignore_errors=True) if not os.path.islink(gpu) else os.remove(gpu)
        os.symlink(shared, gpu)
    if not os.path.exists(f"{gpu}/machine.dtb"):
        shutil.copy(f"{of}.dtb", f"{gpu}/machine.dtb")
    size, registers = re.search(r"size=(\d+)M", " ".join(words))[1], open(f"{of}.registers").read().strip()
    with open(ram, "wb") as f:
        f.truncate(int(size) << 20)
    if os.statvfs(ROOT).f_bavail * os.statvfs(ROOT).f_frsize < 7.5 * (1 << 30):
        sys.exit("less than 7.5 GB of disk are free")
    if keep:
        copy(f"{of}.disk", f"{AT}/{name}.img")
    else:
        words = [w.replace(f"file={AT}/{name}.img", f"file={of}.disk") + (",snapshot=on" if w.startswith("if=none,id=d,") else "") for w in words]
    at = words.index("-plugin") if "-plugin" in words else None
    if at:
        del words[at:at + 2]
    env = dict(os.environ, TMPDIR=AT, LD_LIBRARY_PATH=re.search(r"^(.*)/bin/", words[0])[1] + "/lib")
    if plugin:
        words += ["-plugin", f"{plugin},out={shared}/instructions"]
        env["LD_PRELOAD"] = plugin
    open(f"{AT}/{name}.log", "w").close()
    life = int(os.environ.get("LIFE", 2400))
    slots = f"{os.path.dirname(ROOT)}/slots"  # the places that all machines on this computer share
    chip = f"{ROOT}/build/gpu/fake_gpu_host '{ram}' 0x40000000 {registers} > '{AT}/{name}-chip.log' 2>&1 & h=$!; trap 'kill $h; rm -f \"{ram}\"' EXIT"
    script = f"""for t in $(seq 900); do for s in 4 5 1 2 3 7; do exec 8> {slots}/$s; flock -n 8 && break 2; done; sleep 2; done; {chip}; echo running; timeout {life} "$@" """
    p = subprocess.Popen(["bash", "-c", script, "state"] + words + ["-incoming", f"file:{of}.memory"], env=env, start_new_session=True, stdout=open(f"{AT}/{name}-try.out", "w"), stderr=subprocess.STDOUT)
    for _ in range(3600):
        if p.poll() is not None:
            sys.exit(f"it ended: {open(f'{AT}/{name}-try.out').read()[-600:]}")
        try:
            ask = qmp(name)
            break
        except OSError:
            time.sleep(0.5)
    while ask("query-status")["status"] in ("inmigrate", "prelaunch"):
        time.sleep(0.2)
    turns = f"{os.path.dirname(ROOT)}/TURNS"
    if os.path.exists(turns) and time.time() - os.path.getmtime(turns) < 60:
        return print(f"loaded. It goes on when its turn comes, see {turns}")
    if ask("query-status")["status"] != "running":
        ask("cont")
    print("running")


if __name__ == "__main__":
    options = dict(a[2:].partition("=")[::2] for a in sys.argv[1:] if a.startswith("--"))
    words = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(words) != 3 or words[0] not in ("save", "load"):
        sys.exit(__doc__)
    if words[0] == "save":
        g = f"{AT}/{words[1]}-gpu"
        shutil.copy(f"{g}/machine.dtb", f"{words[2]}.dtb")
        shutil.copy(f"{g}/REGISTERS", f"{words[2]}.registers")
        save(words[1], os.path.abspath(words[2]), "end" in options)
    else:
        load(words[1], os.path.abspath(words[2]), os.path.abspath(options["plugin"]) if options.get("plugin") else None, "keep" in options)
