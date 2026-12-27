import sys,collections
sys.path.insert(0,'tools'); import avrun
m=avrun.machine()
def step(name,a,*args):
    r,io=m.call(a,*args,limit=2000000); w=[x for x in io if x[0]=='w']
    print('%s %x -> %x, %d writes, %s %s'%(name,a,r,len(w),dict(collections.Counter('%05x'%(x[1]>>12) for x in w)),m.fault or '')); return w
w=step('clocks',0x3f9ed4); [print('   %08x = %x'%(x[1],x[3])) for x in w]
step('state',0x3f9e4c); step('defaults',0x3f9d94)
for i in range(4): w=step('frame %d'%i,0x5ee9de)
print('mode 3f8fbc:',m.call(0x3f8fbc)[0],' 3f8fe0:',m.call(0x3f8fe0)[0],' settings asked but missing:',[hex(x) for x in m.missing],dict(m.calls))
m0=dict(m.regs); print(len(m0),'registers set')
print(' '.join('%x=%x'%(a,v) for a,v in sorted(m0.items()) if v)[:3500])
