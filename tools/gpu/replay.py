#!/usr/bin/env python3
"""Draws the scenes of es2test on the real chip and compares every job with the software chip: replay.py [SCENE...]. With --speed it does the same with the kinds of drawing of speed.c
(replay.py --speed [NUMBER...]) and shows the time of each job. The camera has to run mainline with the graphics driver loaded."""
import concurrent.futures as cf, os, re, struct, subprocess, sys, time
HERE=os.path.dirname(os.path.abspath(__file__)); sys.path[:0]=[HERE,HERE+'/..']
import es2test
from es2test import OUT, ROOT
KINDS=('fill','copy','draw')
def tiles(data,w,h):
    out=bytearray(w*h*4)
    for y in range(h):
        for x in range(w):
            z=sum((x>>b&1)<<2*b|(y>>b&1)<<2*b+1 for b in range(3)); i=((y//8*(w//8)+x//8)*64+z)*4; out[4*(y*w+x):4*(y*w+x)+4]=data[i:i+4]
    return bytes(out)
def records(d):
    at=0
    while at+12<=len(d):
        kind,place,size=struct.unpack_from('<3I',d,at); yield kind,place,size,d[at+12:at+12+size]; at+=12+size
def record(scene,base):
    f=OUT+'/%s.record'%scene; s,o,p=es2test.run(True,scene,{'SUG_SHIM_RECORD':f,'SUG_SHIM_BASE':hex(base)})
    return open(f,'rb').read() if os.path.exists(f) else b'',o,p
def record_speed(n,base):
    f=OUT+'/speed%d.record'%n; r=subprocess.run([ROOT+'/build/gpu/speed','2',str(n)],env=es2test.environment(True)|{'SUG_SHIM_RECORD':f,'SUG_SHIM_BASE':hex(base)},capture_output=True,text=True,timeout=50)
    return open(f,'rb').read(),r.stdout,b''
EDGES={'odd_types':33,'place_from_texture':700}   # points that may really differ, where it is not 4: many small triangles, and an inexact texture used as a place
def same(scene,d,got):
    """Compares what came back with the software chip: 0 the same, 1 close, 2 wrong. The lines to print, and the number of jobs and their time.

    Close: the chip rounds a little differently between texture points and in the depth, and at edges a few points belong to the other side."""
    at=job=us=verdict=0; lines=[]; kind_of=''; times=[]
    for kind,place,size,data in records(d):
        if kind==2:
            status,took=struct.unpack_from('<iI',got,at); at+=8; job+=1; kind_of=KINDS[place]; us+=took; times.append((kind_of,took))
            if status!=1: verdict=2; lines.append('job %d, %s: status %d after %d us'%(job,kind_of,status,took))
        if kind==3:
            real=got[at:at+size]; at+=size
            if real==data: continue
            far=[max(abs(a-b) for a,b in zip(real[i:i+4],data[i:i+4])) for i in range(0,size,4)]; n=sum(f>2 for f in far)
            words=zip(struct.unpack('<%dI'%(size//4),real),struct.unpack('<%dI'%(size//4),data)); off=sum(f>12 and not(a&255==b&255 and abs((a>>8)-(b>>8))<4096) for f,(a,b) in zip(far,words))
            if n: verdict=max(verdict,2 if off>EDGES.get(scene,4) else 1); lines.append('job %d, %s at %x: %d of %d words differ by more than 2, %d of them really'%(job,kind_of,place,n,len(far),off))
            if n and size==96*64*4: es2test.picture(tiles(real,96,64),OUT+'/%s-real.png'%scene); es2test.picture(tiles(data,96,64),OUT+'/%s-model.png'%scene)
    return verdict,lines,times,us
def main(scenes,speed=False):
    import camsh
    c=camsh.Camera(); c.push(open(ROOT+'/build/gpureplay','rb').read(),'/tmp/gpureplay'); s,o=c.run('chmod 755 /tmp/gpureplay; /tmp/gpureplay')
    base=int(o,16); os.makedirs(OUT,exist_ok=True); good=[0,0,0]
    with cf.ThreadPoolExecutor(8) as pool: recs=list(pool.map(lambda s:record_speed(int(s),base) if speed else record(s,base),scenes))
    for scene,(d,o,p) in zip(scenes,recs):
        # one at a time and named first: a job can take the whole camera down
        print(o.splitlines()[-1][:22] if speed else scene,end=' ',flush=True); t=time.time()
        file=struct.pack('<3I',0x59504552,base,24<<20)+b''.join(struct.pack('<3I',kind,place,size)+(b'' if kind==3 else data) for kind,place,size,data in records(d))
        if not c.push(file,'/tmp/replay.in'): print('did not arrive whole'); continue
        s,o=c.run('/tmp/gpureplay /tmp/replay.in /tmp/replay.out',40); got=c.pull('/tmp/replay.out')
        open(OUT+'/%s.got'%scene,'wb').write(got)
        if s: print('ended with',s,o.decode(errors='replace')[-300:]); continue
        verdict,lines,jobs,us=same(scene,d,got); good[verdict]+=1; print(('GOOD','CLOSE','BAD')[verdict],'%d jobs, %d us, %.1f s with the transfers'%(len(jobs),us,time.time()-t),' '.join('%s %d'%j for j in jobs[-6:]) if speed else '',flush=True); [print('       ',l) for l in lines[:6]]
    s,o=c.run('dmesg | grep sugilite | tail -5'); print(o.decode(errors='replace')); print('%d good, %d close, %d bad'%tuple(good))
if __name__=='__main__' and sys.argv[1:2]==['--speed']: main(sys.argv[2:] or [str(n) for n in range(open(HERE+'/speed.c').read().split('kinds[] = {')[1].split('\n};')[0].count('\n\t{'))],True)
elif __name__=='__main__': main(sys.argv[1:] or re.findall(r'SCENE\((\w+)\)',open(HERE+'/es2test.c').read().split('scenes[] = {')[1]))
