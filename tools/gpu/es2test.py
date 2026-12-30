#!/usr/bin/env python3
"""Runs build/gpu/es2test with the SUGILITE driver on the software chip and with Mesa's softpipe, and compares the pictures: es2test.py [SCENE...]"""
import os,subprocess,sys,concurrent.futures as cf
ROOT=os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))); M=ROOT+'/build/mesa/x86/src'; OUT=ROOT+'/build/gpu/es2'
W,H=96,64
def environment(chip):
    e={**os.environ,'LD_LIBRARY_PATH':':'.join(M+x for x in ('/egl','/gallium/targets/dri','/gbm','/mesa/glapi/shared-glapi')),'__EGL_VENDOR_LIBRARY_FILENAMES':OUT+'/vendor.json','EGL_PLATFORM':'surfaceless','MESA_SHADER_CACHE_DISABLE':'1'}
    if chip: e|={'LD_PRELOAD':M+'/gallium/drivers/sugilite/libsugilite_drm_shim.so','MESA_LOADER_DRIVER_OVERRIDE':'sugilite'}
    else: e|={'LIBGL_ALWAYS_SOFTWARE':'1','GALLIUM_DRIVER':'softpipe'}
    return e
def run(chip,scene,extra={}):
    d=OUT+('/chip' if chip else '/soft'); os.makedirs(d,exist_ok=True)
    f='%s/%s.rgba'%(d,scene)
    if os.path.exists(f): os.unlink(f)
    try: r=subprocess.run([ROOT+'/build/gpu/es2test',d,scene],env=environment(chip)|extra,capture_output=True,text=True,timeout=50); s,o=r.returncode,r.stdout+r.stderr
    except subprocess.TimeoutExpired: s,o=99,'took too long'
    return s,o,open(f,'rb').read() if os.path.exists(f) else b''
def picture(data,name):
    from PIL import Image
    Image.frombytes('RGBA',(W,H),data).transpose(Image.FLIP_TOP_BOTTOM).convert('RGB').resize((W*4,H*4),0).save(name)
def one(scene):
    a,b=run(True,scene),run(False,scene); note=[l for l in a[1].splitlines() if 'sugilite' in l.lower() or 'chip' in l or 'shim' in l or 'rror' in l]
    if a[0]: note.append('error: the program says: '+' | '.join(a[1].splitlines()[-2:]))
    if len(a[2])!=W*H*4 or len(b[2])!=W*H*4: return scene,None,'no picture: ended with %s and %s; %s'%(a[0],b[0],' | '.join((a[1]+b[1]).splitlines()[-4:])),note
    far=[max(abs(p-q) for p,q in zip(a[2][i:i+4],b[2][i:i+4])) for i in range(0,len(a[2]),4)]; wrong=sum(f>2 for f in far)
    if wrong: picture(a[2],OUT+'/%s-chip.png'%scene); picture(b[2],OUT+'/%s-soft.png'%scene)
    return scene,wrong,'%d of %d points differ, by %d at most'%(wrong,len(far),max(far)),note
if __name__=='__main__':
    os.makedirs(OUT,exist_ok=True); open(OUT+'/vendor.json','w').write('{"file_format_version":"1.0.0","ICD":{"library_path":"%s/egl/libEGL_mesa.so.0"}}'%M)
    import re
    scenes=sys.argv[1:] or re.findall(r'SCENE\((\w+)\)',open(ROOT+'/tools/gpu/es2test.c').read().split('scenes[] = {')[1]); good=0
    with cf.ThreadPoolExecutor(8) as pool:
        for scene,wrong,text,note in pool.map(one,scenes):
            ok=wrong is not None and wrong<=40 and not any('error' in n or 'chip:' in n for n in note); good+=ok     # the edges may fall differently
            print('GOOD' if ok else 'BAD ',scene,text); [print('       ',n[:220]) for n in note[:6] if not ok]
    print(good,'good,',len(scenes)-good,'bad'); sys.exit(good!=len(scenes))
