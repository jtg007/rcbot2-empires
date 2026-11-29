#!/usr/bin/env bash
# Automated bot quality test suite for RCBot2-Empires.
# Runs targeted behaviour checks and real-economy 1x matches, then audits each run
# with scripts/dev_quality_audit.py so regressions and gameplay bugs surface without
# manual human playtesting.
#
# Usage:
#   scripts/dev_quality.sh --audit RUN_DIR           # audit an existing run (no server)
#   scripts/dev_quality.sh --compare BASE NEW        # A/B diff between two runs
#   scripts/dev_quality.sh fast                      # ~2-3 min: dev_check + gate + escort + 2v2 skirmish
#   scripts/dev_quality.sh match [map] [minutes]     # 10-bot 1x real-econ match + audit (default emp_canyon 10)
#   scripts/dev_quality.sh full [minutes]            # unattended: fast + 3 real-econ matches (crossroads, palmbay, canyon)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
cd "$ROOT"

usage() {
  sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'
  exit 2
}

[[ $# -ge 1 ]] || usage

case "$1" in
  --audit)
    [[ $# -ge 2 ]] || usage
    shift
    exec python3 -I "$ROOT/scripts/dev_quality_audit.py" "$@"
    ;;
  --compare)
    [[ $# -eq 3 ]] || usage
    exec python3 -I "$ROOT/scripts/dev_quality_audit.py" --compare "$2" "$3"
    ;;
esac

MODE="$1"
shift || true

run_fast() {
  local fail=0
  echo "=== [1/4] Regression suite (dev_check.sh: 50 unit tests + 5 core scenarios) ==="
  if scripts/dev_check.sh; then
    echo "PASS dev_check"
  else
    echo "FAIL dev_check"
    fail=1
  fi

  echo "=== [2/4] Two-tank gate column check (dev_gate.sh east 2) ==="
  local gate_out
  gate_out="$(scripts/dev_gate.sh east 2 2>&1)" || fail=1
  printf '%s\n' "$gate_out"
  if grep -qE 'give-ups=[1-9]|passed=[01]\b' <<<"$gate_out"; then
    echo "FAIL dev_gate (tank failed gate pass or gave up)"
    fail=1
  else
    echo "PASS dev_gate"
  fi

  echo "=== [3/4] Refinery escort placement check (emp_canyon, 4x) ==="
  local esc_out esc_run
  esc_out="$(DEV_SKIP_BUILD=1 DEV_NO_RECORDER=1 DEV_TIMESCALE=4 DEV_ROSTER="2:3 2:3 2:3 3:3" \
    DEV_PRE="emp_sv_resource_multiplier_be 10;emp_sv_resource_multiplier_nf 10;emp_sv_refinery_multiplier 30;emp_sv_research_complete 1;emp_sv_commander_freeze_time 0" \
    DEV_UNTIL="commander-econ assign building=[0-9]+ class=emp_building_refinery" \
    DEV_EXPECT="commander-econ assign building=[0-9]+ class=emp_building_refinery" \
    DEV_SHOW="commander-econ (escort|refinery-site|assign building=.*refinery)" \
    scripts/dev.sh emp_canyon 4 6 2>&1)" || fail=1
  printf '%s\n' "$esc_out" | grep -E 'Run:|assign building=.*refinery|Run result' || true
  esc_run="$(sed -nE 's/^== Run: .*\((.*)\)$/\1/p' <<<"$esc_out" | head -n 1)"
  if [[ -n "$esc_run" ]]; then
    python3 -I "$ROOT/scripts/dev_quality_audit.py" --short "$esc_run" || fail=1
  fi

  echo "=== [4/4] Ordered infantry 2v2 skirmish check (emp_crossroads, 1x) ==="
  local sk_out sk_run
  sk_out="$(DEV_SKIP_BUILD=1 DEV_NO_RECORDER=1 DEV_TIMESCALE=1 DEV_ROSTER="2:1 2:1 3:1 3:1" \
    DEV_PRE="sv_cheats 1;rcbot_empires_auto_commander 0;rcbot_empires_vehicles 0;emp_sv_respawn_penalty 10" \
    DEV_CMDS="wait 8;rcbotd empires_test_botcmd 2 1 setpos 0 -1000 -220;rcbotd empires_test_botcmd 3 1 setpos 120 -1000 -220;rcbotd empires_test_botcmd 4 1 setpos 0 200 -220;rcbotd empires_test_botcmd 5 1 setpos 120 200 -220;wait 1;rcbotd empires_test_commander_move bot 2 0 1200 -220;rcbotd empires_test_commander_move bot 3 120 1200 -220;rcbotd empires_test_commander_move bot 4 0 -1600 -220;rcbotd empires_test_commander_move bot 5 120 -1600 -220" \
    DEV_UNTIL="skirmish resume-order" \
    DEV_EXPECT="skirmish pause-order" \
    DEV_SHOW="skirmish (pause-order|resume-order)|killed " \
    scripts/dev.sh emp_crossroads 4 2 2>&1)" || fail=1
  printf '%s\n' "$sk_out" | grep -E 'Run:|pause-order|resume-order|Run result' || true
  sk_run="$(sed -nE 's/^== Run: .*\((.*)\)$/\1/p' <<<"$sk_out" | head -n 1)"
  if [[ -n "$sk_run" ]]; then
    python3 -I "$ROOT/scripts/dev_quality_audit.py" --short "$sk_run" || fail=1
  fi
  return "$fail"
}

run_match() {
  local map="${1:-emp_canyon}"
  local mins="${2:-10}"
  local out run_dir status=0
  out="$(mktemp)"
  trap 'rm -f "$out"' RETURN
  echo "=== Match: $map (10 bots, ${mins}m, 1x, real economy) ==="
  DEV_REAL_ECON=1 scripts/dev_team_match.sh "$map" "$mins" 2>&1 | tee "$out" || status=$?
  run_dir="$(sed -nE 's/^== Run: .*\((.*)\)$/\1/p' "$out" | head -n 1)"
  if [[ -n "$run_dir" && -f "$run_dir/server.log" ]]; then
    python3 -I "$ROOT/scripts/dev_quality_audit.py" "$run_dir" || status=1
  else
    status=1
  fi
  return "$status"
}

case "$MODE" in
  fast)
    run_fast
    ;;
  match)
    run_match "${1:-emp_canyon}" "${2:-10}"
    ;;
  full)
    mins="${1:-10}"
    report="/tmp/rcbot2-quality-$(date +%Y%m%d-%H%M%S).txt"
    overall=0
    {
      echo "# RCBot2-Empires Full Quality Report ($(date -Iseconds))"
      run_fast || overall=1
      for map in emp_crossroads emp_palmbay emp_canyon; do
        run_match "$map" "$mins" || overall=1
      done
      echo "=== Overall status: $([[ $overall == 0 ]] && echo PASS || echo FAIL) ==="
    } 2>&1 | tee "$report"
    echo "Report saved: $report"
    exit "$overall"
    ;;
  *)
    usage
    ;;
esac
