"""While Sony's picture is visible: run build/sample on the camera (reads only) and save the timing of the display's switches to build/hunt/sample*.txt"""
import sys, time
sys.path.insert(0, 'tools')
import senser
wv = '/android/mnt/wv_cache'; line, frame = 'f3402094', 'f3402098'
SETS = {'1': 'f3441380 f3441384 f344139c f3445538 f3446538 f34413a0 f3441300 f344131c', '2': 'f344004c f344006c f3440140 f3440180 f3440240 f34402a0 f3440760 f3440764'}
with senser.importDriver('libusb') as driver:
    cam, auth = senser.to_senser(driver)
    try:
        cam.writeFile(wv + '/sample', open('build/sample', 'rb').read()); senser.run_cmd(cam, 'chmod 755 %s/sample' % wv, 1)
        for k, regs in SETS.items():
            senser.run_cmd(cam, '%s/sample /dev/mem 120 %s %s > %s/s%s.txt; echo done' % (wv, frame, regs, wv, k), 4)
            out = senser.run_cmd(cam, 'cat %s/s%s.txt' % (wv, k), 8).decode(errors='replace'); open('build/hunt/sample%s.txt' % k, 'w').write(out); print(k, len(out.splitlines()), 'lines', out[-60:].strip().replace('\n', ' '), flush=True)
        senser.run_cmd(cam, 'rm %s/sample %s/s1.txt %s/s2.txt' % (wv, wv, wv), 1)
    finally:
        try: auth.stop()
        except Exception: pass
