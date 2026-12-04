#!/usr/bin/env bash
# Short test: a bot counted as human asks the NF bot commander for every building with its team-chat word
# (say_team ref, rax, ...), standing in the field beside a free resource point. Every word needs an answer in
# team chat ("build-request result="). Then two renames: rcbotd rename and a changed rcbot_empires_bot_names.
# Usage: scripts/dev_request.sh [map] [timescale]     (the pause between two requests is real time)
#        REQUEST_AT="x y z;..." for another map,
#        REQUEST_WORDS="ref;rax;..." for single words ("targets", "orders", "research", "rec <class part>" too; "menu 3" sends the
#        line of the SquadControl Plus request menu, here barracks), REQUEST_PRE for extra commands before the bots,
#        REQUEST_REAL_ECON=1 for the refusals (not researched, not enough resources).
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
# Crowded ground gives "no room": the places are used in turn.
IFS=';' read -ra places <<<"${REQUEST_AT:-3300 -7000 -150;0 -7000 -150;-3000 -7000 -150;-3000 -7000 -150;0 -9500 -100;-3000 -4500 -150}"
words="${REQUEST_WORDS:-ref;rax;armory;rep pad;vf;rturrets;rwalls;rradar}"
if [[ "${REQUEST_REAL_ECON:-0}" == 1 ]]; then  # small pool, no research: "vf" and the expensive buildings are refused
  econ="emp_sv_resource_multiplier_be 1;emp_sv_resource_multiplier_nf 1;emp_sv_refinery_multiplier 1;emp_sv_research_complete 0;emp_sv_research_multiplier 1;emp_sv_debug_build_vehicles 0"
  export DEV_SERVER_CFG="$econ"
  REQUEST_PRE="$econ${REQUEST_PRE:+;$REQUEST_PRE}"
fi
cmds="rcbot_empires_test_human_userid 4;waitfor 120 commander-entry result=COMPLETE;wait 3"
IFS=';' read -ra list <<<"$words"
n=0
for w in "${list[@]}"; do
  at="${places[n++ % ${#places[@]}]}"
  cmds+=";mark;rcbotd empires_test_botcmd 4 1 setpos $at;"
  # "rec mgturret": stand beside the newest entity of that class first
  if [[ "$w" == rec\ * ]]; then
    cmds+="rcbotd empires_test_bring 4 ${w#rec } 120;"
    w=rec
  fi
  say="say_team $w"
  [[ "$w" == menu\ * ]] && say="sc_requestmenu ${w#menu }"
  cmds+="rcbotd empires_test_botcmd 4 1 $say;waitfor 130 build-request result=(built|rejected|no-|exists|money|not-|expired|research|recycled);wait 10"
done
cmds+=";rcbotd rename 4 Test Renamed;wait 2;rcbotd empires_test_botcmd 4 1 kill;wait 8;rcbot_empires_bot_names Alpha,Bravo,Charlie;wait 14;status;wait 2;echo REQUEST_DONE"
DEV_NO_RECORDER="${DEV_NO_RECORDER-1}" DEV_TIMESCALE="${2:-1}" DEV_ROSTER="2:3 2:3 2:1" \
DEV_PRE="sv_cheats 1;rcbot_empires_vehicles 0;rcbot_empires_engineer_turrets 0${REQUEST_PRE:+;$REQUEST_PRE}" \
DEV_CMDS="$cmds" DEV_UNTIL='^REQUEST_DONE' DEV_EXPECT='^REQUEST_DONE' \
DEV_SHOW='build-request|wished=1|botcmd .*say_team|\(TEAM\)|bot-rename|bot-names changed|Test Renamed|^# ' \
exec scripts/dev.sh "${1:-emp_crossroads}" 3 12
