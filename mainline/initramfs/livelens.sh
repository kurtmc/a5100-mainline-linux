# Runs on Sony's system, started by livesnap once live view is up: livelens.sh DIR. Keeps what Sony's software and the lens say to each other until somebody has moved the zoom lever, see lenslog.c.
# DIR is a RAM disk, with lenslog and plug.ko next to it. If livestill.sh is there, too, it takes a photo afterwards.
snap=$1; wv=${1%/*}
echo "recording the lens"
chmod 755 "$wv/lenslog"; "$wv/lenslog" "$snap"; echo "lenslog returned $?"
if [ -e "$wv/livestill.sh" ]; then . "$wv/livestill.sh"; exit; fi
echo "FINISHED"
insmod "$wv/plug.ko" # reports the cable as in again and does not stay loaded
