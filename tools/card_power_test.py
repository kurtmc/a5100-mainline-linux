#!/usr/bin/env python3
"""What does a power cut cost? Writes photos onto an exFAT card in an emulated machine, in the way the camera app and Android do, and kills the machine in the middle. No Android needed, a round takes about 15 s.

card_power_test.py [ROUNDS [KERNEL]]     KERNEL: folder of a kernel for the emulated machine, default build/k-virt
A photo gets a name that begins with ".pending", then its own name, then fsync. From there on it must be on the card, whatever happens. After the cut the test reads the card, then lets the machine go on with it
without a repair: it writes more photos and deletes the leftovers. All photos have to be good after that too. exfatfsck says what a computer would find."""
import hashlib, os, random, re, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import exfat_image

P = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SIZE = 5 << 20
WRITE = r"""i=%d; while [ $i -lt %d ]; do i=$((i+1)); n=$(printf DSC%%05d.JPG $i); f=/mnt/DCIM/101MSDCF
(echo $n; cat /data) > $f/.pending-1767000000-$n; mv $f/.pending-1767000000-$n $f/$n; fsync $f/$n && echo "SAFE $i" > /dev/ttyAMA0; done; echo DONE > /dev/ttyAMA0"""
MOUNT = "mkdir -p /mnt; mount -t exfat -o noatime,uid=1023,gid=1023 /dev/vda /mnt; mkdir -p /mnt/DCIM/101MSDCF"


class Machine:
    def __init__(self, disk, kernel, folder):
        t = P + "/vendor/hosttools/root"
        self.log = folder + "/log"
        open(self.log, "w").close()
        self.q = subprocess.Popen([f"{t}/usr/bin/qemu-system-arm", "-L", f"{t}/usr/share/qemu", "-M", "virt,highmem=off", "-cpu", "cortex-a15", "-smp", "2", "-m", "256", "-accel", "tcg,thread=multi", "-global", "virtio-mmio.force-legacy=false",
                                   "-display", "none", "-serial", f"file:{self.log}", "-no-reboot", "-kernel", f"{kernel}/arch/arm/boot/zImage", "-initrd", f"{P}/build/initramfs.cpio", "-drive", f"if=none,id=d,file={disk},format=raw",
                                   "-device", "virtio-blk-device,drive=d", "-device", "virtio-serial-device", "-chardev", "stdio,id=c", "-device", "virtconsole,chardev=c", "-append", "console=ttyAMA0 console=hvc0"],
                                  stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, env={**os.environ, "LD_LIBRARY_PATH": t + "/usr/lib"})
        self.wait("Run /init as init process", 60)
        time.sleep(1)

    def text(self):
        return open(self.log, errors="replace").read()

    def wait(self, what, seconds):
        stop = time.time() + seconds
        while not re.search(what, self.text()):
            if time.time() > stop or self.q.poll() is not None:
                self.q.kill()
                sys.exit(f"no {what!r}:\n" + self.text()[-1500:])
            time.sleep(0.05)

    def tell(self, command):
        self.q.stdin.write(command.encode() + b"\n")
        self.q.stdin.flush()

    def cut(self):
        self.q.kill()
        self.q.wait()


def photos(disk, data):
    """The photos on the card: number -> are the contents right, and the names of leftovers."""
    card, good, left = exfat_image.Card(disk), {}, []
    for f in card.list(card.find("DCIM/101MSDCF")):
        m = re.fullmatch(r"DSC(\d{5})\.JPG", f["name"])
        if m:
            good[int(m[1])] = card.content(f) == f["name"].encode() + b"\n" + data
        else:
            left.append(f["name"])
    return good, left


def main():
    rounds, kernel = int(sys.argv[1]) if len(sys.argv) > 1 else 10, sys.argv[2] if len(sys.argv) > 2 else P + "/build/k-virt"
    data, bad = os.urandom(SIZE), 0
    with tempfile.TemporaryDirectory(dir=P + "/build") as t:
        disk = t + "/card"
        for n in range(rounds):
            if os.path.exists(disk):
                os.remove(disk)
            subprocess.run([sys.executable, P + "/tools/exfat_image.py", disk, "new", "1G"], check=True)
            with open(t + "/data", "wb") as f:
                f.write(data)
            subprocess.run([sys.executable, P + "/tools/exfat_image.py", disk, "put", t + "/data", "A5100/data"], check=True)
            m = Machine(disk, kernel, t)
            m.tell(f"{MOUNT}; cp /mnt/A5100/data /data; {WRITE % (0, 90)}")
            m.wait("SAFE 3\n", 60)
            time.sleep(random.uniform(0, 1.5))
            m.cut()
            safe = [int(x) for x in re.findall(r"SAFE (\d+)\n", m.text())]
            good, left = photos(disk, data)
            lost = [i for i in safe if not good.get(i)]
            state = "marked" if exfat_image.Card(disk).flags & 2 else "NOT MARKED"
            check = subprocess.run(["exfatfsck", "-n", disk], capture_output=True, text=True)
            found = [l for l in (check.stdout + check.stderr).splitlines() if l.startswith(("ERROR", "WARN"))]
            first = f"{len(safe)} safe, lost {lost}, half written {[i for i, g in good.items() if not g]}, leftovers {len(left)}, {state}, a check finds {found[:3] + [len(found)] if found else 'nothing'}"
            # and on without a repair
            before = max(good, default=0)
            m = Machine(disk, kernel, t)
            m.tell(f"{MOUNT}; dmesg | grep exFAT > /dev/ttyAMA0; cp /mnt/A5100/data /data; {WRITE % (before, before + 4)}; rm -f /mnt/DCIM/101MSDCF/.pending*; {WRITE % (before + 4, before + 12)}; umount /mnt; echo OUT > /dev/ttyAMA0")
            m.wait("OUT\n", 90)
            m.cut()
            later, _ = photos(disk, data)
            broken = [i for i in [*safe, *range(before + 1, before + 13)] if not later.get(i)]
            warned = "not properly unmounted" in m.text()
            ok = not lost and not broken
            bad += not ok
            print("good" if ok else "BAD ", f"round {n + 1}: {first}. After going on: broken {broken}, the kernel {'warned' if warned else 'said nothing'}", flush=True)
    print(f"{rounds - bad} of {rounds} good")
    sys.exit(bad > 0)


if __name__ == "__main__":
    main()
