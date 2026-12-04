#!/usr/bin/env bash
# Short test: soldiers without a weapon against a tank (bot_empires_anti_vehicle.cpp). BE rifleman 2 buys a tank in
# place and holds still in it like a parked player. NF engineer 3 is put 800 units in front of its gun (wall) and NF
# scout 5 (stun used up by then, shotgun) 700 beside
# it (cover). Then the tank is destroyed: the wall is taken down.
# Expected: "anti-vehicle wall", "deploy wall-point", "anti-vehicle turret", "refinery-turret placed type=ml",
# "anti-vehicle cover ... found=1", "anti-vehicle recycle-wall(s)" and "wall-gone".
# AV_TURRET=1: instead NF commander bot 5 places the armory that engineer 4 asks for 1900 units from the tank and engineer 3, whose turret slot
# is used by an MG turret at home, stands beside it: "anti-vehicle recycle-turret", then the ML turret. Engineer 4
# asks for "targets" and gets the tank marked.
# Usage: [AV_PRE="cvar v;..."] scripts/dev_anti_vehicle.sh [map]   (timescale 1)
cd "$(dirname "${BASH_SOURCE[0]}")/.."
cmds="wait 5;waitfor 120 vehicle bought userid=2;wait 10;mark"
cmds+=";rcbotd empires_test_bring 3 2 800 front;wait 30"
cmds+=";rcbotd empires_test_bring 5 2 700;wait 20;rcbotd empires_test_bring 5 2 1400 front;wait 20"
cmds+=";rcbotd empires_test_botcmd 2 1 kill;waitfor 90 anti-vehicle wall-(gone|kept);wait 2;echo AV_DONE"
if [[ "${AV_TURRET:-0}" == 1 ]]; then
  # The commander seat only after the purchase: the only BE bot would take it.
  cmds="wait 5;waitfor 120 vehicle bought userid=2;waitfor 90 refinery-turret complete userid=3;rcbot_empires_commander_engineer 0;rcbot_empires_auto_commander 1;waitfor 120 commander-entry result=COMPLETE;wait 3;mark"
  cmds+=";rcbotd empires_test_botcmd 4 1 god;rcbot_empires_test_human_userid 4;rcbotd empires_test_bring 4 2 ${AV_TURRET_DIST:-1900};rcbotd empires_test_botcmd 4 1 say_team armory;rcbot_empires_test_human_userid 2"
  cmds+=";waitfor 130 build-request result=;wait 7;rcbotd empires_test_bring 4 2 1300;wait 3"
  cmds+=";rcbot_empires_test_human_userid 4;rcbotd empires_test_botcmd 4 1 say_team targets;rcbot_empires_test_human_userid 2;waitfor 60 kind=Targets"
  # Commander off and engineer 3 respawned: no building job keeps him from the turret.
  cmds+=";wait 2;rcbot_empires_auto_commander 0;rcbotd empires_test_botcmd 3 1 kill;wait 8;rcbotd empires_test_bring 3 2 ${AV_TURRET_DIST:-1900}"
  cmds+=";waitfor 60 anti-vehicle turret;waitfor 90 refinery-turret (complete|unfinished|failed);wait 2;echo AV_DONE"
fi
DEV_NO_RECORDER="${DEV_NO_RECORDER-1}" DEV_TIMESCALE=1 DEV_ROSTER="${DEV_ROSTER:-3:1 2:3 2:3 2:0}" \
DEV_PRE="sv_cheats 1;rcbot_empires_auto_commander 0;rcbot_empires_vehicle_vf_grace 0;emp_sv_resource_multiplier_be 10;emp_sv_resource_multiplier_nf 10;emp_sv_research_complete 1;emp_sv_debug_build_vehicles 1;rcbot_empires_vehicle_debug_buy 1;rcbot_empires_vehicle_debug_team 3;rcbot_empires_test_human_userid 2;rcbot_empires_test_human_hold 1;rcbot_empires_engineer_deployables 0;rcbot_empires_infantry_vehicle_grenades 0${AV_PRE:+;$AV_PRE}" \
DEV_CMDS="$cmds" DEV_UNTIL='^AV_DONE\s*$' DEV_EXPECT='^AV_DONE' \
DEV_SHOW='build-request|commander_build|commander-build submit|anti-vehicle|deploy (wall|end|done|built|miss|click)|refinery-turret (place|placed|failed|complete|end)|cover (start|end|none)|stall-escalate|test-bring|vehicle bought' \
exec scripts/dev.sh "${1:-emp_crossroads}" 4 8
