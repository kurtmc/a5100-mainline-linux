#!/usr/bin/env python3
"""The workloads of workloads.py on the real camera, where the time is true. Android must run already (tools/android_camera.py start).

camera.py WORKLOAD.. [--runs=5]   for each: that many runs with their times and the processor time of all programs, then one more with simpleperf for the shares per process, library and function. About a minute each. --rows=N, --no-profile
camera.py boot                    how long each part of the last start took, from card.sh on (read only: it starts nothing)
camera.py memory                  is the memory slower while Settings scrolls? speed.c five times in peace, five times during slow swipes, five times in peace. 40 s, writes nothing
camera.py loops                   what single instructions cost, and waiting for each other: tools/cost_loops.c three times, 10 s, writes nothing. For the prices in cost.c
camera.py counters                what the processor's own counters say about the RenderThread of Settings while the list is pulled slowly: misses of the first caches and of the TLB per picture, 3 rounds, 3 minutes. Needs the pmu node in the device tree. Writes only two small files into /data/local/tmp
camera.py show FILE [FILE]        a saved result again, or two side by side
--label=WORD names the file, build/cost/camera-WORKLOAD-WORD.json. For a change that can be switched off: measure, switch, measure with another label, and once more the first one.
--emulated=NAME                   in a machine of android_card.sh try, to test this program. Those times say nothing about the camera."""
import json, os, re, statistics, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.dirname(HERE)]
import workloads

ROOT = os.getcwd() if os.path.exists("tools/android_card.sh") else os.path.dirname(os.path.dirname(HERE))  # the workspace that it is started in
SAVED = f"{ROOT}/build/cost"
SNAP = r"""cat /proc/uptime; grep '^cpu ' /proc/stat; grep -E '^(pgmajfault|pswpin|pswpout) ' /proc/vmstat; awk '$3 ~ /^(mmcblk[0-9]|vda)$/ {print "disk", $6}' /proc/diskstats; cat /proc/[0-9]*/stat 2> /dev/null"""


class Meter:
    """What the kernel counted between count() and pause()"""
    profile = None

    def snap(self):
        text, now = self.root(SNAP), dict(processes={}, read=0)
        lines = text.split("\n")
        now["up"] = float(lines[0].split()[0])
        for l in lines[1:]:
            if m := re.match(r"(\d+) \((.*)\) \S+ (.*)", l):
                f = m[3].split()
                now["processes"][m[1]] = m[2], int(f[10]) + int(f[11])
            elif l.startswith("cpu "):
                f = list(map(int, l.split()[1:]))
                now["busy"], now["waits"] = sum(f[:3]) + sum(f[5:7]), f[4]
            elif l.startswith("disk "):
                now["read"] += int(l.split()[1]) / 2048
            elif l[:2] in ("pg", "ps"):
                now[l.split()[0]] = int(l.split()[1])
        return now

    def count(self):
        self.after = None
        if self.profile:
            self.root(f"""(nsenter -t {self.init} -r -m -p -i -u /system/bin/sh -c 'cd /data/local/tmp; rm -f cost.data cost.txt; simpleperf record -a -e cpu-clock -f 1000 --duration {self.profile} -o cost.data > cost.txt 2>&1; echo done >> cost.txt' > /dev/null 2>&1 < /dev/null &); sleep 1.5""")
        self.before = self.snap()

    def pause(self):
        if getattr(self, "before", None) and not self.after:
            self.after = self.snap()
            if self.profile:
                self.root(f"""nsenter -t {self.init} -r -m -p -i -u /system/bin/sh -c 'pkill -INT simpleperf'""")

    def used(self):
        a, b = self.before, self.after
        each = {}
        for p, (name, ticks) in b["processes"].items():
            each[name] = each.get(name, 0) + 10 * (ticks - a["processes"].get(p, (0, 0))[1])
        return dict(wall=1000 * (b["up"] - a["up"]), busy=10 * (b["busy"] - a["busy"]), read=b["read"] - a["read"], faults=b["pgmajfault"] - a["pgmajfault"], swapped=b["pswpin"] - a["pswpin"], processes={k: v for k, v in each.items() if v > 0})


class Camera(Meter):
    def __init__(self):
        import android_camera
        self.session = android_camera.Session()
        self.init = android_camera.INIT
        self.session.program("press")

    def root(self, command, seconds=30):
        return self.session.run(command, seconds)

    def inside(self, command, seconds=30):
        return self.session.inside(command, seconds)

    def user(self, command, seconds=30):
        return self.session.inside(command, seconds, 2000)

    def press(self, steps, seconds=20):
        return self.root(f"/tmp/press {steps}", seconds)

    def program(self, name):
        near = f"{os.path.dirname(HERE)}/{name}"  # beside a released copy of these tools
        if os.path.exists(near):
            self.session.cam.push(open(near, "rb").read(), f"/tmp/{name}")
            self.session.run(f"chmod 755 /tmp/{name}")
        else:
            self.session.program(name)
        return f"/tmp/{name}"


def emulated(name):
    import cost, android_shell

    class Emulated(Meter, cost.Machine):
        init = android_shell.INIT

        def program(self, name):
            self.push(f"{ROOT}/build/{name}", f"/run/{name}")
            return f"/run/{name}"
    return Emulated(name)


def shares(m, work, rows):
    """The report of simpleperf: percent of the samples in which a processor did something"""
    for _ in range(60):
        if "done" in m.inside("tail -n 1 /data/local/tmp/cost.txt"):
            break
        time.sleep(1)
    else:
        return {}
    found = {}
    for title, keys, only in ("process", "comm", ""), ("library", "dso", ""), ("function", "dso,symbol", ""):
        text = m.inside(f"cd /data/local/tmp; simpleperf report -i cost.data --sort {keys} --percent-limit 0.3 2>/dev/null | grep -E '^ *[0-9.]+%' | head -{rows * 3}", 120)
        found[title] = [(float(l.split("%")[0]), re.sub(r"\s\s+", "  ", l.split("%", 1)[1].strip())) for l in text.split("\n") if re.match(r" *[0-9.]+%", l)]
    m.inside("rm -f /data/local/tmp/cost.data")
    # what waits in the idle loop is no work
    idle = sum(p for p, n in found["process"] if n in ("swapper", "unknown")) if any(n == "swapper" for _, n in found["process"]) else 0
    found["idle"] = idle
    return found


def table(result, rows):
    good = [r for r in result["runs"] if not r["faults"]]
    if not good:
        return print("NO GOOD RUN")
    unit = good[0]["unit"].removesuffix("s")
    def line(name, values, word=""):
        v = sorted(values)
        print(f"   {name:42} {statistics.median(v):9.1f}   ({v[0]:.1f} to {v[-1]:.1f}) {word}")
    print(f"{result['name']}: {len(good)} good runs of {len(result['runs'])}, medians")
    if good[0]["time"]:
        line("ms, as Android measured it", [r["time"] for r in good])
    line(f"ms of all four processors per {unit}", [r["busy"] / r["work"] for r in good])
    line("ms from begin to end", [r["wall"] for r in good])
    line("MB read from the card", [r["read"] for r in good])
    line("pages back from zram", [r["swapped"] for r in good])
    names = {n for r in good for n in r["processes"]}
    each = sorted(((statistics.median(r["processes"].get(n, 0) / r["work"] for r in good), n) for n in names), reverse=True)
    print(f"   ms of processor per {unit}, by process: " + ", ".join(f"{n} {v:.0f}" for v, n in each[:12] if v >= 1))
    for title in "process", "library", "function":
        if result.get("shares", {}).get(title):
            print(f"\n   {title}, % of the samples" + (" (idle: swapper)" if title == "process" else ""))
            print("\n".join(f"   {p:6.2f}%  {n[:110]}" for p, n in result["shares"][title][:rows if title != "function" else 2 * rows]))


def run(m, name, times, rows, label, profile):
    w, runs = workloads.ALL[name], []
    w.once(m)
    for i in range(times + profile):
        m.profile = 60 if i == times else None
        w.ready(m)
        m.count()
        r = w.go(m)
        m.pause()
        r |= m.used()
        if m.profile:
            found = shares(m, r["work"], rows)
        else:
            runs.append(r)
        print(f"{name} {i + 1 if i < times else 'with simpleperf'}: {r['work']:.4g} {r['unit']}, " + (f"{r['time']} ms, " if r["time"] else "") + f"{r['busy']} ms of processor, {r['read']:.1f} MB read | {', '.join(r['notes'])}" + "".join(f"\n   FAULT {f}" for f in r["faults"]), flush=True)
    result = dict(name=name, runs=runs, shares=found if profile else {}, when=time.strftime("%F %T"), kernel=m.root("uname -v; cat /proc/cmdline"), ahead=sorted(set(m.root("cat /sys/block/loop*/queue/read_ahead_kb").split())))
    os.makedirs(SAVED, exist_ok=True)
    print(f"the loop devices read {' and '.join(result['ahead'])} KB ahead (the emulated machine is set to 128)")
    path = f"{SAVED}/camera-{name}{'-' + label if label else ''}.json"
    json.dump(result, open(path, "w"))
    table(result, rows)
    print(f"saved as {os.path.relpath(path, ROOT)}\n", flush=True)
    return any(not r["faults"] for r in runs)


def boot(m):
    """The parts of the last start"""
    begin = re.findall(r"BOOT ([0-9.]+) (.*)", m.root("grep -ah BOOT /tmp/android.log /run/*.log 2>/dev/null"))
    events = m.inside("logcat -d -b events -v monotonic | grep -E 'boot_progress|sf_stop_bootanim|wm_boot_animation_done|am_proc_start.*(systemui|local.a5100)'")
    last = None
    marks = [(float(t), what) for t, what in begin] + [(float(m[1]), m[2][:70]) for m in re.finditer(r"([0-9]+\.[0-9]+) +\d+ +\d+ I (.*)", events)]
    for at, what in sorted(marks):
        print(f"{at:8.1f} s  {'+%.1f' % (at - last) if last is not None else '':>7}  {what}")
        last = at


def memory(m):
    """The prices of cost.c for lines from the second cache and from memory come from speed.c on a camera with nothing else to do. Do they hold while all four processors, the graphics chip and the screen want the memory?"""
    s = workloads.SETTINGS
    speed = m.program("speed")
    five = f"for i in 1 2 3 4 5; do {speed}; done"
    m.user(f"input keyevent KEYCODE_WAKEUP; am start -W -n {s}/.Settings > /dev/null; sleep 4; dumpsys gfxinfo {s} reset > /dev/null", 60)
    swipes = "for i in 1 2 3 4 5 6 7 8; do cmd input swipe 320 270 320 90 900; cmd input swipe 320 90 320 270 900; done"
    before = m.root(five, 60)
    during = m.root(f"""nsenter -t {m.init} -r -m -p -i -u /system/bin/sh -c '{swipes}' > /dev/null 2>&1 < /dev/null & p=$!; sleep 2; {five}; kill -0 $p && echo STILL SWIPING; wait $p""", 120)
    drawn = re.findall(r"Total frames rendered: (\d+)", m.user(f"dumpsys gfxinfo {s}"))
    m.root("sleep 3")
    texts = {"in peace": before, "while it scrolls": during, "in peace again": m.root(five, 60)}
    found = {k: [(n, int(v)) for n, v in re.findall(r"^(.*\D) (\d+)\s*$", t, re.M)] for k, t in texts.items()}
    print(f"us, median (range) of 5. Settings drew {drawn[0] if drawn else 'NO'} pictures in the meantime")
    print(f"{'':28}" + "".join(f"{k:>28}" for k in found))
    for n in dict(found["in peace"]):
        v = [sorted(x for name, x in f if name == n) for f in found.values()]
        print(f"{n:28}" + "".join(f"{f'{statistics.median(x):.0f} ({x[0]} to {x[-1]})' if x else '-':>28}" for x in v))
    if "STILL SWIPING" not in during or not drawn or int(drawn[0]) < 100:
        print("FAULT: it did not scroll all the time, the middle column says nothing")
        return False
    return True


def loops(m):
    """The prices of single instructions, by the processor itself. Beside each what cost.c (model 2) charges today, worked out by hand"""
    today = dict(zip(("two additions", "two additions, one needs the other", "addition, shifted in the next", "multiplication, addition", "multiplication, addition that needs it", "load, addition", "load, addition that needs it", "load, store of the same",
                      "load that needs the last", "addition, load from there", "load of 2 (ldrd)", "load of 4 (ldm)", "push and pop of 4", "store", "compare, branch not taken", "compare, addition, branch not taken", "compare, branch taken", "compare, addition, branch taken",
                      "branch", "call and return", "call through a register and return", "barrier (dmb ish)", "store, barrier", "load, barrier", "add to a counter (ldrex, add, strex, cmp, branch)", "the same between two barriers", "reading the thread's register",
                      "float: addition", "float: addition that needs the last", "float: multiplication that needs the last", "float: multiply and add to the last", "float: division that needs the last", "float: compare, flags, branch not taken", "float: from r1, addition that needs it",
                      "float: load, addition that needs it", "float: addition, back to r1, addition", "double: multiplication that needs the last"),
                     (4, 4, 4, 4, 4, 4, 4, 4, 2, 4, 4, 8, 16, 2, 4, 6, 4, 6, 2, 4, 4, 2, 4, 4, 10, 14, 2, 2, 8, 8, 16, 28, 12, 10, 6, 12, 14)))
    program, found = m.program("cost_loops"), {}
    for _ in range(3):
        for l in m.root(program, 60).split("\n"):
            if x := re.match(r"(.*\S)\s+([0-9.]+)\s*$", l):
                found.setdefault(re.sub(r"\s+", " ", x[1]), []).append(float(x[2]))
    lines = [f"{'ns':54}{'least':>8}{'most':>8}{'model 2':>9}"] + [f"{n:54}{min(v):8.2f}{max(v):8.2f}{today.get(n, ''):>9}" for n, v in found.items()]
    os.makedirs(SAVED, exist_ok=True)
    open(f"{SAVED}/camera-loops.txt", "w").write("\n".join(lines) + "\n")
    print("\n".join(lines) + f"\nsaved as {os.path.relpath(SAVED, ROOT)}/camera-loops.txt")
    return len(found) >= 40


# The A5 has a counter for cycles and two for anything else, so three rounds of the same swipes. The driver makes these the events 0x01, 0x08, 0x03, 0x02, 0x05 and 0x10
PAIRS = ("L1-icache-load-misses", "instructions"), ("L1-dcache-load-misses", "iTLB-load-misses"), ("dTLB-load-misses", "branch-misses")


def counters(m, times):
    """Are the misses that cost.c works out the ones that the processor has? The control is cost_loops: what it misses can be worked out by hand"""
    here = "/data/local/tmp"
    def read(text):
        found = {n: int(v.replace(",", "")) for v, n in re.findall(r"^\s*([\d,]+)\s+([\w-]+)", text, re.M)}
        shared = [p for p in re.findall(r"\((\d+)%\)", text) if p != "100"]
        return found, f"counted only {shared[0]}% of the time" if shared else ""
    if "pmu" not in m.root("ls /sys/bus/event_source/devices; ls /sys/bus/event_source/devices | grep -q armv7 && echo pmu"):
        print("the kernel knows no counters: is the pmu node in the device tree, and what does dmesg | grep -i pmu say?")
        return False
    loops, all_in = m.program("cost_loops"), {}
    m.root(f"cp {loops} /proc/{m.init}/root{here}/cost_loops; chmod 755 /proc/{m.init}/root{here}/cost_loops")
    print("control, cost_loops as a whole, in thousands:")
    for pair in PAIRS:
        text = m.inside(f"cd {here}; simpleperf stat --group cpu-cycles,{','.join(pair)} -o stat.txt ./cost_loops > /dev/null 2> stat.err; cat stat.txt stat.err", 60)
        found, wrong = read(text)
        if len(found) < 3:
            print(f"   {' and '.join(pair)}: not counted. simpleperf said: {text.strip()[-300:]}")
        print("".join(f"   {n:24} {v / 1e3:12.1f}  {wrong}\n" for n, v in found.items() if n in pair or pair == PAIRS[0]), end="")
    w = workloads.ALL["drag"]
    w.once(m)
    for i in range(times):
        for pair in PAIRS:
            w.ready(m)
            m.root(f"""(nsenter -t {m.init} -r -m -p -i -u /system/bin/sh -c 'cd {here}; for t in /proc/$(pidof {workloads.SETTINGS})/task/*; do [ "$(cat $t/comm)" = RenderThread ] && x=${{t##*/}}; done; simpleperf stat --group cpu-cycles,{','.join(pair)} -t $x --duration 120 -o stat.txt > stat.err 2>&1; echo done >> stat.err' > /dev/null 2>&1 < /dev/null &); sleep 1.5""")
            r = w.go(m)
            m.inside("pkill -INT simpleperf; sleep 1")
            found, wrong = read(m.inside(f"cat {here}/stat.txt {here}/stat.err"))
            print(f"round {i + 1}, {' and '.join(pair)}: {r['work']:.0f} pictures {'; '.join([*r['faults'], wrong]).strip('; ')}", flush=True)
            if len(found) < 3 or r["faults"] or wrong:
                continue
            for n, v in found.items():
                all_in.setdefault(n, []).append(v / r["work"] / 1e3)
    m.inside(f"rm -f {here}/stat.txt {here}/stat.err {here}/cost_loops")
    done = statistics.median(all_in.get("instructions", [0]))
    lines = [f"{n:24} {statistics.median(v):10.2f}   ({min(v):.2f} to {max(v):.2f}, {len(v)} times)" + (f"   {1000 * statistics.median(v) / done:8.1f} per 1000 instructions" if done else "") for n, v in all_in.items()]
    print("RenderThread of Settings, thousands per picture, median and range:\n" + "\n".join(lines))
    os.makedirs(SAVED, exist_ok=True)
    open(f"{SAVED}/camera-counters.txt", "w").write("\n".join(lines) + "\n")
    return bool(lines)


def beside(a, b):
    """Two results"""
    for title, of in ("ms, as Android measured it", lambda r: r["time"] or 0), ("ms of processor for each", lambda r: r["busy"] / r["work"]), ("ms from begin to end", lambda r: r["wall"]), ("MB read", lambda r: r["read"]):
        x, y = (sorted(of(r) for r in k["runs"] if not r["faults"]) for k in (a, b))
        mx, my = statistics.median(x), statistics.median(y)
        print(f"{title:30} {mx:9.1f} ({x[0]:.1f} to {x[-1]:.1f})  ->  {my:9.1f} ({y[0]:.1f} to {y[-1]:.1f})  {100 * (my - mx) / mx if mx else 0:+.1f}%{'' if x[-1] < y[0] or y[-1] < x[0] else '   the runs overlap: no difference shown'}")
    for title in "library", "function":
        x, y = ({n: p for p, n in k.get("shares", {}).get(title, [])} for k in (a, b))
        print(f"\n{title}, % of the samples")
        for n in sorted({*x, *y}, key=lambda n: -abs(x.get(n, 0) - y.get(n, 0)))[:15]:
            print(f"   {x.get(n, 0):6.2f} -> {y.get(n, 0):6.2f}  {n[:100]}")


if __name__ == "__main__":
    options = dict(a[2:].partition("=")[::2] for a in sys.argv[1:] if a.startswith("--"))
    words = [a for a in sys.argv[1:] if not a.startswith("--")]
    rows = int(options.get("rows", 15))
    if words[:1] == ["show"]:
        sets = [json.load(open(p if os.path.exists(p) else f"{SAVED}/{p}.json")) for p in words[1:]]
        sys.exit(beside(*sets) if len(sets) == 2 else table(sets[0], rows))
    if not words or any(w not in (*workloads.ALL, "boot", "memory", "loops", "counters") for w in words):
        sys.exit(__doc__ + "\nThe workloads: " + ", ".join(f"{k} ({type(w).__doc__.splitlines()[0]})" for k, w in workloads.ALL.items()))
    m = emulated(options["emulated"]) if "emulated" in options else Camera()
    good = [boot(m) is None if w == "boot" else memory(m) if w == "memory" else loops(m) if w == "loops" else counters(m, int(options.get("runs", 3))) if w == "counters" else run(m, w, int(options.get("runs", 5)), rows, options.get("label", ""), "no-profile" not in options) for w in words]
    sys.exit(not all(good))
