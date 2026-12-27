# Sony's front controller cycle on the laptop: what goes out when nothing has changed?
import sys,struct; sys.path.insert(0,'tools'); import avrun
m=avrun.machine(); u=m.uc; L=avrun.LINK; m.stub(0x4de376,lambda m:0)
rd=lambda a,n: bytes(u.mem_read(a,n))
def crc(b):
    c=0xffff
    for x in b:
        c^=x<<8
        for _ in range(8): c=((c<<1)^0x1021 if c&0x8000 else c<<1)&0xffff
    return c
def reply(body=b''):
    b=bytearray(b'\x10'+body+bytes(126-1-len(body))); return bytes(b+struct.pack('<H',crc(b)))
r,_=m.call(0x42297c); print('settings ->',r,m.fault or '')
sset=struct.unpack('<I',rd(L+0xab5fcc+0x3f24,4))[0]; 
for ident,at in ((0x280003,0),(0x280004,20),(0x280005,60)):
    u.mem_write(sset+at,bytes(m.settings.getProperty(ident).data))
print('type byte',rd(sset+20,1).hex())
rx,tx,stage=m.alloc(256),m.alloc(256),0
u.mem_write(L+0x9c3758,struct.pack('<I',rx)); u.mem_write(L+0x9c3754,struct.pack('<I',rx)); u.mem_write(L+0x9c3750,struct.pack('<I',tx)); u.mem_write(L+0x9c374c,struct.pack('<I',tx))
for f in ('422284','427334','423ae0','424f4c','427c1c','423320'):
    if len(sys.argv)>1: r,_=m.call(int(f,16)); print('init',f,'->',r,m.fault or ''); m.fault=None
flags=lambda: [i for i in range(51) if rd(L+0x9c3168+8*i,1)!=b'\0']
print('items flagged',flags())
fn=[0x427f50,0x427f78,0x5f2720]
for n in range(8):
    u.mem_write(L+0xa39b46,reply(bytes([n&1]))); u.mem_write(tx,bytes(256)); before=flags()
    r,io=m.call(fn[stage],limit=2000000); out=rd(tx,128)
    print('cycle',n,'step',stage,'->',r,m.fault or '','flags before',before,'| sent type %02x'%out[0],'crc ok' if struct.unpack('<H',out[126:])[0]==crc(out[:126]) else 'crc BAD','nonzero:',{i:'%02x'%b for i,b in enumerate(out[:126]) if b and i})
    if m.fault: break
    stage=r if r<3 else 2
