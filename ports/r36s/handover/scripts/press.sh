#!/bin/bash
# press.sh "BUTTONS" WAIT NAME: presses buttons (devhub pad syntax; the word START goes through gamedata/pad.txt because the
# virtual pad's Start does not reach SDL), waits, then takes a screenshot NAME.png
export MSYS_NO_PATHCONV=1
DH="python C:/Users/Manuel/DeviceHub/devhub.py"
for b in $1; do
  if [ "$b" = START ]; then timeout 60 $DH run r36s -- 'echo start > /roms/ports/burnout3takedown/gamedata/pad.txt; sleep 2' > /dev/null 2>&1
  else timeout 60 $DH pad r36s --hold 250 $b > /dev/null 2>&1; fi
done
bash "C:/Users/Manuel/AppData/Local/Temp/claude/s/884032211492/scratchpad/shot.sh" ${2:-3} ${3:-shot} | tail -2
