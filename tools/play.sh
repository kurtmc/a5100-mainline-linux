#!/usr/bin/env bash
# The only way to run a hardware script on the camera: play.sh SCRIPT. It stops here if check_script.py refuses the script.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); cam="python3 -I $p/tools/camsh.py"; name=$(basename "$1")
python3 "$p/tools/check_script.py" "$1"
timeout 20 $cam push "$p/build/play" /tmp/play; timeout 20 $cam push "$1" "/tmp/$name"
timeout "${2:-60}" $cam run "chmod +x /tmp/play; /tmp/play /tmp/$name"
