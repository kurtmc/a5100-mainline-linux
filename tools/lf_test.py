"""Run live-frame scripts with white then black in both picture memories and photograph while they run: lf_test.py NAME.."""
import subprocess, sys, time; sys.path.insert(0, 'tools')
import output_groups as o
def go(s): return subprocess.Popen(['tools/play.sh', 'build/hunt/%s.txt' % s], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
print('start    ', o.avg('300:180:350:60'), flush=True)
for name in sys.argv[1:]:
    seen = []
    for c in ('white', 'black'):
        p = go('fill-' + c); p.communicate(timeout=20); p = go('lf-' + name); time.sleep(4.6); seen.append(o.avg('300:180:350:60')); out, _ = p.communicate(timeout=30)
        if p.returncode: print(out[-300:])
    time.sleep(1.2); print('%-12s white %s black %s, after it stops %s' % (name, *seen, o.avg('300:180:350:60')), flush=True)
