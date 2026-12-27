"""Read Sony's display settings over service mode while its picture is visible, and keep reading for SECONDS (default 30). No kernel is loaded.
Only addresses that were already read safely on this camera (the list in av_screen.table). Snapshots: build/hunt/sony/*.json"""
import io, json, os, sys, time
sys.path.insert(0, 'tools')
import av_screen, senser
want = sorted({r[1] for r in av_screen.table(0x92ec0000, False) if 0xf3440000 <= r[1] < 0xf3447000} | {0xf2a11004, 0xf3402098, 0xf2a00020, 0xf2a10020})
runs = []
for a in want:
    if runs and a == runs[-1][0] + runs[-1][1]: runs[-1][1] += 4
    else: runs.append([a, 4])
os.makedirs('build/hunt/sony', exist_ok=True); end = float(sys.argv[1]) if len(sys.argv) > 1 else 30
with senser.importDriver('libusb') as driver:
    cam, auth = senser.to_senser(driver); t0 = time.time(); last = None
    print('service mode at', time.strftime('%T'), len(want), 'registers in', len(runs), 'runs', flush=True)
    try:
        while time.time() - t0 < end:
            t = time.time(); snap = {}
            for a, n in runs:
                b = io.BytesIO(); cam.readMemory(a, n, b); b = b.getvalue()
                for i in range(0, n, 4): snap['%08x' % (a + i)] = int.from_bytes(b[i:i + 4], 'little')
            json.dump(snap, open('build/hunt/sony/%s.json' % time.strftime('%H%M%S', time.localtime(t)), 'w'))
            d = {k: (last[k], v) for k, v in snap.items() if last and last[k] != v and k != 'f3402098'}
            print(time.strftime('%T', time.localtime(t)), 'took %.1f s' % (time.time() - t), 'changed', len(d), ' '.join('%s:%x>%x' % (k, *v) for k, v in list(d.items())[:12]), flush=True); last = snap; time.sleep(0.3)
    finally:
        try: auth.stop()
        except Exception: pass
