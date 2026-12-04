#!/usr/bin/env bash
# Short test at 1x: one bot on foot crosses unfinished engineer walls (fresh = 58 high, jumpable by a crouch jump).
# Usage: scripts/dev_wallwalk.sh [walls] [spacing] [lift] [yaw_step] [map] [nf|be]
#   walls     pieces behind each other along the walk (default 1)
#   spacing   distance between them; below 30 they stand in each other (default 40);
#             negative = a chain side by side, all lifted (3 -240 80: finished-like wall, the bot has to go round)
#   lift      the last one stands this much higher, as if built further (> 8: the bot has to go round)
#   yaw_step  each further piece is turned by this many degrees (crossed walls)
# "wall-walk passed over=1" = jumped over, over=0 = went round; "timeout" after 25 s.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
roster="2:1"
[[ "${6:-nf}" == be ]] && roster="3:1"
DEV_NO_RECORDER="${DEV_NO_RECORDER:-1}" DEV_TIMESCALE=1 DEV_ROSTER="$roster" \
DEV_PRE="sv_cheats 1;rcbot_empires_vehicles 0;rcbot_empires_auto_commander 0${DEV_PRE:+;$DEV_PRE}" \
DEV_CMDS="wait 8;rcbotd empires_test_wall_walk 2 ${1:-1} ${2:-40} ${3:-0} ${4:-0}" \
DEV_UNTIL='^\[RCBOT2\] wall-walk (passed|timeout)' DEV_EXPECT="${DEV_EXPECT:-^\[RCBOT2\] wall-walk passed}" \
DEV_FAIL='wall-walk no-spot|wall-walk timeout' \
DEV_SHOW="${DEV_SHOW:-wall-walk|wall-crouch-jump|navmesh-stuck}" \
exec scripts/dev.sh "${5:-emp_crossroads}" 1 2
