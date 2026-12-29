# nav_ctl.sh: from a fresh start to Settings > Controllers (row 1 selected), one press at a time
S=C:/Users/Manuel/AppData/Local/Temp/claude/s/884032211492/scratchpad
p() { bash $S/press.sh "$1" ${2:-2} c > /dev/null; }
p START 8; p a 8; p a 10; p a 12
p down 2; p down 2; p down 2; p down 2; p a 14
p down 2; p down 2; p down 2; p down 2; p a 8
p down 2; p down 2; p a 8
bash $S/shot.sh 0 nav | tail -1
