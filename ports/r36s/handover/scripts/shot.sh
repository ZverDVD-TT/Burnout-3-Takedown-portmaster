#!/bin/bash
# Pulls /tmp/b3_shot.ppm from the R36S after waiting N seconds and converts it. Usage: shot.sh WAIT NAME
export MSYS_NO_PATHCONV=1
W=${1:-0}; N=${2:-shot}
DH="python C:/Users/Manuel/DeviceHub/devhub.py"
timeout $((W + 60)) $DH run r36s --ro -- "sleep $W; ls -la --time-style=+%T /tmp/b3_shot.ppm; pgrep -f '^/roms/ports/burnout3takedown/burnout3' >/dev/null && echo running || echo NOT-RUNNING" 2>&1 | tail -2
timeout 120 $DH pull r36s /tmp/b3_shot.ppm "C:/Users/Manuel/b3decomp-staging/$N.ppm" > /dev/null 2>&1
python "C:/Users/Manuel/AppData/Local/Temp/claude/s/884032211492/scratchpad/ppm2png.py" "C:/Users/Manuel/b3decomp-staging/$N.ppm" "C:/Users/Manuel/b3decomp-staging/$N.png"
