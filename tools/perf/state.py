#!/usr/bin/env python3
"""Keeps the state of a running emulated machine and goes on from it later, which takes seconds instead of the minutes (on a busy computer half an hour) that Android needs to start.

state.py save NAME FILE     stops the machine NAME (android_card.sh try) for a moment and writes FILE.memory, FILE.disk and what else belongs to it. The machine then goes on
    --end                   ends the machine instead, and its disk becomes FILE.disk
state.py load NAME FILE     a machine from it, in the background, for LIFE=SECONDS (20000), in the place PLACE=NAME (that of the workspace, or 1 to 7). --plugin=cost.so: with this plugin. --keep: with a disk of its own, for another "save". Else its changes are lost at the end
FILE is complete: kernel, start files, card and the chip's stand-in are those of the machine that was saved, so any workspace can load it (its QEMU is used where it is). FILE.about says what it was made from.
Not for changes to the kernel, to files on the card (system, vendor, host, boot.sh) or to the start itself: these need a real start."""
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


def after(words, word):
    return words[words.index(word) + 1]


def about(to, of):
    """From which files, to compare with one's own. A machine that was loaded has the files of the state it came from"""
    git = lambda *a: subprocess.run(["git", "-C", ROOT, *a], capture_output=True, text=True).stdout.strip()
    if of:
        return open(f"{to}.about", "w").write(f"saved {time.strftime('%F %T')}, workspace {os.path.basename(ROOT)}, from a machine that was loaded from {of}:\n{open(f'{of}.about').read()}")
    card = f"{AT}/card"
    sums = subprocess.run(["md5sum", *sorted(f for f in os.listdir(card) if f != "data.img")], cwd=card, capture_output=True, text=True).stdout
    open(f"{to}.about", "w").write(f"saved {time.strftime('%F %T')}, workspace {os.path.basename(ROOT)}, commit {git('rev-parse', '--short', 'HEAD')}, changed files: {git('status', '--short', '-uno') or 'none'}\n{git('log', '--oneline', '-8')}\nThe card (md5):\n{sums}")


def running(name):
    """The command line of the machine"""
    words = None
    for p in filter(str.isdigit, os.listdir("/proc")):
        try:
            w = open(f"/proc/{p}/cmdline").read().split("\0")[:-1]
        except OSError:
            continue
        if w and w[0].endswith("qemu-system-arm") and f"file:{AT}/{name}.log" in w:
            words = w
    return words


def save(name, to, end):
    words = running(name)
    if not words:
        sys.exit(f"{name} does not run")
    ask = qmp(name)
    ran = ask("query-status")["running"]  # else it stands still because other machines have their turn
    gpu, own = f"{AT}/{name}-gpu", f"{AT}/{name}.img"
    of, registers, chip = None, f"{gpu}/REGISTERS", f"{ROOT}/build/gpu/fake_gpu_host"
    if "-incoming" in words:  # this machine came from a saved state itself
        at = words.index("-incoming")
        of = words[at + 1][len("file:"):-len(".memory")]
        registers, chip = f"{of}.registers", f"{of}.chip"
        del words[at:at + 2]
    kept = not any("snapshot=on" in w for w in words)
    words = [f"if=none,id=d,file={own},format=raw" if w.startswith("if=none,id=d,") else w for w in words]
    json.dump(words, open(f"{to}.words", "w"))
    for path, end_ in ((after(words, "-kernel"), "kernel"), (after(words, "-initrd"), "initrd"), (after(words, "-dtb"), "dtb"), (registers, "registers"), (chip, "chip")):
        if os.path.realpath(path) != os.path.realpath(f"{to}.{end_}"):
            shutil.copy(path, f"{to}.{end_}")
    about(to, of)
    # Whoever lets machines take turns would start this one again in the middle. They use its other monitor, which listens to one at a time: as long as this holds it, they get no answer and leave the machine as it is
    line = socket.socket(socket.AF_UNIX)
    line.settimeout(20)
    line.connect(f"{AT}/{name}.mon")
    line.recv(100)
    ask("stop")
    try:
        if kept:
            copy(own, f"{to}.disk")
        else:  # its card is the file of the state that it was loaded from, and what it wrote is in a file without a name: only QEMU can put them together. Not with drive-backup: that takes its target for a temporary file, too, and deletes it at the end
            size = next(b["inserted"]["image"]["virtual-size"] for b in ask("query-block") if b["device"] == "d")
            with open(f"{to}.disk", "wb") as f:
                f.truncate(size)
            ask("blockdev-add", driver="raw", file={"driver": "file", "filename": f"{to}.disk"}, **{"node-name": "saved"})
            ask("blockdev-backup", device="d", target="saved", sync="full", **{"job-id": "disk", "auto-dismiss": False})
            while (job := next(j for j in ask("query-jobs") if j["id"] == "disk"))["status"] != "concluded":
                time.sleep(0.2)
            ask("job-dismiss", id="disk")
            ask("blockdev-del", **{"node-name": "saved"})
            copy(f"{to}.disk", f"{to}.small")  # without the empty 5 GB, which QEMU has written, too
            os.replace(f"{to}.small", f"{to}.disk")
            if job.get("error"):
                sys.exit(f"the disk was not written: {job['error']}")
        ask("migrate", uri=f"file:{to}.memory")
        migrated(ask)
        if ask("query-status")["running"]:  # whoever lets machines take turns has let this one go on: its disk is already newer than its memory
            os.remove(f"{to}.memory")
            sys.exit("the machine was started again meanwhile. Nothing is saved, try again")
        for what in "disk", "memory":  # before anything is ended
            if not os.path.exists(f"{to}.{what}") or os.stat(f"{to}.{what}").st_blocks < 100 << 11:
                sys.exit(f"{to}.{what} is missing or has less than 100 MB: the state is not saved, the machine goes on")
    except BaseException:
        if ran:
            ask("cont")
        raise
    if end:
        ask("quit")
        time.sleep(2)
        if kept:
            os.remove(own)
    elif ran:
        ask("cont")
    line.close()


def load(name, of, plugin, keep):
    if running(name):
        sys.exit(f"a machine {name} runs in this workspace already: stop it first")
    words = json.load(open(f"{of}.words"))
    old, before = os.path.split(after(words, "-serial")[len("file:"):-len(".log")])
    words = [w.replace(f"{old}/{before}.", f"{AT}/{name}.").replace(f"{old}/{before}-", f"{AT}/{name}-") for w in words]
    ram = next((m[1] for w in words if (m := re.search(r"mem-path=([^,]+)", w))), None)
    gpu = os.path.dirname(ram)
    shared = f"/dev/shm/a5100-swarm-{os.path.basename(ROOT)}"
    os.makedirs(shared, exist_ok=True)
    if os.path.realpath(gpu) != shared:
        shutil.rmtree(gpu, ignore_errors=True) if not os.path.islink(gpu) else os.remove(gpu)
        os.symlink(shared, gpu)
    for word, end in ("-kernel", "kernel"), ("-initrd", "initrd"), ("-dtb", "dtb"):
        words[words.index(word) + 1] = f"{of}.{end}"
    size, registers = re.search(r"size=(\d+)M", " ".join(words))[1], open(f"{of}.registers").read().strip()
    with open(ram, "wb") as f:
        f.truncate(int(size) << 20)
    if os.statvfs(ROOT).f_bavail * os.statvfs(ROOT).f_frsize < 7.5 * (1 << 30):
        sys.exit("less than 7.5 GB of disk are free")
    if keep:
        copy(f"{of}.disk", f"{AT}/{name}.img")
        os.chmod(f"{AT}/{name}.img", 0o644)  # the state for all is read only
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
    life = int(os.environ.get("LIFE", 20000))
    slots = f"{os.path.dirname(ROOT)}/slots"  # the places that all machines on this computer share
    own = os.path.basename(ROOT)
    places = os.environ.get("PLACE", own if os.path.exists(f"{slots}/{own}") else "1 2 3 4 5 7")
    chip = f"'{of}.chip' '{ram}' 0x40000000 {registers} > '{AT}/{name}-chip.log' 2>&1 & h=$!; trap 'kill $h; rm -f \"{ram}\"' EXIT"
    script = f"""got=; for t in $(seq 900); do for s in {places}; do exec 8> {slots}/$s; flock -n 8 && got=$s && break 2; done; sleep 2; done; [ -n "$got" ] || {{ echo "no place became free"; exit 1; }}; {chip}; echo running; timeout {life} "$@" """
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
        save(words[1], os.path.abspath(words[2]), "end" in options)
    else:
        load(words[1], os.path.abspath(words[2]), os.path.abspath(options["plugin"]) if options.get("plugin") else None, "keep" in options)
