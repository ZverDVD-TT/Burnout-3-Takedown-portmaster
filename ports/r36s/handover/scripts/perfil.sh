# perfil.sh NAME [ENV...]: race, 20 s CPU profile while accelerating, pulls the samples, per-thread summary
S=C:/Users/Manuel/AppData/Local/Temp/claude/s/884032211492/scratchpad; export MSYS_NO_PATHCONV=1; DH="python C:/Users/Manuel/DeviceHub/devhub.py"
N=$1; shift
$DH renew r36s | tail -1
SHOT=0 ARCH=aarch64 bash $S/to_race.sh B3_FPSLOG=1 "$@" | tail -1
( timeout 60 $DH pad r36s --hold 34000 a > /dev/null 2>&1 & )
timeout 120 $DH run r36s -- 'sleep 4; touch /roms/ports/burnout3takedown/gamedata/prof.on; sleep 26; ls -la /tmp/prof_samples.txt; L=/roms/ports/burnout3takedown/log.txt; grep -a "FPS:" $L | tail -4 | sed "s/.*FPS: \([0-9.]*\).*/\1/" | tr "\n" " "; echo; grep -a "GLHILO/5s" $L | tail -2; cat /sys/class/thermal/thermal_zone0/temp /sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq' 2>&1 | grep -v Shell
timeout 120 $DH pull r36s /tmp/prof_samples.txt $S/prof_$N.txt 2>&1 | tail -1; timeout 120 $DH pull r36s /tmp/prof_maps.txt $S/maps_$N.txt > /dev/null 2>&1
python $S/prof_lr.py $S/prof_$N.txt $S/syms_now.txt
