# Run Sony's serial driver start-up, then send it the LCD's first message, printing every hardware access
import sys,struct
sys.path.insert(0,'tools'); import avrun
m=avrun.machine(); L=avrun.LINK; u=m.uc
m.stub(0x4de376,lambda m:0)
def show(name,io):
    print('==',name,m.fault or 'ok',len(io),'accesses')
    last=None
    for k,a,sz,v,pc in io:
        line='  %s %08x = %08x  from %x'%(k,a,v&0xffffffff,(pc-L)&0xffffffff if pc>=L else pc)
        if line!=last: print(line)
        last=line
start=int(sys.argv[1],16)
r,io=m.call(start); show('start-up',io[:120]); print(dict(m.calls))
cmds=[bytes.fromhex(l.split(':')[1].replace(' ','')) for l in open('mainline/panel-start.txt') if l[0]!='#']
lens={4:'02000200',98:'02003100',24:'02000c00'}
for i in (0,1):
    c=cmds[i]; data=m.alloc(256,c); lst=m.alloc(16,struct.pack('<IIHHI',data,0,2,len(c)//2,len(c)))
    msg=bytearray(bytes.fromhex('0100010201000000000005000f005f00010000000100000000000000000000000400000000000000030000000200000000000000d0121300a81ae2438def6243'))
    struct.pack_into('<I',msg,56,lst); p=m.alloc(64,bytes(msg)); u.mem_write(L+0x9c3838+64,bytes(msg)); u.mem_write(L+0x9c3978+4,struct.pack('<I',lst))
    r,io=m.call(0x42acf4,p); io=list(io)
    show('command %d, %d bytes'%(i,len(c)),io if i==0 else [x for x in io if 0xf2405000<=x[1]<0xf2406000 and x[0]=='w'])
    for k in range(int(sys.argv[2])):
        r,io=m.call(0x5f317c); io=list(io); show('interrupt %d'%k,io); print('  sent',[('%x'%i,b[:8].hex()) for i,b,_ in m.messages[-3:]])
        if not io or m.fault: break
