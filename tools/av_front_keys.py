# Which bits of the raw reply end up in the button words that input.ko reads (message 280132)?
import sys,struct; sys.path.insert(0,'tools'); sys.argv=['x']
exec(open('tools/av_front_cycle.py').read().split("fn=[")[0])
def ask(body):
    global r
    u.mem_write(L+0xa39b46,reply(body)); u.mem_write(tx,bytes(256)); r,_=m.call(0x427f78,limit=3000000); f=m.fault; m.fault=None
    msg=m.alloc(64); m.call(0x427ff0,msg,limit=300000); g=m.fault; m.fault=None
    return rd(msg,24),f or g
u.mem_write(L+0xa39b46,reply()); m.call(0x427f50,limit=3000000); m.fault=None
for _ in range(3): base,f=ask(bytes(125))
print('quiet reply ->',base.hex(),f or '')
found={}
for i in range(1,126):
    for bit in range(8):
        b=bytearray(125); b[i-1]=1<<bit; a,f=ask(bytes(b))
        if a!=base: found[i,bit]=[(j,k) for j in range(24) for k in range(8) if (a[j]^base[j])>>k&1]
        ask(bytes(125))
for k,v in found.items(): print('reply byte %d bit %d -> answer %s'%(k[0],k[1],' '.join('+%d.%d'%x for x in v)))
