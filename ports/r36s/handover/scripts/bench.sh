#!/bin/bash
# bench.sh NAME [ENV...]: race, wait 10 s, then 4 FPS windows (5 s each) + SWAPSTAT + a screenshot with the fps overlay -> NAME.png
S="C:/Users/Manuel/AppData/Local/Temp/claude/s/884032211492/scratchpad"
export MSYS_NO_PATHCONV=1
DH="python C:/Users/Manuel/DeviceHub/devhub.py"
N=$1; shift
$DH renew r36s > /dev/null 2>&1
SHOT=60 ARCH=${ARCH:-aarch64} bash "$S/to_race.sh" B3_FPSLOG=1 B3_HUDFPS=1 "$@" | tail -1
( timeout 60 $DH pad r36s --hold 34000 a > /dev/null 2>&1 & )
timeout 120 $DH run r36s --ro -- 'L=/roms/ports/burnout3takedown/log.txt; n0=$(grep -a -c "FPS:" $L); sleep 31; grep -a "FPS:" $L | tail -n +$((n0+3)) | head -4 | sed "s/.*FPS: \([0-9.]*\).*/\1/" | tr "\n" " "; echo; grep -a "SWAPSTAT" $L | tail -2' | grep -v Shell
bash "$S/shot.sh" 0 "$N" | tail -1
sleep 3
