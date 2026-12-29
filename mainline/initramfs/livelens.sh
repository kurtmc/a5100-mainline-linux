# Runs on Sony's system, started by livesnap once live view is up: livelens.sh DIR [MEMORY [ROUNDS]]. For a minute it keeps what Sony's software and the lens say to each other, while somebody moves the zoom lever.
# DIR is a RAM disk, with plug.ko next to it. If livestill.sh is there, too, it takes a photo afterwards. Copies 96 KB around Sony's list of lens messages (the last 119 rounds, a few seconds) and the page with its table of lens drives, once a second. Writes nothing to flash.
snap=$1; wv=${1%/*}; mem=${2:-/dev/mem}; rounds=${3:-45}
echo "recording the lens"
n=0
while [ $n -lt $rounds ]; do
  dd if="$mem" of="$snap/list$n" bs=4096 skip=540116 count=24 2> /dev/null || echo "round $n: no list" # 0x83dd4000
  dd if="$mem" of="$snap/drives$n" bs=4096 skip=540648 count=1 2> /dev/null || echo "round $n: no drives" # 0x83fe8000
  read up rest < /proc/uptime; echo "round $n at $up"
  n=$((n + 1)); sleep 1
done
if [ -e "$wv/livestill.sh" ]; then . "$wv/livestill.sh"; exit; fi
echo "FINISHED"
insmod "$wv/plug.ko" # reports the cable as in again and does not stay loaded
