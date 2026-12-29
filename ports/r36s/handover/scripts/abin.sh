# abin.sh SWITCHFILE (ON = file absent) [ENV...]: one race; the switch file (in gamedata) is toggled every 10 s (absent / present) x 8; prints fps and GL CPU per phase
S=C:/Users/Manuel/AppData/Local/Temp/claude/s/884032211492/scratchpad; export MSYS_NO_PATHCONV=1; DH="python C:/Users/Manuel/DeviceHub/devhub.py"
F=$1; shift
$DH renew r36s | tail -1
timeout 300 $DH push r36s C:/Users/Manuel/b3decomp-staging/burnout3.aarch64.new /roms/ports/burnout3takedown/burnout3.aarch64 2>&1 | tail -1
timeout 60 $DH run r36s -- "rm -f /roms/ports/burnout3takedown/gamedata/$F" > /dev/null 2>&1
SHOT=0 ARCH=aarch64 bash $S/to_race.sh B3_FPSLOG=1 B3_GHPERF=1 "$@" | tail -1
( for k in 1 2 3 4; do timeout 60 $DH pad r36s --hold 30000 a > /dev/null 2>&1; done & )
timeout 200 $DH run r36s -- "G=/roms/ports/burnout3takedown/gamedata/$F; L=/roms/ports/burnout3takedown/log.txt; sleep 8
for i in 1 2 3 4 5 6 7 8; do if [ \$((i % 2)) = 1 ]; then rm -f \$G; ph=ON; else touch \$G; ph=OFF; fi; sleep 11
  f=\$(grep -a 'FPS:' \$L | tail -1 | sed 's/.*FPS: \([0-9.]*\).*/\1/'); c=\$(grep -a 'GHPERF/5s' \$L | tail -1 | sed 's/.*GL thread CPU \([0-9]*\) ms.*/\1/'); d=\$(grep -a 'GHPERF/5s' \$L | tail -1 | sed 's/.*DrawBuffers=\([0-9]*ms\/[0-9]*\).*/\1/'); echo \"\$ph fps=\$f glcpu=\$c draws=\$d\"; done; rm -f \$G" 2>&1 | grep -v Shell
