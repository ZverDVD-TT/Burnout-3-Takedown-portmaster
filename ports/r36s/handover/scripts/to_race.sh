#!/bin/bash
# to_race.sh [ENV...]: restarts the port (ARCH env picks build) and drives the menus into a Single Event race
S="C:/Users/Manuel/AppData/Local/Temp/claude/s/884032211492/scratchpad"
export MSYS_NO_PATHCONV=1
DH="python C:/Users/Manuel/DeviceHub/devhub.py"
bash "$S/deploy.sh" nobin B3_SHOT=${SHOT:-30} "$@" | tail -1
timeout 120 $DH run r36s --ro -- 'sleep 45; echo title' | tail -1
p() { bash "$S/press.sh" "$1" ${2:-4} menu > /dev/null; }
p "START" 5; p "a" 6; p "down a" 6; p "a" 6; p "a" 5; p "up a" 8; p "down a" 6; p "a" 5; p "a" 8; [ -n "$PRE_LAST" ] && timeout 60 $DH run r36s -- "$PRE_LAST" > /dev/null; p "a" 30
echo "in race"
