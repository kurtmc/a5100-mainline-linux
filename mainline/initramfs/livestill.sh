# Runs on Sony's system, started by livesnap once live view is up: livestill.sh DIR. Takes one photo with Sony's software while trace.ko records every write to the picture hardware.
# DIR is a RAM disk. Next to it: trace.ko, plug.ko. The photo goes to the memory card like any other. Writes nothing to flash.
snap=$1; wv=${1%/*}
echo "recording a photo"; insmod "$wv/trace.ko"; echo "trace.ko returned $?"
sleep 4 # Sony's software makes the JPEG file and saves it
dmesg > "$snap/dmesg" 2> /dev/null; cat /proc/interrupts > "$snap/interrupts"; cat /proc/mounts > "$snap/mounts"
echo "FINISHED"
insmod "$wv/plug.ko" # reports the cable as in again and does not stay loaded
