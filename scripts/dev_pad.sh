#!/usr/bin/env bash
# Fast check: damaged tank drives onto the own repair pad and refits.
# Commander builds the repair station first (rcbot_empires_commander_first 4,
# instant build). Disable refinery turret sorties and refinery walls to isolate the pad order
# (a wall job made the engineer skip the first pad assignment, 24.11.).
# Use a debug purchase in place and damage the tank right after purchase.
# The real purchase at the factory and the retreat from the front are covered
# by longer runs and dev_check.
# PAD_MEDIUM=1: the Medium Tank instead of the Heavy, 2: Light Tank (NF) / AFV (BE); PAD_TEAM=be: BE instead of NF.
# Usage: scripts/dev_pad.sh [map] [timescale]   (DEV_PRE="cvar 1" is appended to the setup)
cd "$(dirname "${BASH_SOURCE[0]}")/.."
t=2; [[ "${PAD_TEAM:-nf}" == be ]] && t=3
DEV_NO_RECORDER="${DEV_NO_RECORDER-1}" DEV_TIMESCALE="${2:-4}" DEV_ROSTER="$t:1 $t:1 $t:3" \
DEV_PRE="rcbot_empires_vehicle_vf_grace 0;emp_sv_resource_multiplier_be 10;emp_sv_resource_multiplier_nf 10;emp_sv_refinery_multiplier 30;emp_sv_research_complete 1;emp_sv_debug_instant_build 1;rcbot_empires_commander_first 4;rcbot_empires_engineer_turrets 0;rcbot_empires_engineer_deployables 0;emp_sv_debug_build_vehicles 1;rcbot_empires_vehicle_debug_buy 1;rcbot_empires_vehicle_debug_medium ${PAD_MEDIUM:-0};rcbot_empires_vehicles 0${DEV_PRE:+;$DEV_PRE}" \
DEV_CMDS="wait 5;waitfor 200 pad-yaw;wait 5;rcbot_empires_vehicles 1;waitfor 200 vehicle bought;wait 1;rcbotd empires_vehicle_scalehp 0.5 0.1 0.2 0.25 0.25" \
DEV_UNTIL="vehicle (repaired .*refit_sent=1|retreat-timeout|retreat-abort|give-up)" \
DEV_EXPECT='^\[RCBOT2\] vehicle repaired .*refit_sent=1' \
DEV_SHOW="\[RCBOT2\] (vehicle (bought|buy-spot|retreat|pad-|purchase-choice|park-retry|refit-sent|repaired|give-up)|commander-econ (pad-yaw|factory-yaw)|stall-escalate who=vehicle)" \
exec scripts/dev.sh "${1:-emp_crossroads}" 3 12
