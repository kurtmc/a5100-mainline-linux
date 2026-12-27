# Runs Sony's display code (VPH) with a small model of its request queue, so picture and output requests reach the registers.
import sys,struct,collections
sys.path.insert(0,'tools'); import avrun
OUT,PIC=0x660102,0x6603c4
class Display:
    def __init__(self):
        m=self.m=avrun.machine(); m.stub(0x4de376,lambda m:0); self.q=collections.defaultdict(list); rd=lambda a,n: bytes(m.uc.mem_read(a,n))
        from unicorn.arm_const import UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2
        arg=lambda: [m.uc.reg_read(r) for r in (UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2)]
        def send(m): i,p,n=arg(); self.q[i].append(rd(p,n)); return 0
        def count(m): i,p,_=arg(); m.uc.mem_write(p,struct.pack('<I',len(self.q[i]))); return 0
        def recv(m): i,p,n=arg(); m.uc.mem_write(p,self.q[i].pop(0)[:n]); return 0
        m.stub(0x3f6b88,send); m.stub(0x3f6bfc,send); m.stub(0x1ee38,count); m.stub(0x3f6ad8,recv); m.stub(0x3f6b34,recv)
        self.fault=None; self.io=[]
        for f in (0x3f9ed4,0x3f9e4c,0x3f9d94): self.call(f)
        self.frames(3)
    def call(self,off,*args):
        r,io=self.m.call(off,*[self.m.alloc(len(a)+64,a) if isinstance(a,bytes) else a for a in args],limit=4000000); self.io+=[x for x in io if x[0]=='w']; self.fault=self.fault or self.m.fault; return r
    def frames(self,n):
        for _ in range(n): self.call(0x3f6990); self.call(0x5ee9de)
    def picture(self,layout): self.call(0x3f5568,layout); self.call(0x3f5cc8)
    def output(self,off,*args): self.call(off,*args); self.call(0x3f5c3c)
    def regs(self): return dict(self.m.regs)
    def mode(self): return self.m.call(0x3f8fbc)[0]
def diff(a,b): return {k:(a.get(k),b.get(k)) for k in sorted(set(a)|set(b)) if a.get(k)!=b.get(k)}
