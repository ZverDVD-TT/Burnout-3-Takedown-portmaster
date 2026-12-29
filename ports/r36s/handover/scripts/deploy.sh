#!/bin/bash
# deploy.sh [nobin] [VAR=value ...]; ARCH=armhf|aarch64 (default armhf) picks binary + launcher
set -e
export MSYS_NO_PATHCONV=1
DH="python C:/Users/Manuel/DeviceHub/devhub.py"
ST=/c/Users/Manuel/b3decomp-staging
A=${ARCH:-aarch64}
if [ "$A" = armhf ]; then L=test_launch32.sh; else L=test_launch.sh; fi
if [ "$1" != nobin ]; then
  gzip -1 -c $ST/burnout3.$A.new > $ST/b3.gz
  # (13-dic) md5, not size: a silently failed push left an old b3.gz on the device and the size check passed against it,
  # so two builds were "deployed" without the binary ever changing (verified by md5 on the device afterwards)
  LM=$(md5sum $ST/b3.gz | cut -d' ' -f1)
  for try in 1 2 3 4; do
    timeout 900 $DH push r36s "C:/Users/Manuel/b3decomp-staging/b3.gz" /roms/ports/burnout3takedown/b3.gz | tail -1
    RM=$(timeout 60 $DH run r36s --ro -- "md5sum /roms/ports/burnout3takedown/b3.gz 2>/dev/null | cut -d' ' -f1" | tr -dc 'a-f0-9')
    [ "$RM" = "$LM" ] && { echo "push ok ($LM)"; break; }
    echo "push incomplete (remote=$RM local=$LM), retry $try"; timeout 60 $DH run r36s -- "rm -f /roms/ports/burnout3takedown/b3.gz /roms/ports/burnout3takedown/b3.gz.devhub-part" > /dev/null
    [ $try = 4 ] && { echo "PUSH FAILED"; exit 1; }
  done
else
  shift
fi
ENVS="$*"
timeout 90 $DH run r36s -- "pkill -9 -f '^/roms/ports/burnout3takedown/burnout3' ; sleep 1; cd /roms/ports/burnout3takedown && if [ -f b3.gz ]; then gunzip -c b3.gz > burnout3.$A.tmp && mv burnout3.$A.tmp burnout3.$A && chmod +x burnout3.$A && rm b3.gz; fi; cd /roms/ports && env $ENVS setsid nohup ./burnout3takedown/$L > /tmp/b3decomp.out 2>&1 < /dev/null & sleep 1; echo launched" | tail -2
