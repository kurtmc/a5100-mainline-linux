#!/usr/bin/env bash
# Build the normal-boot loader modules: build/nloader/a5100_nload.ko (jumps) and a5100_ncheck.ko (dry run).
# Uses the same payload.bin (mainline zImage + DTB) as the update-mode loader. Reuses mainline/loader/stub.S.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); o=$p/build/nloader; s=$p/mainline/nloader; stub=$p/mainline/loader; mkdir -p "$o"
cat "$p/build/k/arch/arm/boot/zImage" "$p/build/k/arch/arm/boot/dts/sony/cxd90014-ilce-5100.dtb" > "$o/payload.bin"
sum=$(python3 -I - "$o/payload.bin" <<'P'
import struct, sys
d = open(sys.argv[1], 'rb').read(); d += bytes(-len(d) % 32); open(sys.argv[1], 'wb').write(d); s = 0
for w in struct.unpack('<%dI' % (len(d) // 4), d): s = ((s << 1 | s >> 31) + w) & 0xffffffff
print('-DPAYLOAD_SIZE=%du -DPAYLOAD_SUM=0x%08xu' % (len(d), s))
P
)
f="--target=arm-linux-gnueabi -march=armv7-a -marm -mfloat-abi=soft -ffreestanding -fno-pic -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables -mno-movt -mno-unaligned-access -Os -Wall"
clang $f -I"$o" -Wa,-I"$o" -c "$stub/stub.S" -o "$o/stub.o"
for v in nload ncheck; do
  d=; [ $v = ncheck ] && d=-DDRY_RUN
  clang $f $d $sum -c "$s/loader.c" -o "$o/loader_$v.o"
  ld.lld -m armelf_linux_eabi -r "$o/loader_$v.o" "$o/stub.o" -o "$o/a5100_$v.ko"
done
clang $f -c "$s/unplug.c" -o "$o/a5100_unplug.ko" # one object, nothing to link
clang $f -DPLUG -c "$s/unplug.c" -o "$o/a5100_plug.ko"
clang $f -c "$s/trace.c" -o "$o/a5100_trace.ko"
ls -l "$o"/*.ko "$o/payload.bin"; echo "--- undefined symbols (must all be kernel exports):"; llvm-nm -u "$o/a5100_nload.ko"
