#!/usr/bin/env bash
# Short test: scout sticky stun and rifleman sticky on an enemy tank (rcbot_empires_infantry_vehicle_grenades).
# BE rifleman 2 buys a tank in place and holds still in it like a parked player; NF scouts 3-4 and riflemen 5-7
# are put 600 units beside it, twice. Expected: vehicle-grenade start, building-sticky thrown, and
# "vehicle-grenade result" with less hull/armour (stun: more heat) 7.5 s after the throw.
# Usage: [VG_PRE="cvar v;..."] scripts/dev_vehicle_grenade.sh [map]   (timescale 1: grenades)
cd "$(dirname "${BASH_SOURCE[0]}")/.."
bring="rcbotd empires_test_bring 3 2 600;rcbotd empires_test_bring 5 2 600;wait 20;rcbotd empires_test_bring 4 2 600;rcbotd empires_test_bring 6 2 600;rcbotd empires_test_bring 7 2 600;wait 20"
DEV_NO_RECORDER="${DEV_NO_RECORDER-1}" DEV_TIMESCALE=1 DEV_ROSTER="${DEV_ROSTER:-3:1 2:0 2:0 2:1 2:1 2:1}" \
DEV_PRE="sv_cheats 1;rcbot_empires_auto_commander 0;rcbot_empires_vehicle_vf_grace 0;emp_sv_resource_multiplier_be 10;emp_sv_research_complete 1;emp_sv_debug_build_vehicles 1;rcbot_empires_vehicle_debug_buy 1;rcbot_empires_vehicle_debug_team 3;rcbot_empires_test_human_userid 2;rcbot_empires_test_human_hold 1${VG_PRE:+;$VG_PRE}" \
DEV_CMDS="wait 5;waitfor 120 vehicle bought userid=2;wait 10;mark;$bring;$bring;echo VG_DONE;waitfor 5 ^VG_DONE\s*$" \
DEV_UNTIL='^VG_DONE\s*$' DEV_EXPECT='^\[RCBOT2\] vehicle-grenade result ' \
DEV_SHOW="\[RCBOT2\] (vehicle (bought|test-human-hold)|vehicle-grenade|building-sticky|scout-stun|building-action abort|stall-escalate who=vehicle-grenade)|test-bring" \
exec scripts/dev.sh "${1:-emp_crossroads}" 6 8
