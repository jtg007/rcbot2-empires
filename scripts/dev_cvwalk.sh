#!/usr/bin/env bash
# Short test at 1x: the bot Commander drives its vehicle once, then four bots on foot are sent straight
# through it, one from each side.
# Usage: scripts/dev_cvwalk.sh [nf|be]   (emp_crossroads)
# Wanted: 4x "commander-move result=COMPLETE", no "navmesh-stuck-trace … hit=emp_*_commander".
# The drive matters: only afterwards do the engine's bounds of the NF vehicle start 64 above the ground.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
if [[ "${1:-nf}" == be ]]; then t=3 x=832 y=13024; else t=2 x=-592 y=-13036; fi
z=-220 w=$((x - 500)) e=$((x + 500)) s=$((y - 550)) n=$((y + 550))
cmds="waitfor 60 ^\[RCBOT2\] cv-drive arrived;wait 6"
from=("$w $y" "$e $y" "$x $s" "$x $n") to=("$e $y" "$w $y" "$x $n" "$x $s")
for i in 0 1 2 3; do cmds+=";rcbotd empires_test_botcmd $((i + 3)) 1 setpos ${from[i]} $z"; done
cmds+=";wait 1;mark"
for i in 0 1 2 3; do cmds+=";rcbotd empires_test_commander_move bot $((i + 3)) ${to[i]} $z"; done
DEV_NO_RECORDER="${DEV_NO_RECORDER:-1}" DEV_TIMESCALE=1 DEV_ROSTER="$t:3 $t:1 $t:1 $t:1 $t:1" \
DEV_PRE="sv_cheats 1;rcbot_empires_vehicles 0${DEV_PRE:+;$DEV_PRE}" \
DEV_CMDS="$cmds;wait 25;echo CV_WALK_DONE;waitfor 5 ^CV_WALK_DONE\s*$" \
DEV_UNTIL='^CV_WALK_DONE\s*$' DEV_EXPECT="${DEV_EXPECT:-commander-move result=COMPLETE}" \
DEV_SHOW="${DEV_SHOW:-cv-drive|commander-move|building=emp_.*commander|navmesh-stuck|embedded|door-closed}" \
exec scripts/dev.sh emp_crossroads 5 3
