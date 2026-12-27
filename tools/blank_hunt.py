"""Which loader step makes Sony switch the panel off? Runs the harmless ones a few seconds apart; nothing is started. blank_hunt.py"""
import io, sys, time
sys.path.insert(0, 'tools')
import senser
wv = '/android/mnt/wv_cache'
def say(*a): print(time.strftime('%T'), *a, flush=True)
def text(b): return ' | '.join(b.decode(errors='replace').split('\n')[-4:])[:200]
with senser.importDriver('libusb') as driver:
    cam, auth = senser.to_senser(driver)
    try:
        say('service mode'); b = io.BytesIO(); cam.readMemory(0x92ec0000 + 0x500 * 150, 0x500, b); say('picture memory not empty:', any(b.getvalue()))
        time.sleep(3); say('1 terminal, echo'); say(text(senser.run_cmd(cam, 'echo hi', 1.5)))
        time.sleep(4); say('2 payload into tmpfs'); cam.writeFile(wv + '/payload.bin', open('build/nloader/payload.bin', 'rb').read()); say('done')
        time.sleep(4); say('3 copy to 0x91000000'); say(text(senser.run_cmd(cam, 'dd if=%s/payload.bin of=/dev/mem bs=1048576 seek=2320 2>&1; echo RC=$?' % wv, 6)))
        time.sleep(5); say('4 end'); b = io.BytesIO(); cam.readMemory(0x91000000, 64, b); say('image visible at 0x91000000:', b.getvalue()[:16].hex())
        say(text(senser.run_cmd(cam, 'rm %s/payload.bin; dmesg | tail -5' % wv, 2)))
    finally:
        try: auth.stop()
        except Exception: pass
