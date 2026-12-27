#!/usr/bin/env bash
# Disassemble part of Sony's camera program as Thumb-2, with PC-relative literal values filled in. avdis.sh START END (hex file offsets)
p=$(cd "$(dirname "$0")/.." && pwd); F=$(find "$p/vendor/sony-fw/out" -name av-cam.bin | head -1)
arm-none-eabi-objdump -D -b binary -m arm -M force-thumb --start-address=0x$1 --stop-address=0x$2 "$F" | sed 1,7d | python3 -I -c '
import re,struct,sys
d=open(sys.argv[1],"rb").read()
for l in sys.stdin:
    p=l.rstrip().split("\t"); t=" ".join(p[2:]) if len(p)>2 else ""
    t=re.sub(r"\s*@.*","",t); m=re.search(r"\[pc, #(-?\d+)\]",t); a=p[0].strip()
    if m and a: o=(int(a[:-1],16)+4&~3)+int(m[1]); t=re.sub(r"\[pc, #-?\d+\]","=0x%x"%struct.unpack_from("<I",d,o)[0],t)
    print(a,t)' "$F"
