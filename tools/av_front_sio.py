# The front controller's transfers on serial port 3: Sony's own request block, run through Sony's serial driver
import sys,struct; sys.path.insert(0,'tools'); import avrun
m=avrun.machine(); L=avrun.LINK; u=m.uc; m.stub(0x4de376,lambda m:0); G=0xab5fcc
rd=lambda a,n: bytes(u.mem_read(a,n)); w32=lambda v: struct.unpack('<I',rd(v,4))[0]
var=lambda o: w32(L+G+o)
for name,o in (('port',0x80a8),('select bank',0x1c74),('select pin',0x1680),('0x8238',0x8238),('0x2fc8',0x2fc8),('0x5ec',0x5ec),('0x48e0',0x48e0),('0x470c',0x470c),('0x4b58',0x4b58),('0x2b78',0x2b78),('0x6d30',0x6d30)): print(name,'variable at %x'%(var(o)-L),'holds',rd(var(o),4).hex())
u.mem_write(var(0x80a8),b'\x03'); u.mem_write(var(0x1c74),struct.pack('<I',5)); u.mem_write(var(0x1680),struct.pack('<I',14))
r,_=m.call(0x42af4c)
req=m.alloc(64); m.call(0x174ffc,req); print('request',rd(req,64).hex(),m.fault or ''); m.fault=None
tx,rx=m.alloc(128,bytes(range(128))),m.alloc(128)
def go(name,a,b):
    lst=m.alloc(32,struct.pack('<IIHHI',a,b,0,0,128)); msg=bytearray(rd(req,64)); struct.pack_into('<I',msg,56,lst); 
    u.mem_write(L+0x9c3838+3*64,bytes(msg)); u.mem_write(L+0x9c3978+12,struct.pack('<I',lst)); p=m.alloc(64,bytes(msg))
    r,io=m.call(0x42acf4,p); io=list(io); print('==',name,m.fault or 'ok',len(io),'accesses'); last=None; m.fault=None
    for k,ad,sz,v,pc in io:
        if k=='w' or 1:
            line='  %s %08x = %08x from %x'%(k,ad,v&0xffffffff,(pc-L)&0xffffffff)
            if line!=last: print(line)
            last=line
mode=sys.argv[1] if len(sys.argv)>1 else 'send'
go(mode,tx if mode!='receive' else 0,rx if mode!='send' else 0)

if mode!='send':
    # finish as the interrupt would, with the data registers holding a known pattern
    for i in range(32): m.regs[0xf2405700+4*i]=0x01010101*(i+1)
    m.regs[0xf2405600]&=~0x20000000
    m.uc.mem_write(L+0x9c3838+3*64+60,struct.pack('<I',0))
    r,io=m.call(0x42abbc,L+0x9c3838+3*64); print('finish',m.fault or 'ok',[('%s%x'%(k,ad),'%x'%(v&0xffffffff)) for k,ad,sz,v,pc in io if not 0xf2405704<=ad<0xf240577c]); print('received',rd(rx,128).hex())
