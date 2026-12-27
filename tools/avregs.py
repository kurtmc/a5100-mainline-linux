# Every (id, buffer, handler) registered through 1eefc anywhere in the program, by running the immediate loads before each call
import struct,sys,re,subprocess
d=open(sys.argv[1],'rb').read(); L=0x43541000; G=0xab5fcc
got=lambda o: struct.unpack_from('<I',d,G+o)[0]-L if 0<=G+o<len(d)-3 else None
H=struct.unpack('<%dH'%(len(d)//2),d)
def bl(i):
    h,k=H[i],H[i+1]
    if h&0xf800!=0xf000 or k&0xd000!=0xd000: return None
    s=h>>10&1; j1=k>>13&1; j2=k>>11&1; o=(s*0xff<<24)|((~(j1^s))&1)<<23|((~(j2^s))&1)<<22|(h&0x3ff)<<12|(k&0x7ff)<<1
    o&=0x1ffffff; o-= (1<<25) if s else 0
    return (i*2+4+o)&0xffffffff
out=[]
for i in range(0x1000//2,0x620000//2):
    if bl(i)==0x1eefc:
        lits=[]
        for j in range(max(0,i-14),i):
            h=H[j]
            if h&0xf800==0x4800: o=((j*2+4)&~3)+(h&0xff)*4
            elif h==0xf8df: o=((j*2+4)&~3)+(H[j+1]&0xfff)
            else: continue
            if o+4<=len(d): lits.append(struct.unpack_from('<I',d,o)[0])
        ids=[x for x in lits if 0x10000<=x<0x1000000]; offs=[x for x in lits if x<0x8400]
        idv=ids[-1] if ids else None; rest=offs[-2:]
        h=[got(x) for x in rest]
        out.append((i*2,idv,h))
for a,i,h in out:
    hd=h[-1] if h else None
    empty=hd is not None and 0<hd<len(d) and H[(hd&~1)//2]==0x4770
    if len(sys.argv)<3 or (i and any(i==int(x,16) for x in sys.argv[2:])) or (0x422000<a<0x423100):
        print('%x: id %s buffer/handler %s%s'%(a,'%x'%i if i else '?',['%x'%x if x is not None else None for x in h],'  EMPTY' if empty else ''))
print(len(out),'registrations in total')
