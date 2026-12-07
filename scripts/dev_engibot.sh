#!/usr/bin/env bash
# Fast check (community request /buildengibot): the NF commander bot (userid 2) enters the CV and
# says /buildengibot; a second NF bot (userid 3, not commander) is refused. Expected: refuse
# not-commander, two buys (pool -100 each), refuse limit, then refuse money (cost raised). ~1 min.
# DEV_ENGIBOT_MODE=build: two EngiBots are bought, then the commander places a barracks; the
# EngiBots (the only engineers) must find it inside the leash and build it (build-assign COMPLETE),
# and report their distance to the CV every 10 s. ~1.5 min.
# DEV_ENGIBOT_MODE=level: buy two, changelevel, expect engibot kick reason=level-reset and no
# EngiBot in status.
# DEV_ENGIBOT_MODE=tickets: buy one EngiBot, verify initial spawn + respawn after kill refund
# tickets (+1 each, net 0), then drop team tickets to 0 and verify the killed EngiBot stays dead
# without inventing tickets. ~1 min.
# DEV_ENGIBOT_MODE=start: rcbot_empires_engibot_start_count 2 clamped by limit 1; NF (has a player)
# gets 1 free EngiBot while BE (empty, wait_for_human_team 1) gets 0, then wait_for_human_team 0
# spawns BE's 1 free EngiBot immediately; both refund their spawn tickets. ~1 min.
# Usage: [DEV_ENGIBOT_MODE=build|level|tickets|start] scripts/dev_engibot.sh [map] [timescale]
cd "$(dirname "${BASH_SOURCE[0]}")/.."
T="rcbotd empires_test_engibot"
ROSTER="2:1 2:1"
EXTRA_PRE=""
EXTRA_SERVER_CFG=""
BOT_COUNT=2
if [[ "${DEV_ENGIBOT_MODE:-}" == build ]]; then
  CMDS="wait 2;rcbotd empires_commander_entry_once;waitfor 180 commander-entry result=COMPLETE;wait 2;$T 2;wait 3;$T 2;wait 20;rcbotd empires_commander_place_barracks"
  UNTIL="build-assign result="
  EXPECT='^\[RCBOT2\] build-assign result=COMPLETE'
elif [[ "${DEV_ENGIBOT_MODE:-}" == level ]]; then
  # Map change: both EngiBots are kicked (level-reset) and gone from status afterwards.
  UNTIL='^ENGIBOT_LEVEL_DONE\s*$'
  CMDS="wait 2;rcbotd empires_commander_entry_once;waitfor 180 commander-entry result=COMPLETE;wait 2;$T 2;wait 3;$T 2;wait 10;mark;changelevel ${1:-emp_streetsoffire};wait 40;status;wait 5;echo ENGIBOT_LEVEL_DONE;waitfor 5 $UNTIL"
  EXPECT='^\[RCBOT2\] engibot kick userid=[0-9]+ reason=level-reset'
elif [[ "${DEV_ENGIBOT_MODE:-}" == tickets ]]; then
  # Free-ticket EngiBot on 2 starting tickets (450 * 0.00445 = 2.0025 via DEV_SERVER_CFG):
  # commander takes 1 (1 left), EngiBot buy + respawn after kill each refund +1 (0->1, net 0),
  # then a 2nd normal bot consumes the last real ticket (0 left) and the killed EngiBot stays dead.
  ROSTER="2:1"
  BOT_COUNT=1
  EXTRA_SERVER_CFG="emp_sv_reinforcement_multiplier_nf 0.00445"
  UNTIL='^ENGIBOT_TICKETS_DONE\s*$'
  CMDS="wait 2;rcbotd empires_commander_entry_once;waitfor 180 commander-entry result=COMPLETE;wait 2;$T 2;waitfor 60 ^\[RCBOT2\] engibot ticket-refund team=2 userid=3 count=1 before=0 after=1;wait 6;mark;rcbotd empires_test_botcmd 3 1 kill;waitfor 60 ^\[RCBOT2\] engibot ticket-refund team=2 userid=3 count=1 before=0 after=1;wait 6;mark;rcbotd addbot 1 2;wait 15;rcbotd empires_test_botcmd 3 1 kill;wait 25;echo ENGIBOT_TICKETS_DONE;waitfor 5 $UNTIL"
  EXPECT='^\[RCBOT2\] engibot report userid=3 team=2 .*alive=0 tickets=0'
elif [[ "${DEV_ENGIBOT_MODE:-}" == start ]]; then
  # Round-start free EngiBots: clamped to limit 1, team-gated under wait_for_human_team 1, immediate for BE under 0.
  ROSTER="2:1"
  BOT_COUNT=1
  EXTRA_PRE=";rcbot_wait_for_human_team 1;rcbot_empires_engibot_limit 1;rcbot_empires_engibot_start_count 2"
  UNTIL='^ENGIBOT_START_DONE\s*$'
  CMDS="waitfor 60 ^\[RCBOT2\] engibot start-spawn team=2 .*start=1/1;waitfor 60 ^\[RCBOT2\] engibot ticket-refund team=2;wait 6;mark;rcbot_wait_for_human_team 0;waitfor 60 ^\[RCBOT2\] engibot start-spawn team=3 .*start=1/1;waitfor 60 ^\[RCBOT2\] engibot ticket-refund team=3;wait 4;echo ENGIBOT_START_DONE;waitfor 5 $UNTIL"
  EXPECT='^\[RCBOT2\] engibot ticket-refund team=3'
else
  CMDS="wait 2;rcbotd addbot 1;rcbotd addbot 3 3;rcbotd empires_commander_entry_once;waitfor 180 commander-entry result=COMPLETE;wait 2;$T 3;wait 2;$T 2;wait 3;$T 2;wait 3;$T 2;wait 40;rcbot_empires_engibot_limit 3;rcbot_empires_engibot_cost 999999;mark;$T 2;waitfor 15 ^\[RCBOT2\] engibot refuse.*reason=money"
  EXPECT='^\[RCBOT2\] engibot refuse.*reason=money'
  UNTIL="$EXPECT"
fi
DEV_NO_RECORDER="${DEV_NO_RECORDER-1}" DEV_TIMESCALE="${2:-4}" DEV_ROSTER="$ROSTER" \
DEV_SERVER_CFG="${DEV_SERVER_CFG:+${DEV_SERVER_CFG};}${EXTRA_SERVER_CFG}" \
DEV_PRE="rcbot_empires_auto_commander 0;rcbot_empires_vehicles 0;rcbot_empires_engineer_turrets 0${EXTRA_PRE}" \
DEV_CMDS="$CMDS" DEV_UNTIL="$UNTIL" DEV_EXPECT="$EXPECT" \
DEV_SHOW="commander-entry result|commander-place|engibot |EngiBot|build-assign result|^ENGIBOT_(LEVEL|TICKETS|START)_DONE" \
exec scripts/dev.sh "${1:-emp_streetsoffire}" "$BOT_COUNT" 6
