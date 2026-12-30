#!/usr/bin/env python3
"""Do the finished programs behind the end of the driver's file work, and does a wrong collection do no harm? All scenes of es2test.py, whose pictures have to be right each time. ready_test.py [SCENE...]"""
import concurrent.futures as cf, os, random, re, shutil, struct, subprocess, sys
import es2test, ready
ROOT, BUILT = es2test.ROOT, es2test.M; OUT = ROOT + '/build/gpu/ready'; LIBRARY = OUT + '/gallium/targets/dri/'; KEPT = OUT + '/kept'


def library(items=None, bend=None, other=False):
    """The driver's file with these programs, its last bytes changed by `bend`. `other`: with the build number of another one"""
    data = PLAIN if items is None else ready.joined(PLAIN, items)
    if bend: data = bend(bytearray(data))
    if other: assert data.count(BUILD) == 1; data = data.replace(BUILD, BUILD[::-1])
    open(LIBRARY + NAME + '.new', 'wb').write(data); os.replace(LIBRARY + NAME + '.new', LIBRARY + NAME)


def draw(what, translated, more={}):
    """All scenes. `translated`: does anything have to be translated?"""
    global good, bad
    shutil.rmtree(OUT + '/cache', ignore_errors=True); open(KEPT, 'w').close(); wrong = []
    extra = {'MESA_SHADER_CACHE_DISABLE': '0', 'MESA_SHADER_CACHE_DIR': OUT + '/cache', 'SUG_KEEP': KEPT} | more
    with cf.ThreadPoolExecutor(6) as pool:
        for scene, (state, text, picture) in zip(SCENES, pool.map(lambda s: es2test.run(True, s, extra), SCENES)):
            if state or picture != RIGHT[scene]: wrong.append(f'{scene} ended with {state}: {text[-200:]}' if state else f'{scene} looks different')
    new = ready.kept(KEPT); used = {r[0] for r in ready.records(KEPT) if r[1] == ready.USED}
    if translated is not None and bool(new) != translated: wrong.append(f'{len(new)} items were translated')
    good += not wrong; bad += bool(wrong); print('BAD ' if wrong else 'GOOD', what, f'({len(new)} new items, {len(used)} used)', *wrong[:4], sep='\n       ' if wrong else ' ', flush=True); return new


def end(**change):
    def bend(data):
        count, size = struct.unpack('<II', data[-8:]); data[-8:] = struct.pack('<II', change.get('count', count), change.get('size', size)); return data
    return bend


def places(data):       # each item somewhere else, most of them outside
    count = struct.unpack('<I', data[-8:-4])[0]; chance = random.Random(1)
    for i in range(count): struct.pack_into('<II', data, len(data) - 16 - (count - i) * 40 + 32, chance.choice([0xffffffff, 0xfffffff0, len(data), 1 << 31]), chance.choice([0xffffffff, 16, 1 << 31]))
    return data


NAME = next(n for n in os.listdir(BUILT + '/gallium/targets/dri') if re.fullmatch(r'libgallium.*\.so', n)); good = bad = 0
shutil.rmtree(OUT, ignore_errors=True); os.makedirs(LIBRARY); os.makedirs(es2test.OUT, exist_ok=True)
for d in ('egl', 'gbm', 'mesa'): os.path.exists(f'{BUILT}/{d}') and os.symlink(f'{BUILT}/{d}', f'{OUT}/{d}')
os.symlink(BUILT + '/gallium/drivers', OUT + '/gallium/drivers')
subprocess.run(['strip', '-g', '-o', LIBRARY + NAME, f'{BUILT}/gallium/targets/dri/{NAME}'], check=True); PLAIN = open(LIBRARY + NAME, 'rb').read()
BUILD = bytes.fromhex(re.search(r'Build ID: (\w+)', subprocess.run(['readelf', '-n', LIBRARY + NAME], capture_output=True, text=True).stdout)[1])
open(es2test.OUT + '/vendor.json', 'w').write('{"file_format_version":"1.0.0","ICD":{"library_path":"%s/egl/libEGL_mesa.so.0"}}' % BUILT)
SCENES = sys.argv[1:] or re.findall(r'SCENE\((\w+)\)', open(ROOT + '/tools/gpu/es2test.c').read().split('scenes[] = {')[1])
RIGHT = {s: es2test.run(True, s)[2] for s in SCENES}; es2test.M = OUT       # drawn without any cache

library(); all_items = draw('nothing finished', True)
library(all_items); draw('all finished', False)
draw('all finished, but not wanted', True, {'SUG_DEBUG': 'translate'})
some = dict(list(sorted(all_items.items()))[::2]); library(some); draw('every second one finished', True)
library(all_items, other=True); draw('finished by another build', True)
library(all_items, end(size=0)); draw('size 0', True)
library(all_items, end(size=0xfffffff8)); draw('size larger than the file', True)
library(all_items, end(count=0xffffffff)); draw('more items than there is room for', True)
library(all_items, end(count=len(all_items) // 2)); draw('fewer items than there are', True)
library(all_items, places); draw('items outside the file', True)
library(all_items, lambda d: d[:-9]); draw('the end is missing', True)
shutil.rmtree(OUT); print(f'{good} good, {bad} bad'); sys.exit(bad > 0)
