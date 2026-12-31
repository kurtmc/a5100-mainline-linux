# Runs on Sony's system, started by livesnap once live view is up: livejump.sh DIR. Lets Sony's live view develop raw pictures, samples the picture hardware, then starts mainline from memory.
# DIR is a RAM disk. Next to it: goodnight, develop, picture1 and picture2 if there are any, regsnap, regs.txt, regs2.txt, regs3.txt, payload.bin, mod.ko. Writes nothing to flash.
snap=$1; wv=${1%/*}; mem=/dev/mem
if [ -f "$wv/picture1" ]; then # raw pictures that mainline took before
  "$wv/develop" "$mem" "$wv"/picture[12]; echo "develop returned $?"
  rm -f "$wv"/picture[12]; sleep 1
fi
echo "sampling registers"
at=593680 # page number of 0x90f10000, above the memory mainline uses. The next samples go to 0x90f60000 and 0x90fb0000, which ends where the kernel goes. The lists are separate so a refused read costs only that sample.
for r in regs regs2 regs3; do
  "$wv/regsnap" "$mem" "$wv/$r.txt" "$snap/$r" 120 2; echo "$r: regsnap returned $?"
  dd if="$snap/$r" of=/dev/mem bs=4096 count=80 seek=$at 2> /dev/null || { echo "STOPPED: could not keep the sample"; exit 1; }
  at=$((at + 80))
done
dd if="$wv/payload.bin" of=/dev/mem bs=1048576 seek=2320 2> /dev/null || { echo "STOPPED: could not place the kernel"; exit 1; } # 0x91000000
n=0
while [ $n -lt 20 ]; do
  cores=$(cat /sys/devices/system/cpu/online); idle=$(grep -cE '^(Dirty|Writeback): +0 kB' /proc/meminfo) # both lines must be there and say 0
  [ "$cores" = 0-3 ] && [ "$idle" = 2 ] && break
  n=$((n + 1)); sleep 1
done
echo "cores $cores, idle write counters $idle of 2, waited $n"
[ "$cores" = 0-3 ] && [ "$idle" = 2 ] || { echo "STOPPED: needs four cores and no pending flash writes"; exit 1; }
[ -x "$wv/goodnight" ] && "$wv/goodnight" # the lens sleeps, so that its next start does not have to cut its supply. From here on nothing else runs
echo "starting mainline"; insmod "$wv/mod.ko"; echo "insmod returned $?"
