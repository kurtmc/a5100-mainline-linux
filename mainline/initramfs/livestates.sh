# Runs on Sony's system, started by livesnap once live view is up: livestates.sh DIR. Keeps what Sony's software and the power chip say about the flash while somebody lets it pop up, see statelog.c.
# DIR is a RAM disk, with statelog and plug.ko next to it. The three photos go to the memory card like any other. Writes nothing to flash.
snap=$1; wv=${1%/*}
echo "recording the states"
chmod 755 "$wv/statelog"; "$wv/statelog" "$snap"; echo "statelog returned $?"
echo "FINISHED"
insmod "$wv/plug.ko" # reports the cable as in again and does not stay loaded
