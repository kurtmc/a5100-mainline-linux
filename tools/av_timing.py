"""Run Sony's timing unit start-up (4dcda4) for each mode and print its register writes. av_timing.py"""
import sys,struct; sys.path.insert(0,'tools'); import avrun
for mode in range(11):
    m=avrun.machine(); m.stub(0x4de376,lambda m:0); obj=m.alloc(64)
    r,io=m.call(0x4dcda4,obj,mode,limit=400000); print('mode',mode,m.fault or 'ok',' '.join('%s%x=%x'%(k if k=='r' else '',a,v&0xffffffff) for k,a,s,v,pc in io if k=='w'))
