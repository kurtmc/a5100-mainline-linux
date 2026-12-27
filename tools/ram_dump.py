"""Copy Sony's running memory (0x80000000-0x90000000, read only) and its display settings to build/ram, while its picture is visible."""
import io, json, sys, time
sys.path.insert(0, 'tools')
import av_screen, senser
want = sorted({r[1] for r in av_screen.table(0x92ec0000, False) if 0xf3440000 <= r[1] < 0xf3447000} | {0xf2a11004, 0xf3402098})
with senser.importDriver('libusb') as driver:
    cam, auth = senser.to_senser(driver)
    try:
        t = time.time(); f = open('build/ram/sony.bin', 'wb')
        for i in range(16):
            if time.time() - t > 45: print('stopped early'); break
            cam.readMemory(0x80000000 + (i << 24), 1 << 24, f); f.flush(); print('%x done %.1f s' % (0x80000000 + (i << 24), time.time() - t), flush=True)
        snap = {}
        for a in want: b = io.BytesIO(); cam.readMemory(a, 4, b); snap['%08x' % a] = int.from_bytes(b.getvalue(), 'little')
        json.dump(snap, open('build/ram/regs.json', 'w'))
    finally:
        try: auth.stop()
        except Exception: pass
