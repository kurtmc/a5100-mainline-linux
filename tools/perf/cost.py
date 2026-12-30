#!/usr/bin/env python3
"""What does the emulated camera do for a task, and what would that cost the real one? Works the plugin tools/cost.c in a machine of android_card.sh try.

cost.py WORKLOAD [RUNS]          one of those in workloads.py, 5 times: a line for each run, medians, and where the cost is. --name=app (the machine), --label=WORD (for the file), --rows=N, --only=PROCESS (tables for one process), --price=near=43,.. (other costs)
cost.py shell 'COMMAND' [RUNS]   a command as the user shell in Android. --root: as root beside Android
cost.py boot                     starts a machine and counts from the kernel on until the home screen stands. Takes long. --disk=FILE: a card that Android has run from before, else it is the first start with an empty data.img. The machine then goes on running
cost.py show FILE [FILE]         the tables of a saved result again, or of two results the difference
Results are saved in build/cost/WORKLOAD[-LABEL].json.

The columns: ms = what a Cortex-A5 with 504 MHz would need: 2 ns for each instruction and each further word of those that move several, 43 ns for a line from the second cache, 185 ns from memory, 53 ns if it was fetched ahead, and so on (cost.c), and what floating point waits for its own results (waits, also in ms). The sum is only a guide: compare it with itself.
M instr = million instructions. near, far, ahead = thousands of lines from the second cache, from memory, from memory but fetched ahead. "code": how much of the ms is waiting for code. calls = how often the function began."""
import collections, glob, hashlib, json, os, re, socket, statistics, subprocess, sys, time
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.dirname(HERE)]
import android_shell, symbols, workloads

ROOT = os.getcwd() if os.path.exists("tools/android_card.sh") else os.path.dirname(os.path.dirname(HERE))  # the workspace that it is started in
android_shell.ROOT = f"{ROOT}/build/android"
SAVED, FILES = f"{ROOT}/build/cost", "/dev/shm/a5100-cost-files"  # the names of functions, for all machines on this computer
CONTROL = os.environ.get("COST", f"/dev/shm/a5100-swarm-{os.path.basename(ROOT)}/instructions")
TURNS = f"{os.path.dirname(ROOT)}/TURNS"  # who runs now, if several machines on this computer take turns. The others stand still, with their clock
THREAD = np.dtype([("tid", "<u4"), ("tgid", "<u4"), ("name", "S16")])
COUNT = np.dtype([("thread", "<u4"), ("pc", "<u4"), ("instructions", "<u2"), ("words", "<u2"), ("divides", "<u2"), ("waits", "<i2"), ("runs", "<u8")] + [(n, "<u4") for n in ("code_near", "code_far", "near", "far", "store_near", "store_far", "ahead", "walks", "pages", "jumps", "code_ahead", "code_walks", "code_pages", "wrong")])
PRICES = ["instruction", "near", "far", "store_near", "store_far", "ahead", "walk", "divide", "clock"]
LATER = ["code_near", "code_far", "wrong", "indirect", "trap", "small", "pack"]  # prices that came with model 3
MODELS = {0x74736F63: 1, 0x32736F63: 2, 0x33736F63: 3}  # what a result file begins with


class Machine:
    """The emulated one"""

    def __init__(self, name):
        self.name, self.slow, self.counting = name, 30, False
        self.price, self.stood = "", 0

    def paused(self):
        try:
            if "/" in self.name or time.time() - os.path.getmtime(TURNS) > 60:  # nobody writes it any more
                return False
            text = open(TURNS).read() or (time.sleep(0.2), open(TURNS).read())[1]  # it was just being written
            return f" {os.path.basename(ROOT)}:paused" in text
        except OSError:
            return False

    def turn(self):
        """Waits until the machine runs, and says for how many seconds it did not"""
        begin = time.time()
        if not self.paused():
            return 0
        print(f"{time.strftime('%T')} the machine is paused, others have their turn: waiting", flush=True)
        while self.paused():
            time.sleep(2)
        time.sleep(1)
        print(f"{time.strftime('%T')} it runs", flush=True)
        self.stood += time.time() - begin
        return time.time() - begin

    def patient(self, s, call, seconds):
        """call(), which waits for the socket s, for so many seconds in which the machine runs"""
        s.settimeout(2)
        while True:
            try:
                return call()
            except TimeoutError:
                self.turn()
                seconds -= 2
                if seconds <= 0:
                    raise

    def ask(self, words, seconds=60):
        """An order to the plugin. It carries them out when the machine's processors run"""
        self.turn()
        with socket.socket(socket.AF_UNIX) as s:
            try:
                s.connect(CONTROL + ".ctl")
                s.sendall(words.encode() + b"\n")
                got = self.patient(s, lambda: s.recv(4096), seconds).decode().strip()
            except OSError as e:
                sys.exit(f"no answer from the plugin at {CONTROL}.ctl ({e}). The machine has to be started with it: see tools/cost.c")
        if got.startswith("ERROR"):
            sys.exit(f"the plugin says: {got}")
        return got

    def root(self, command, seconds=30):
        """As android_shell.shell, which is slow with megabytes"""
        mark, got, tail = f"end{time.time_ns()}", [], b""
        self.turn()
        with socket.socket(socket.AF_UNIX) as s:
            s.connect(f"{android_shell.ROOT}/{self.name}.sh")
            s.settimeout(1)
            s.sendall(f"{command}\necho {mark}-$?\n".encode())
            stop = time.time() + seconds * self.slow
            while time.time() < stop and not re.search(rf"{mark}-\d+\s".encode(), tail):
                try:
                    part = s.recv(1 << 16)
                except TimeoutError:
                    waited = self.turn()
                    stop += waited
                    if not waited:
                        s.sendall(b"\n")
                    continue
                if not part:
                    break
                got.append(part)
                tail = tail[-60:] + part
        text = b"".join(got).decode(errors="replace").replace("\r", "")
        if mark + "-" not in text:
            print("NO ANSWER to", command[:100], flush=True)
        return text[:text.find(mark + "-")].strip()

    def get(self, command, seconds=60):
        """What a command outside Android prints, as bytes, through the machine's network: its console passes only 20 kB a second"""
        with socket.create_server(("127.0.0.1", 0)) as server:
            self.root(f"n=eth0; ip link set $n up; ip rule | grep -q ^1: || ip rule add pref 1 to 10.0.2.0/24 lookup main; ip addr show $n | grep -q 10.0.2.15 || ip addr add 10.0.2.15/24 dev $n; ({command}) 2> /dev/null | nc 10.0.2.2 {server.getsockname()[1]} > /dev/null 2>&1 &", 10)
            try:
                s, got = self.patient(server, server.accept, seconds)[0], []
                while part := self.patient(s, lambda: s.recv(1 << 20), seconds):
                    got.append(part)
                return b"".join(got)
            except TimeoutError:
                print("NO DATA from", command[:100], flush=True)
                return b""

    def enter(self, command, seconds, user):
        quoted = command.replace("'", "'\\''")
        return self.root(f"nsenter -t {android_shell.INIT} -r -m -p -i -u {'-S 2000 -G 2000 ' if user else ''}/system/bin/sh -c '{android_shell.ENVIRONMENT} {quoted}'", seconds)

    def inside(self, command, seconds=30):
        return self.enter(command, seconds, False)

    def user(self, command, seconds=30):
        return self.enter(command, seconds, True)

    def push(self, path, to):
        """Through the console: only for small files"""
        import base64
        text = base64.b64encode(open(path, "rb").read()).decode()
        self.root(f"rm -f {to}.64")
        for i in range(0, len(text), 3000):
            self.root(f"echo {text[i:i + 3000]} >> {to}.64")
        self.root(f"base64 -d {to}.64 > {to}; rm {to}.64; chmod 755 {to}")

    def press(self, steps, seconds=20):
        if "yes" not in self.root("[ -x /run/press ] && echo yes"):
            self.push(f"{ROOT}/build/press", "/run/press")
        return self.root(f"/run/press {steps}", seconds)

    def count(self):
        if not getattr(self, "switch", None):
            self.switch = "0x" + self.root("grep -w __switch_to /proc/kallsyms").split()[0]
        self.ask(f"start {self.switch} {self.price}")
        self.stood = 0
        self.counting = True

    def pause(self):
        """The end of what counts"""
        if self.counting:
            self.counting = False
            self.answer = self.ask(f"stop {CONTROL}.result", 300)

    def maps(self):
        """{process: [(first, last, offset, file)]} of the code that is mapped now, and the names of the processes"""
        found, names = {}, {}
        text = self.get("grep -aH . /proc/[0-9]*/cmdline | cut -c1-150; echo ==; grep -HE '^[0-9a-f-]+ ..x' /proc/[0-9]*/maps").decode(errors="replace")
        lines, _, areas = text.partition("==\n")
        for m in re.finditer(r"^/proc/(\d+)/cmdline:([^\0\n]+)", lines, re.M):
            names.setdefault(int(m[1]), m[2])
        for m in re.finditer(r"^/proc/(\d+)/maps:([0-9a-f]+)-([0-9a-f]+) \S+ ([0-9a-f]+) \S+ \d+ *(.*)", areas, re.M):
            found.setdefault(int(m[1]), []).append((int(m[2], 16), int(m[3], 16), int(m[4], 16), m[5] or "(memory)"))
        return found, names

    def kernel(self):
        """The kernel's functions, for this kernel and the modules of this machine"""
        stamp = hashlib.md5(self.root("uname -v; cat /proc/modules; cat /proc/sys/kernel/random/boot_id").encode()).hexdigest()
        path = f"{FILES}/kallsyms-{stamp}"
        if not os.path.exists(path):
            text = self.get("grep -E '^[0-9a-f]+ [tTwW] ' /proc/kallsyms | cut -d' ' -f1,3-").decode()
            open(path, "w").write(text)
        names = {}
        for l in open(path):
            address, _, name = l.strip().partition(" ")
            if re.fullmatch("[0-9a-f]{8}", address) and not name.startswith("mmio"):  # these are memcpy and memset
                names.setdefault(int(address, 16) & ~1, (0, name.replace("\t", " ")))
        return symbols.Table(names)

    def tables(self, wanted):
        """{file: its functions} for files that a process has mapped, given as {file: process}"""
        inside = {f: f"/proc/{p}/root{f}" for f, p in wanted.items()}
        text = self.get("md5sum " + " ".join(f"'{i}'" for i in inside.values()), 120).decode(errors="replace")
        sums, found = {m[2]: m[1] for m in re.finditer(r"([0-9a-f]{32}) [ *](.*)", text)}, {}
        for f, i in inside.items():
            kept = f"{FILES}/{sums.get(i)}"
            if i not in sums:
                found[f] = symbols.Table({})
                continue
            if not os.path.exists(kept):
                data = self.fetch(i, f, sums[i])
                t = symbols.Table.file(data or b"")
                json.dump([[[int(a), int(e - a), n] for a, e, n in zip(t.starts, t.ends, t.names)], t.loads], open(f"{kept}.{os.getpid()}", "w"))
                os.rename(f"{kept}.{os.getpid()}", kept)
            names, loads = json.load(open(kept))
            found[f] = symbols.Table({a: (s, n) for a, s, n in names}, [tuple(l) for l in loads])
        return found

    def fetch(self, inside, path, md5):
        """The file is in one of the images of the card, or it comes through the console"""
        card = os.environ.get("CARD", f"{ROOT}/build/android/card")
        for image, tries in ("gpu", [path]), ("system", [path, re.sub("^/apex/", "/system/apex/", path)]), ("vendor", [path.removeprefix("/vendor")]), ("host", [path]):
            for p in tries:
                if os.path.exists(f"{card}/{image}.erofs"):
                    data = subprocess.run(["dump.erofs", "--cat", f"--path={p}", f"{card}/{image}.erofs"], capture_output=True).stdout
                    if hashlib.md5(data).hexdigest() == md5:
                        return data
        data = self.get(f"cat '{inside}'")
        return data if hashlib.md5(data).hexdigest() == md5 else print("cannot read", path) and None


def read(path):
    data = open(path, "rb").read()
    magic, threads, counts, size = np.frombuffer(data, "<u4", 4)
    if magic not in MODELS or size != COUNT.itemsize:
        sys.exit(f"{path} comes from another version of cost.c")
    at = 16
    names = PRICES + (LATER if MODELS[magic] > 2 else [])
    price = dict(zip(names, map(int, np.frombuffer(data, "<u4", len(names), at))))
    at += 4 * len(names)
    price["model"] = MODELS[magic]
    t = np.frombuffer(data, THREAD, threads, at)
    return t, np.frombuffer(data, COUNT, counts, at + t.nbytes), price


COLUMNS = ["ms", "code", "instr", "near", "far", "ahead", "store", "walks", "divides", "calls", "waits", "jumps", "l1i", "l1d", "itlb", "dtlb", "code_pages", "data_pages", "wrong"]  # part of ms: waits for results (model 2: of floating point only. 3: less what starts together with the instruction before), and jumps, what a branch or an entry into the kernel costs beyond its instructions. Then thousands of what the processor's own counters count, too: lines that the first caches did not have (code, data), pages that the TLB did not have, pages that the small table before it did not have, mispredicted branches


def columns(c, p):
    """For each piece of code: ms, ms that go into waiting for code, million instructions, thousand lines and pages"""
    runs = c["runs"].astype(float)
    code = c["code_near"] * float(p.get("code_near", p["near"])) + c["code_far"] * float(p.get("code_far", p["far"]))
    jumps = c["jumps"] * float(p["model"] > 2)
    ns = runs * ((c["instructions"].astype(float) + c["words"] + c["waits"]) * p["instruction"] + c["divides"].astype(float) * p["divide"]) + code + c["near"] * float(p["near"]) + c["far"] * float(p["far"]) \
        + c["store_near"] * float(p["store_near"]) + c["store_far"] * float(p["store_far"]) + c["ahead"] * float(p["ahead"]) + c["walks"] * float(p["walk"]) + c["pages"] * float(p.get("small", 0)) + jumps
    k = lambda *names: sum(c[n].astype(float) for n in names) / 1e3
    return np.stack([ns / 1e6, code / 1e6, runs * c["instructions"] / 1e6, k("near", "code_near"), k("far", "code_far"), k("ahead"), k("store_near", "store_far"), k("walks"), runs * c["divides"] / 1e3, 0 * runs, runs * c["waits"] * p["instruction"] / 1e6, jumps / 1e6, k("code_near", "code_far", "code_ahead"), k("near", "far", "ahead", "store_near", "store_far") - k("code_ahead"),
                     k("code_walks"), k("walks") - k("code_walks"), k("code_pages"), k("pages") - k("code_pages"), k("wrong")], 1)


def short(name):
    return re.sub(r"^/(system|vendor|apex/[^/]+)/(lib|bin|framework/arm|framework)/", "", name)


def analyse(m, path, tables):
    """Sums of the columns by process, thread, library and function"""
    threads, c, price = read(path)
    v = columns(c, price)
    maps, commands = m.maps()
    tgid = threads["tgid"][c["thread"]]
    comm = [t.decode(errors="replace") for t in threads["name"]]
    main = {int(t["tgid"]): comm[i] for i, t in enumerate(threads) if t["tid"] == t["tgid"]}
    pieces, process_of = [], {}
    for g in map(int, np.unique(tgid)):
        name = commands.get(g) or main.get(g, "?")
        name = "idle" if g == 0 else os.path.basename(name.split(" ")[0]) if name.startswith("/") else name.split(" ")[0]
        process_of[g] = name if g in maps or g == 0 else f"[{main.get(g, '?')}]" if g not in commands else name
    zygote = next((p for p, n in commands.items() if n.startswith("zygote")), None)
    # which file
    library, offset, owner = np.full(len(c), -1), np.zeros(len(c), np.int64), {}
    names = ["kernel", "(not mapped any more)"]
    index = {n: i for i, n in enumerate(names)}
    pc = c["pc"].astype(np.int64)
    kernel = pc >= (int(m.switch, 16) & 0xF0000000) - 0x1000000  # its modules lie in the 16 MB before it. It begins at 0xb0000000 with CONFIG_VMSPLIT_3G_OPT
    library[kernel] = 0
    offset[kernel] = pc[kernel]
    for g in map(int, np.unique(tgid)):
        rows = np.nonzero((tgid == g) & ~kernel)[0]
        regions = sorted(maps.get(g) or maps.get(zygote) or [])
        if not len(rows):
            continue
        if not regions:
            library[rows] = 1
            continue
        starts = np.array([r[0] for r in regions])
        n = np.searchsorted(starts, pc[rows], side="right") - 1
        for k in np.unique(n):
            some = rows[n == k]
            if k >= 0:
                first, last, off, file = regions[k]
                inside = some[pc[some] < last]
                i = index.setdefault(file, len(index))
                if i == len(names):
                    names.append(file)
                if g in maps or i not in owner:
                    owner[i] = g if g in maps else zygote
                library[inside] = i
                offset[inside] = pc[inside] - first + off
        library[rows[library[rows] < 0]] = 1
    # which function, for the files that count
    label = np.full(len(c), -1)
    calls = np.zeros(len(c))
    labels = []
    order = sorted(range(len(names)), key=lambda i: -v[library == i, 0].sum())
    if "kernel" not in tables:
        tables["kernel"] = m.kernel()
    new = {names[i]: owner[i] for i in order[:60] if i > 1 and names[i] not in tables and names[i].startswith("/") and "(deleted)" not in names[i]}
    if new:
        tables |= m.tables(new)
    for i in order[:60]:
        rows = np.nonzero(library == i)[0]
        if not len(rows) or i == 1:
            continue
        t = tables.get(names[i]) or symbols.Table({})
        where, begins = t.places(offset[rows])
        used, inverse = np.unique(where, return_inverse=True)
        label[rows] = np.array([len(labels) + k for k in range(len(used))])[inverse]
        labels += [f"{short(names[i])}\t{t.names[u] if u >= 0 else '?'}" for u in used]
        calls[rows] = np.where(begins, c["runs"][rows], 0)
    v[:, COLUMNS.index("calls")] = calls
    total = v.sum(0)

    def group(key, text, extra=None):
        out = collections.defaultdict(lambda: np.zeros(len(COLUMNS)))
        for k in np.unique(key):
            rows = key == k
            out[text(int(k))] += v[rows].sum(0)
        return {k: list(map(float, x)) for k, x in out.items()}
    # np.unique in a loop is slow for functions: sort them once
    def fast(key, text):
        order = np.argsort(key, kind="stable")
        ks, first = np.unique(key[order], return_index=True)
        sums = np.add.reduceat(v[order], first, axis=0) if len(ks) else []
        out = collections.defaultdict(lambda: np.zeros(len(COLUMNS)))
        for k, s in zip(ks, sums):
            out[text(int(k))] += s
        return {k: list(map(float, x)) for k, x in out.items()}
    process = lambda t: process_of[int(threads["tgid"][t])]
    both = c["thread"].astype(np.int64)
    return dict(total=list(map(float, total)), process=fast(tgid.astype(np.int64), lambda g: process_of[g]), thread=fast(both, lambda t: f"{process(t)}\t{comm[t]}"),
                both=fast(both * 4096 + library, lambda k: f"{process(k // 4096)}\t{comm[k // 4096]}\t{short(names[k % 4096])}"),
                library=fast(both * 4096 + library, lambda k: f"{process(k // 4096)}\t{short(names[k % 4096])}"), function=fast(both * (1 << 32) + label + 1, lambda k: f"{process(k >> 32)}\t{labels[(k & 0xFFFFFFFF) - 1] if k & 0xFFFFFFFF else 'rest' + chr(9) + '?'}"), price=price)


def merged(table, process=None):
    """Without the first word, the process, or only for this one"""
    out = collections.defaultdict(lambda: np.zeros(len(COLUMNS)))
    for k, x in table.items():
        p, _, rest = k.partition("\t")
        if process is None or p == process:
            out[rest] += x
    return out


def show(title, table, total, per, rows, calls=False):
    print(f"\n{title:46.46}   share       ms  M instr    near     far   ahead   store   walks   waits   jumps" + ("    calls" if calls else ""))
    top = sorted(table.items(), key=lambda t: -t[1][0])
    for name, x in top[:rows]:
        if x[0] < total * 0.001:
            break
        x = np.array(x) / per
        print(f"{name.replace(chr(9), '  '):46.46} {100 * x[0] * per / total:6.1f}% {x[0]:8.2f} {x[2]:8.2f} " + " ".join(f"{x[i]:7.1f}" for i in (3, 4, 5, 6, 7)) + f" {x[10]:7.2f} {x[11]:7.2f}" + (f" {x[9]:8.1f}" if calls else ""))


# Programs that a workload, android_shell.py and watch.sh start. They cost a fixed amount per run, so per picture they grow when fewer pictures come
COMMANDS = {f"[{n}]" for n in "sh sleep cmd am input grep cut pidof seq sed awk sort head tail cat tr ps nsenter dumpsys logcat getprop date".split()} | {"sh"}


def parts(r):
    """What is not Android's work on the camera, and the rest: {idle, test, emulator, Android}"""
    zero = np.zeros(len(COLUMNS))
    some = lambda names: sum((np.array(r["process"][n]) for n in names if n in r["process"]), zero)
    out = dict(idle=some(["idle"]), test=some([] if "marks" in r else COMMANDS))  # while Android starts, its own scripts run such programs, too
    # They play the chip and the camera. The display module (screen.c, copy()) copies the finished picture for the emulated screen, the camera's shows the chip's memory
    out["emulator"] = some(["fake_gpu", "stand_in"]) + sum((np.array(x) for k, x in r["library"].items() if k.endswith("hw/hwcomposer.waydroid.so")), zero)
    out["Android"] = np.array(r["total"]) - sum(out.values())
    return out


def spread(good, only=None, most=6):
    """{name: the ms per piece of work in each run} of what can be compared: Android's part, the largest processes or the one process and its threads"""
    out = {"Android without idle, test, emulator": [parts(r)["Android"][0] / r["work"] for r in good]}
    if only:
        out[only] = [r["process"].get(only, [0])[0] / r["work"] for r in good]
    tables = [{k.replace("\t", "  "): x[0] for k, x in r["thread"].items() if k.split("\t")[0] == only} if only else
              {k: x[0] - sum(y[0] for l, y in r["library"].items() if l == k + "\thw/hwcomposer.waydroid.so") for k, x in r["process"].items() if k not in COMMANDS | {"idle", "fake_gpu", "stand_in"}} for r in good]
    names = {k: statistics.median(t.get(k, 0) / r["work"] for t, r in zip(tables, good)) for t in tables for k in t}
    for k in sorted((k for k in names if names[k] > 0.01 * sum(names.values())), key=lambda k: -names[k])[:most]:
        out[k] = [t.get(k, 0) / r["work"] for t, r in zip(tables, good)]
    return out


def report(runs, rows=25, only=None):
    """Medians of the runs, and the tables of the middle one"""
    good = [r for r in runs if not r["faults"]]
    if not good:
        return print("NO GOOD RUN")
    each = lambda f: [f(r) / r["work"] for r in good]
    unit = good[0]["unit"].removesuffix("s")
    text = lambda name, v, digits=2: f"{name} {statistics.median(v):.{digits}f} ({min(v):.{digits}f} to {max(v):.{digits}f}, {100 * (max(v) - min(v)) / max(statistics.median(v), 1e-9):.1f}%)"
    busy = lambda r, i: parts(r)["Android"][i]
    print(f"\n{len(good)} good runs, median per {unit} (range):  " + ",  ".join([text("ms", each(lambda r: busy(r, 0))), text("M instructions", each(lambda r: busy(r, 2))), text("k lines from memory", each(lambda r: busy(r, 4)), 1)])
          + (",  " + text("the machine's clock ms", [r["time"] for r in good], 0) if good[0]["time"] else ""))
    print("Not in it, ms: " + ",  ".join(text(n, each(lambda r: parts(r)[n][0])) for n in ("test", "emulator", "idle")))
    print(f"\n{'ms per ' + unit + ', median (range) of the runs':50}")
    for name, v in spread(good, only).items():
        print(f"{name:50.50} {statistics.median(v):8.2f} ({min(v):.2f} to {max(v):.2f})")
    r = sorted(good, key=lambda r: busy(r, 0) / r["work"])[len(good) // 2]
    per, total = r["work"], r["total"][0] if only is None else r["process"].get(only, [1])[0]
    print(f"\nTables: one run, everything in it, per {unit}" + (f", and shares of {only}" if only else ""))
    if only is None:
        show("process", r["process"], total, per, rows)
    show("thread", {k: x for k, x in r["thread"].items() if only in (None, k.split("\t")[0])}, total, per, rows)
    show(f"library{' of ' + only if only else ''}", merged(r["library"], only), total, per, rows)
    if only and r.get("both"):
        show(f"thread and library of {only}", merged(r["both"], only), total, per, rows)
    f = merged(r["function"], only)
    keys = list(f)
    clean = symbols.readable([k.partition("\t")[2] for k in keys])
    named = collections.defaultdict(lambda: np.zeros(len(COLUMNS)))
    for k, n in zip(keys, clean):
        named[f"{n}  [{k.partition(chr(9))[0]}]"] += f[k]
    show(f"function{' of ' + only if only else ''}", named, total, per, rows * 2, True)


def load(name):
    """Saved runs. Those from before the waits of floating point were counted get the missing columns"""
    runs = json.load(open(name if os.path.exists(name) else f"{SAVED}/{name}.json"))
    for r in runs:
        for x in [r["total"], *(x for key in ("process", "thread", "library", "function", "both") for x in r.get(key, {}).values())]:
            x += [0] * (len(COLUMNS) - len(x))
    return runs


def model(runs):
    """By which version of cost.c the runs were priced. 1: no waits of floating point, and a vmov between two registers of the processor and a double counted as up to 32 words"""
    return max(r["price"].get("model", 2 if r["total"][COLUMNS.index("waits")] else 1) for r in runs)


def without_waits(runs):
    for r in runs:
        for x in [r["total"], *(x for key in ("process", "thread", "library", "function", "both") for x in r.get(key, {}).values())]:
            x[0] -= x[COLUMNS.index("waits")]


def compare(a, b, rows=25, only=None):
    """What b has more or less than a"""
    def middle(runs):
        good = [r for r in runs if not r["faults"]]
        return sorted(good, key=lambda r: r["total"][0] / r["work"])[len(good) // 2], good
    if model(a) != model(b) and 3 in (model(a), model(b)):
        print(f"ERROR: priced by model {model(a)} and model {model(b)}. Only instructions, lines and calls can be compared, not ms: measure the older side again with the same cost.so")
    elif model(a) != model(b):
        print("WARNING: the two sides were priced differently. The waits of floating point are taken out of the newer one, but the older one also charged too much for vmov between a double and two registers,\n"
              "         and that cannot be taken out: code with doubles looks faster in the newer one than it became. Measure the older side again with the same cost.so before you decide by this")
        without_waits(a if model(a) == 2 else b)
    (x, gx), (y, gy) = middle(a), middle(b)
    for which, runs in ("before", a), ("after", b):
        if runs[0].get("error", "?"):
            print(f"{which}: {runs[0].get('error', 'ERROR: from a version of cost.py that did not check how much the loop devices read ahead')}")
    sx, sy = spread(gx, only, 12), spread(gy, only, 12)
    lines = [(k, sx[k], sy[k]) for k in sx if k in sy] + [(n, *([parts(r)["Android"][i] / r["work"] for r in g] for g in (gx, gy))) for n, i in (("Android, M instructions", 2), ("Android, k lines from memory", 4))]
    print(f"{'ms, median (range) of ' + str(len(gx)) + ' and ' + str(len(gy)) + ' runs':46}    before                         after")
    for name, vx, vy in lines:
        mx, my = statistics.median(vx), statistics.median(vy)
        apart = max(vx) < min(vy) or max(vy) < min(vx)
        print(f"{name:46.46} {mx:9.2f} ({min(vx):.2f} to {max(vx):.2f})  ->  {my:9.2f} ({min(vy):.2f} to {max(vy):.2f})   {100 * (my - mx) / max(mx, 1e-9):+.1f}%{'' if apart else '   the runs overlap: no difference shown'}")
    for title, key in ("process", "process"), ("library", "library"), ("function", "function"):
        tx, ty = ((merged(t[key], only) if key != "process" else t[key]) for t in (x, y))
        d = {k: (np.array(ty.get(k, [0] * len(COLUMNS))) / y["work"] - np.array(tx.get(k, [0] * len(COLUMNS))) / x["work"], np.array(tx.get(k, [0] * len(COLUMNS))) / x["work"]) for k in {*tx, *ty}}
        print(f"\n{title:60}  before ms  more ms  more M instr  more k far  more calls")
        keys = sorted(d, key=lambda k: -abs(d[k][0][0]))[:rows]
        for k, n in zip(keys, symbols.readable([k.replace("\t", "  ") for k in keys])):
            print(f"{n:60.60} {d[k][1][0]:10.2f} {d[k][0][0]:+8.2f} {d[k][0][2]:+13.3f} {d[k][0][4]:+11.2f} {d[k][0][9]:+11.1f}")


def read_ahead(m):
    """An error if the loop devices do not read 128 KB ahead, as from a memory card. Too much of it costs LZ4, erofs and reclaim that the camera does not have"""
    found = sorted(set(re.findall(r"^(\d+)\s*$", m.root("cat /sys/block/loop*/queue/read_ahead_kb"), re.M)))
    if found == ["128"]:
        return ""
    error = f"ERROR: the loop devices read {' and '.join(found) or 'an unknown number of'} KB ahead, not 128. What this says about files, LZ4, erofs and reclaim is wrong for the camera: take commit 31f79cc and start the machine again"
    print(error, flush=True)
    return error


def run(m, name, w, times, label="", rows=25, only=None):
    os.makedirs(FILES, exist_ok=True)
    runs, tables = [], {}
    m.pause()
    if "here" not in m.root("echo here", 4):
        sys.exit(f"the machine {m.name} does not answer")
    wrong = read_ahead(m)
    w.once(m)
    for i in range(times):
        w.ready(m)
        start = time.time()
        m.count()
        try:
            r = w.go(m)
        finally:
            m.pause()
        took = time.time() - start
        if m.stood:
            r["notes"].append(f"the machine was paused for {m.stood:.0f} s meanwhile, with its clock")
        r |= analyse(m, CONTROL + ".result", tables)
        r["error"] = wrong
        lost = r["thread"].get("idle\t(not known)", [0])[0] / max(r["total"][0], 1e-9)
        if lost > 0.1:
            r["faults"].append(f"the plugin did not know whose work {100 * lost:.0f}% of this was")
        runs.append(r)
        own = parts(r)["Android"]
        print(f"{name} {i + 1}: {r['work']:.4g} {r['unit']}, " + (f"{r['time']} ms by the machine's clock, " if r["time"] else "") + f"{own[0]:.0f} ms of Android's work, {own[2]:.0f} M instructions, {own[4]:.0f} k lines from memory | {', '.join(r['notes'])} ({took:.0f} s)"
              + "".join(f"\n   FAULT {f}" for f in r["faults"]), flush=True)
    path = f"{SAVED}/{name}{'-' + label if label else ''}.json"
    json.dump(runs, open(path, "w"))
    report(runs, rows, only)
    if wrong:
        print("\n" + wrong)
    print(f"\nsaved as {os.path.relpath(path, ROOT)}")
    return not all(r["faults"] for r in runs)


def boot(name, label, rows, only, disk):
    """Starts a machine that counts from its first instruction on, waits for the home screen, and leaves it running. emu.sh is not in the repository: it starts android_card.sh try, and not more machines than this computer can bear."""
    os.makedirs(FILES, exist_ok=True)
    switch = next(l.split()[0] for l in open(f"{ROOT}/build/k-virt/System.map") if l.endswith(" T __switch_to\n"))
    env = os.environ | dict(COUNTER="1", COST_START="0x" + switch, LD_PRELOAD=f"{ROOT}/build/instructions.so", LIFE=os.environ.get("LIFE", "2400")) | (dict(DISK=os.path.abspath(disk)) if disk else {})
    for f in glob.glob(f"{android_shell.ROOT}/{name}.sh") + [CONTROL + ".ctl"]:
        if os.path.exists(f):
            os.remove(f)
    start = subprocess.Popen(["bash", f"{ROOT}/build/emu.sh", "start"], env=env, stdout=subprocess.DEVNULL)
    m = Machine(name)
    m.switch = "0x" + switch
    while not (os.path.exists(CONTROL + ".ctl") and os.path.exists(f"{android_shell.ROOT}/{name}.sh")):
        if start.poll() is not None:
            sys.exit("no machine")
        time.sleep(1)
    start.kill()  # it would ask the machine again and again whether it is ready, and that costs, too
    print(time.strftime("%T"), "the machine starts", flush=True)
    m.counting, begin = True, time.time()
    # logcat sleeps until the line comes
    enter = f"nsenter -t {android_shell.INIT} -r -m -p -i -u /system/bin/sh -c"
    # On a new data disk SystemUI crashes until an operation of an app is recorded (emu.sh does the same)
    m.root(f"""(until {enter} 'PATH=/system/bin; pidof system_server && cmd appops set com.android.shell CAMERA allow'; do sleep 5; done > /dev/null 2>&1 < /dev/null &)""", 4)
    text = m.root(f"""until {enter} 'PATH=/system/bin logcat -b events -v monotonic -m 1 -e "wm_activity_launch_time.*{workloads.APP}/.HomeActivity"' 2> /dev/null | grep launch_time; do sleep 5; done""", 120)
    m.pause()
    r = workloads.result(1, "start", faults=[] if "launch_time" in text else ["no home screen"])
    events = m.inside("logcat -d -b events -v monotonic | grep -E 'boot_progress|sf_stop_bootanim|wm_boot_animation_done|wm_activity_launch_time'")
    marks = [(float(a), b) for a, b in re.findall(r"([0-9]+\.[0-9]+) +\d+ +\d+ I (.*)", events)]
    for at, what in marks:
        print(f"{at:8.1f} s  {what[:90]}")
    r["time"], r["marks"] = int(1000 * next((a for a, b in marks if "HomeActivity" in b), 0)), marks
    r |= analyse(m, CONTROL + ".result", {})
    r["error"] = read_ahead(m)
    print(f"boot: {r['total'][0] - r['process']['idle'][0]:.0f} ms of processor, {r['total'][2]:.0f} M instructions ({time.time() - begin:.0f} s)" + "".join(f"\n   FAULT {f}" for f in r["faults"]))
    json.dump([r], open(f"{SAVED}/boot{'-' + label if label else ''}.json", "w"))
    report([r], rows, only)
    return bool(r["faults"])


class Command(workloads.Workload):
    def __init__(self, command, root):
        self.command, self.root = command, root

    def go(self, m):
        out = (m.root if self.root else m.user)(f"{self.command}; echo end $?", 300)
        return workloads.result(1, "run", None, [out[-200:].replace("\n", " / ")], ["the command failed" if not out.endswith("end 0") else ""])


if __name__ == "__main__":
    options = dict(a[2:].partition("=")[::2] for a in sys.argv[1:] if a.startswith("--"))
    words = [a for a in sys.argv[1:] if not a.startswith("--")]
    if not words:
        sys.exit(__doc__)
    rows, only = int(options.get("rows", 25)), options.get("only")
    if words[0] == "show":
        sets = [load(p) for p in words[1:]]
        sys.exit(compare(*sets, rows, only) if len(sets) == 2 else report(sets[0], rows, only))
    m = Machine(options.get("name", "app"))
    m.price = options.get("price", "").replace(",", " ")
    if words[0] == "boot":
        sys.exit(boot(m.name, options.get("label", ""), rows, only, options.get("disk")))
    if words[0] == "shell":
        good = run(m, "shell", Command(words[1], "root" in options), int((words[2:] or [5])[0]), options.get("label", ""), rows, only)
    elif words[0] in workloads.ALL:
        good = run(m, words[0], workloads.ALL[words[0]], int((words[1:] or [5])[0]), options.get("label", ""), rows, only)
    else:
        sys.exit(__doc__)
    sys.exit(not good)
