"""Run Sony's panel power-up to the end, with each serial command confirmed as done. av_panel_full.py FRAMES > one line per command: frame, step, bytes"""
import sys,struct; sys.path.insert(0,'tools'); import avrun
m=avrun.machine(); u=m.uc; L=avrun.LINK; G=0xab5fcc; said=[]
rd=lambda a,n: bytes(u.mem_read(a,n)); w32=lambda a: struct.unpack('<I',rd(a,4))[0]
def say(m):
    s=rd(m.uc.reg_read(avrun.UC_ARM_REG_R0),80).split(b'\0')[0].decode('latin1').strip()
    if s.startswith('[PNL]') and 'cb_ERR_OK' not in s: said.append(s)
m.stub(0x4de376,say); m.call(0xea964)
ev0=m.alloc(64,bytes(4)); ev=m.alloc(64,bytes([1,0,0,0,0,255])); st=w32(L+G+0x388c)
req=m.alloc(64,bytes([1,0,0,0])+struct.pack('<I',L+0x1ee54|1)); last=None; step=None; seen={}
for i in range(int(sys.argv[1])):
    if i==1: m.call(0xf0338,req)
    n=len(m.messages); m.call(0xea188,ev0 if i==0 else ev,limit=3000000)
    if m.fault: print('frame',i,m.fault); break
    now=(w32(L+0x8e0b50),rd(L+0xa267fc,1)[0],rd(st+42,1)[0])
    if now!=step: print('# frame %d: step %d, state %d, backlight flag %d'%(i,*now)); step=now
    for s in said: print('# frame %d says %s'%(i,s))
    said.clear()
    for ident,b,_ in m.messages[n:]:
        if ident==0x740017:
            w=struct.unpack('<16I',b); l=rd(w[14],16); data=struct.unpack_from('<I',l)[0]; size=l[12] or 2*(struct.unpack_from('<H',l,10)[0] or l[4]); cmd=rd(data,size)
            key=cmd.hex(); print('frame %d cmd %d bytes %s%s'%(i,size,cmd.hex(' ') if key not in seen else 'same as frame %d'%seen[key],'')); seen.setdefault(key,i)
            if w[15]: m.call((w[15]&~1)-L,0)
        elif ident!=0x910042: print('# frame %d sends %x: %s'%(i,ident,b[:8].hex(' ')))
print('# step waits (settings 16..21):',rd(w32(L+G+0x62a8)+16,6).hex(' '),'| other table',rd(w32(L+G+0x148)+16,6).hex(' '))
