import sys,struct,collections
sys.path.insert(0,'tools'); import avrun
m=avrun.machine(); u=m.uc
rd=lambda a,n: bytes(u.mem_read(a,n))
log=[]
m.stub(0x4de376,lambda m: log.append(('print',m.uc.reg_read(avrun.UC_ARM_REG_R0),m.uc.reg_read(avrun.UC_ARM_REG_R1),m.uc.reg_read(avrun.UC_ARM_REG_R2))))
def text():
    for _,a,b,c in log:
        s=rd(a,90).split(b'\0')[0].decode('latin1').strip()
        try: s=s%tuple([b,c][:s.count('%')])
        except Exception: s+=' (%x %x)'%(b,c)
        print('     say:',s)
    log.clear()
def run(name,a,*args):
    n=len(m.messages); r,io=m.call(a,*args,limit=3000000)
    w=[(hex(x[1]),hex(x[3])) for x in io if x[0]=='w']
    print(name,'-> %x'%r,m.fault or '','writes',w[:12] if w else 'none'); text(); return m.messages[n:]
def serial(msgs):
    done=[]
    for ident,b,_ in msgs:
        w=struct.unpack('<16I',b)
        if ident==0x740017:
            lst=w[14]; l=rd(lst,16); data=struct.unpack_from('<I',l)[0]; n=struct.unpack_from('<H',l,10)[0] or l[4]
            print('   SERIAL port %d select bank %d pin %d, %d Hz, list %s'%(b[0],b[2],b[3],w[13],l.hex()),' data',rd(data,l[12] or n*2).hex(' ') if data else '')
            print('      message',b.hex()); done.append(w[15])
        else: print('   message %x: %s'%(ident,b[:16].hex(' ')))
    return done
G=0xab5fcc
def st(off,n=48):
    p=struct.unpack('<I',rd(avrun.LINK+G+off,4))[0]; return '%x: %s'%(p-avrun.LINK,rd(p,n).hex(' '))

serial(run('settings',0xea964)); print('after settings',st(0x148),'|',st(0x62a8))
req=m.alloc(64,bytes([1,0,0,0])+struct.pack('<I',0x43541000+0x1ee54|1)); pass
ring=collections.deque(maxlen=14)
from unicorn import UC_HOOK_BLOCK
u.hook_add(UC_HOOK_BLOCK,lambda uc,a,sz,d: ring.append((a-avrun.LINK)&0xffffffff))
mode=int(sys.argv[1])
ev0=m.alloc(64,bytes([0,0,0,0])); ev=m.alloc(64,bytes([mode,int(sys.argv[2]),0,0,0,255]))
state=lambda: rd(avrun.LINK+0xa267fc,2).hex()+' step '+rd(avrun.LINK+0x9854dc,4)[::-1].hex() if 0 else ''
print("tables after settings: 8e091c",rd(avrun.LINK+0x8e091c,64).hex(" "))
for i in range(int(sys.argv[3])):
    n=len(m.messages); r,io=m.call(0xea188,ev0 if i==0 else ev,limit=3000000)
    msgs=m.messages[n:]; w=[(hex(x[1]),hex(x[3])) for x in io if x[0]=='w']; real=[x for x in msgs if x[0]!=0x910042]
    if i==1: serial(run('request LCD',0xf0338,req))
    if real or log or w or m.fault: print('frame',i,'-> %x'%r,m.fault or '',w[:12] or '')
    text()
    for c in serial(real):
        if c: m.call((c&~1)-avrun.LINK,0)
    if m.fault: print('   last blocks',' '.join('%x'%x for x in ring)); break
print(dict(m.calls))

print('######## panel is up; now the backlight and brightness calls')
def step(name,off,*args,frames=6):
    n=len(m.messages); r,io=m.call(off,*args,limit=3000000)
    print('CALL',name,'->',r,m.fault or '',[('%x'%i,b[:12].hex(' ')) for i,b,_ in m.messages[n:]],[(hex(x[1]),hex(x[3])) for x in io if x[0]=='w'][:8]); text()
    for k in range(frames):
        n=len(m.messages); r,io=m.call(0xea188,ev,limit=3000000); real=[x for x in m.messages[n:] if x[0]!=0x910042]
        w=[(hex(x[1]),hex(x[3])) for x in io if x[0]=='w']
        if real or w or m.fault: print('  +%d'%k,m.fault or '',w[:12],[('%x'%i,b[:12].hex(' ')) for i,b,_ in real])
        text()
        for c in serial(real):
            if c: m.call((c&~1)-avrun.LINK,0)
step('backlight on',0xf04c0,m.alloc(8,bytes([1,1])))
step('backlight off',0xf04c0,m.alloc(8,bytes([1,0])))
step('backlight vph on',0xf0544,m.alloc(8,bytes([1,1])))
for lv in (0,7,15): step('brightness %d'%lv,0x51e990,m.alloc(8,bytes([1,lv,0,0,0,0,0,0])))
