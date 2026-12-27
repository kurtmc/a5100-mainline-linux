# Code that loads a given offset-table entry of the camera program: literal equal to the offset, followed by ldr rX,[rY,rZ]; reports what is then done with it
import struct,sys,bisect
d=open(sys.argv[1],'rb').read(); H=struct.unpack('<%dH'%(len(d)//2),d); lo,hi=int(sys.argv[2],16),int(sys.argv[3],16)
for want in (int(x,16) for x in sys.argv[4:]):
    out=[]
    for i in range(lo//2,hi//2):
        h=H[i]
        if h&0xf800==0x4800: o=((i*2+4)&~3)+(h&0xff)*4; reg=h>>8&7
        elif h==0xf8df: o=((i*2+4)&~3)+(H[i+1]&0xfff); reg=H[i+1]>>12
        else: continue
        if o+4<=len(d) and struct.unpack_from('<I',d,o)[0]==want: out.append(i*2)
    runs=[]
    for o in out:
        if runs and o-runs[-1][1]<0x400: runs[-1][1]=o; runs[-1][2]+=1
        else: runs.append([o,o,1])
    print('%x: %d loads:'%(want,len(out)),' '.join('%x-%x(%d)'%tuple(r) for r in runs))
