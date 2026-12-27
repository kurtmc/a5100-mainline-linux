"""Does the picture need Sony's camera program every frame? List its processes; with PID, pause it for 4 s and let it go on. pause_test.py [PID]
The camera itself does the resuming, so a lost USB link cannot leave it paused."""
import sys, time
sys.path.insert(0, 'tools')
import senser
def say(*a): print(time.strftime('%T'), *a, flush=True)
with senser.importDriver('libusb') as driver:
    cam, auth = senser.to_senser(driver)
    try:
        sh = lambda c, t: say(senser.run_cmd(cam, c, t).decode(errors='replace'))
        time.sleep(2)
        if len(sys.argv) < 2: sh('ps', 3); sh('grep -E "^(Dirty|Writeback):" /proc/meminfo; cat /proc/interrupts', 3)
        else:
            sh('grep -E "^(Dirty|Writeback):" /proc/meminfo', 1); say('pausing'); sh('(kill -STOP %s; sleep 4; kill -CONT %s) & sleep 7; echo ok' % (sys.argv[1], sys.argv[1]), 9); say('over'); time.sleep(3)
    finally:
        try: auth.stop()
        except Exception: pass
