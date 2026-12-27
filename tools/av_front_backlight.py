"""Sony's front controller cycle after a backlight request (message 28018b), run on the laptop. Prints the exact messages it would send."""
import sys,struct; sys.path.insert(0,'tools'); import avrun
m=avrun.machine(); u=m.uc; L=avrun.LINK; m.stub(0x4de376,lambda m:0)
rd=lambda a,n: bytes(u.mem_read(a,n))
def crc(b):
    c=0xffff
    for x in b:
        c^=x<<8
        for _ in range(8): c=((c<<1)^0x1021 if c&0x8000 else c<<1)&0xffff
    return c
def reply(): b=b'\x10'+bytes(125); return b+struct.pack('<H',crc(b))
m.call(0x42297c); sset=struct.unpack('<I',rd(L+0xab5fcc+0x3f24,4))[0]
for ident,at in ((0x280003,0),(0x280004,20),(0x280005,60)): u.mem_write(sset+at,bytes(m.settings.getProperty(ident).data))
rx,tx=m.alloc(256),m.alloc(256)
u.mem_write(L+0x9c3758,struct.pack('<I',rx)); u.mem_write(L+0x9c3754,struct.pack('<I',rx)); u.mem_write(L+0x9c3750,struct.pack('<I',tx)); u.mem_write(L+0x9c374c,struct.pack('<I',tx))
FN=[0x427f50,0x427f78,0x5f2720]; stage=0
def cycle(name):
    global stage
    u.mem_write(L+0xa39b46,reply()); u.mem_write(tx,bytes(256))
    r,io=m.call(FN[stage],limit=2000000); out=rd(tx,128); stage=r if r<3 else 2
    print('%-22s'%name,m.fault or 'ok','crc ok' if struct.unpack('<H',out[126:])[0]==crc(out[:126]) else 'crc BAD',' '.join('%d=%02x'%(i,b) for i,b in enumerate(out) if b)); return out
SLOT=0xa19ac2+213  # where the builder of item 3 (428818) reads the request
for i in range(3): cycle('quiet %d'%i)
for name,data in (('on',bytes([1,0,0,0,1])),('off',bytes([1,0,0,0,0]))):
    u.mem_write(L+SLOT,data); u.mem_write(L+0x9c3168+8*3,b'\1')  # item 3 has news
    for i in range(3): cycle('backlight %s %d'%(name,i))
