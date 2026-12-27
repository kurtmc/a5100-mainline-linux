"""What does the front controller's module send to the chip after a request from another module?
av_front_msg.py ID CALL [ARG...]: run CALL (the sender, with ARGs) in the panel's state, deliver message ID to its handler, print the bytes that differ from the quiet message."""
import sys,struct; sys.path.insert(0,'tools'); import avrun
G=0xab5fcc; L=avrun.LINK
m=avrun.machine(); u=m.uc; m.stub(0x4de376,lambda m:0)
rd=lambda a,n: bytes(u.mem_read(a,n)); w32=lambda a: struct.unpack('<I',rd(a,4))[0]
def crc(b):
    c=0xffff
    for x in b:
        c^=x<<8
        for _ in range(8): c=((c<<1)^0x1021 if c&0x8000 else c<<1)&0xffff
    return c
HANDLER={0x28018b:(0x484,0x2a54),0x2801d4:(0x78d0,0x277c),0x2801d1:(0x6d58,0x8d0),0x2801d3:(0x3910,0x1650)}
for i,(q,h) in HANDLER.items(): print('%x arrives at %x, handled by %x'%(i,w32(L+G+q)-L,w32(L+G+h)-L))
if len(sys.argv)<2: sys.exit()
ident=int(sys.argv[1],16); sender=int(sys.argv[2],16); args=[int(x,0) for x in sys.argv[3:]]
r,_=m.call(0xea964); print('panel settings',r,m.fault or '')
r,_=m.call(0x42297c); sset=w32(L+G+0x3f24)
for i,at in ((0x280003,0),(0x280004,20),(0x280005,60)): u.mem_write(sset+at,bytes(m.settings.getProperty(i).data))
print('panel type byte a2621a+19 =',rd(L+0xa2621a+19,1).hex())
n=len(m.messages); r,_=m.call(sender,*args,limit=2000000); print('sender ->',r,m.fault or ''); m.fault=None
for i,b,_ in m.messages[n:]: print('   sent %x: %s'%(i,b[:24].hex(' ')))
