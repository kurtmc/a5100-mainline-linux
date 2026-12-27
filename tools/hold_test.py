"""On Sony's system: watch the picture reader, freeze all software for 0.35 s (build/hold/a5100_hold.ko), watch again. Nothing is written to registers or flash."""
import io, sys, time
sys.path.insert(0, 'tools')
import senser
def say(*a): print(time.strftime('%T'), *a, flush=True)
with senser.importDriver('libusb') as driver:
    cam, auth = senser.to_senser(driver)
    def watch(n):
        out = []
        for _ in range(n):
            v = []
            for a in (0xf344139c, 0xf3441384, 0xf3440114, 0xf344011c, 0xf3440050, 0xf3440044): b = io.BytesIO(); cam.readMemory(a, 4, b); v.append('%x' % int.from_bytes(b.getvalue(), 'little'))
            out.append(' '.join(v))
        say('139c 1384 114 11c 050 044:', ' | '.join(out))
    try:
        watch(10); time.sleep(2)
        if 'hold' in sys.argv:
            cam.writeFile('/android/mnt/wv_cache/hold.ko', open('build/hold/a5100_hold.ko', 'rb').read()); say('freeze')
            say(senser.run_cmd(cam, 'insmod /android/mnt/wv_cache/hold.ko; dmesg | grep a5100-hold; rm /android/mnt/wv_cache/hold.ko', 4).decode(errors='replace')[-300:]); time.sleep(3); watch(5)
    finally:
        try: auth.stop()
        except Exception: pass
