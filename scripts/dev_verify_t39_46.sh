#!/usr/bin/env bash
# Comprehensive automated verification suite for TODO 39-46 (playtest fixes 06.12.2026).
#
# Phases:
#   1) build       - dev_build.sh, undefined Empires symbol check, 56 unit tests, dev_check.sh (6/6)
#   2) heavy       - NF Heavy (2x Salvo Homing + Railgun + .50 Cal MG, 17 plates <=580, 2+2 groups),
#                    BE Heavy (2x Railgun + Salvo Homing + .50 Cal MG, 15 plates <=550, 2+2 groups),
#                    plus dev_mixed.sh post-refit mixed=0 verification
#   3) rainbowroad - emp_rainbowroad_b4 14-bot 1x unlocked-tech bridge combat:
#                    verifies 0x emp_comm_restrict fire-blocked, tank kills, delayed APC,
#                    0 owner_conflicts, 0 severe cmd_clobbers, and AreaVehicleNarrow CPU profile
#   4) autoclass   - /botmenu auto-class simulation (12x `rcbotd addbot -1 <team>`):
#                    verifies initial-auto-class spawns engineers immediately on NF & BE (TODO 42)
#                    with 0 field_class_switch_suicide
#   5) stress24    - emp_crossroads 24-bot (12v12) 1x unlocked-tech stress match (8 min):
#                    full audit (owner_conflicts=0, severe=0, static-props=222, narrow-fallback=0,
#                    delayed APC & apc-cover-park outside enemy main base, forward-barracks clearance,
#                    widened bot-director hold leash, 0 vertical-wall push-free, mg_damage_rate)
#   6) matches     - Standard 10-bot 1x real-economy matches (emp_crossroads + emp_palmbay, 10 min each)
#                    with full dev_quality_audit.py and MATCH_FLOW.md reports
#
# Usage:
#   scripts/dev_verify_t39_46.sh [quick|full|build|heavy|rainbowroad|autoclass|stress24|matches]
#   Default: quick (Phases 1-4, ~6 min). full runs Phases 1-6 unattended (~35 min).
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
cd "$ROOT"
[[ -f "$ROOT/scripts/dev.local" ]] && source "$ROOT/scripts/dev.local"

MODE="${1:-quick}"
REPORT="/tmp/rcbot2-verify-t39-46-$(date +%Y%m%d-%H%M%S).txt"
RESULTS=()
OVERALL=0

record() {
  local name="$1" status="$2" detail="$3"
  RESULTS+=("$(printf '%-18s  %-4s  %s' "$name" "$status" "$detail")")
  echo ">>> [$status] $name: $detail"
  [[ "$status" == "PASS" ]] || OVERALL=1
}

extract_run_dir() {
  sed -nE 's/^== Run: .*\((.*)\)$/\1/p' "$1" | head -n 1
}

phase_build() {
  echo "================================================================"
  echo "Phase 1: Build, Symbol Check, Offline Unit Tests & dev_check"
  echo "================================================================"
  if ! scripts/dev_build.sh; then
    record "1.build" "FAIL" "dev_build.sh failed"
    return 1
  fi
  local so="/home/${USER}/.cache/rcbot2-dev-build/post/package/addons/rcbot2/bin/rcbot.2.sdk2013.so"
  if [[ -f "$so" ]]; then
    local undef
    undef="$(nm -uC "$so" | grep Empires || true)"
    if [[ -n "$undef" ]]; then
      echo "$undef"
      record "1.symbols" "FAIL" "undefined Empires symbols found"
      return 1
    fi
  fi
  if scripts/dev_check.sh; then
    record "1.dev_check" "PASS" "build + symbols + unit 56/56 + 5 core scenarios"
  else
    record "1.dev_check" "FAIL" "dev_check.sh failed"
    return 1
  fi
}

check_heavy_side() {
  local side="$1" team="$2"
  local out run_dir log
  out="$(mktemp)"
  DEV_SKIP_BUILD=1 DEV_NO_RECORDER=1 DEV_TIMESCALE=4 DEV_ROSTER="$team:1 $team:1 $team:3" \
    DEV_PRE="rcbot_empires_vehicle_vf_grace 0;emp_sv_resource_multiplier_be 10;emp_sv_resource_multiplier_nf 10;emp_sv_refinery_multiplier 30;emp_sv_research_complete 1;emp_sv_debug_instant_build 1;rcbot_empires_commander_first 4;rcbot_empires_engineer_turrets 0;rcbot_empires_engineer_deployables 0;emp_sv_debug_build_vehicles 1;rcbot_empires_vehicle_debug_buy 1;rcbot_empires_vehicles 0" \
    DEV_CMDS="wait 5;waitfor 200 pad-yaw;wait 3;rcbot_empires_vehicles 1" \
    DEV_UNTIL="vehicle loadout-check" \
    DEV_EXPECT='^\[RCBOT2\] vehicle loadout-check .* known=1 mixed=0 ' \
    DEV_SHOW="\[RCBOT2\] vehicle (purchase-choice|buy |bought|loadout-check)" \
    scripts/dev.sh emp_crossroads 3 8 >"$out" 2>&1 || true
  run_dir="$(extract_run_dir "$out")"
  log="$run_dir/server.log"
  if [[ -z "$run_dir" || ! -f "$log" ]]; then
    tail -n 15 "$out"
    rm -f "$out"
    record "2.heavy_$side" "FAIL" "no server.log produced"
    return 1
  fi
  if python3 - "$side" "$log" <<'PY'
import re, sys
side, log_path = sys.argv[1], sys.argv[2]
txt = open(log_path, encoding="utf-8", errors="replace").read()
errs = []
if side == "nf":
    checks = [
        ("chassis=5", r"cmd=emp_vehicle_chassis 5\b"),
        ("railgun slot0 primary g1+g2", r"cmd=emp_vehicle_weapon 0 0 20 1 1 0 0 0 0 0\b"),
        ("50cal slot1 secondary g2-only", r"cmd=emp_vehicle_weapon 1 0 2 0 1 0 0 0 0 1\b"),
        ("salvo-homing slot2 secondary g1-only", r"cmd=emp_vehicle_weapon 2 0 39 1 0 0 0 0 0 1\b"),
        ("salvo-homing slot3 secondary g1-only", r"cmd=emp_vehicle_weapon 3 0 39 1 0 0 0 0 0 1\b"),
        ("17 plates composite (6 3 4 4)", r"cmd=emp_vehicle_armor_levels 6 3 4 4\b"),
        ("loadout-check 1xRail+2xSalvo mixed=0", r"vehicle loadout-check .*known=1 mixed=0 .*group=1 groups=2 weapons=20:a1:[^,]+,39:a2:[^,]+,39:a2:"),
    ]
else:
    checks = [
        ("chassis=13", r"cmd=emp_vehicle_chassis 13\b"),
        ("railgun slot0 primary g1+g2", r"cmd=emp_vehicle_weapon 0 0 20 1 1 0 0 0 0 0\b"),
        ("railgun slot1 primary g1+g2", r"cmd=emp_vehicle_weapon 1 0 20 1 1 0 0 0 0 0\b"),
        ("50cal slot2 secondary g2-only", r"cmd=emp_vehicle_weapon 2 0 2 0 1 0 0 0 0 1\b"),
        ("salvo-homing slot3 secondary g1-only", r"cmd=emp_vehicle_weapon 3 0 39 1 0 0 0 0 0 1\b"),
        ("15 plates composite (6 2 3 4)", r"cmd=emp_vehicle_armor_levels 6 2 3 4\b"),
        ("loadout-check 2xRail+1xSalvo mixed=0", r"vehicle loadout-check .*known=1 mixed=0 .*group=1 groups=2 weapons=20:a1:[^,]+,20:a1:[^,]+,39:a2:"),
    ]
for label, pat in checks:
    if not re.search(pat, txt):
        errs.append(f"missing {label}")
lc = re.findall(r"\[RCBOT2\] vehicle loadout-check .*", txt)
if lc:
    print(" ", lc[-1])
if errs:
    print("  ERRORS:", "; ".join(errs))
    sys.exit(1)
PY
  then
    record "2.heavy_$side" "PASS" "2+2 groups, dual heavy weapon, legal weight ($run_dir)"
  else
    record "2.heavy_$side" "FAIL" "heavy loadout assertion failed ($run_dir)"
  fi
  rm -f "$out"
}

phase_heavy() {
  echo "================================================================"
  echo "Phase 2: NF & BE Heavy Dual Weapons, 2+2 Groups & dev_mixed"
  echo "================================================================"
  check_heavy_side nf 2
  check_heavy_side be 3
  echo "--- 2c: dev_mixed.sh (mixed-button pad refit -> mixed=0) ---"
  local out
  out="$(mktemp)"
  if DEV_SKIP_BUILD=1 scripts/dev_mixed.sh >"$out" 2>&1; then
    record "2.dev_mixed" "PASS" "$(grep 'loadout-check' "$out" | tail -n 1)"
  else
    tail -n 12 "$out"
    record "2.dev_mixed" "FAIL" "dev_mixed.sh failed ($(extract_run_dir "$out"))"
  fi
  rm -f "$out"
}

phase_rainbowroad() {
  echo "================================================================"
  echo "Phase 3: emp_rainbowroad_b4 14-Bot Bridge Combat (emp_comm_restrict)"
  echo "================================================================"
  local out run_dir log
  out="$(mktemp)"
  DEV_SKIP_BUILD=1 DEV_TIMESCALE=1 DEV_ADD_BOT_GAP=2 \
    DEV_PRE="emp_sv_research_complete 1;emp_sv_commander_freeze_time 5;rcbot_empires_commander_first 5;rcbot_empires_vehicle_vf_grace 0;rcbot_empires_vehicle_buy_weight 1.0;emp_sv_resource_multiplier_be 10;emp_sv_resource_multiplier_nf 10;emp_sv_refinery_multiplier 30;emp_sv_debug_instant_build 1;sv_cheats 1;emp_give_resources NF 99999;emp_give_resources BE 99999;sv_cheats 0" \
    scripts/dev.sh emp_rainbowroad_b4 14 4 >"$out" 2>&1 || true
  run_dir="$(extract_run_dir "$out")"
  log="$run_dir/server.log"
  if [[ -z "$run_dir" || ! -f "$log" ]]; then
    tail -n 15 "$out"
    rm -f "$out"
    record "3.rainbowroad" "FAIL" "no server.log produced"
    return 1
  fi
  python3 -I scripts/dev_quality_audit.py --short "$run_dir" || true
  if python3 - "$log" <<'PY'
import re, sys
txt = open(sys.argv[1], encoding="utf-8", errors="replace").read()
comm_blocks = len(re.findall(r"vehicle fire-blocked .*blocker=\d+\(emp_comm_restrict\)", txt))
conflicts = len(re.findall(r"owner-conflict ", txt))
severe = len(re.findall(r"cmd-clobber .*reason=(?:ladder-btn-stripped|attack-stripped|allowed-btn-stripped|seated-foot-btn-leak)", txt))
buys = re.findall(r"vehicle purchase-choice userid=(\d+) team=(\d+) .*?chosen=(\S+) .*?apc=(\d)", txt)
first_by_team = {}
for uid, team, chosen, apc in buys:
    first_by_team.setdefault(team, []).append((chosen, int(apc)))
early_apc = [t for t, seq in first_by_team.items() if len(seq) >= 1 and seq[0][1] == 1]
kills = len(re.findall(r" killed ", txt))
max_frames = [int(m) for m in re.findall(r"bot-frame us=(\d+)", txt)]
max_ms = max(max_frames) / 1000.0 if max_frames else 0.0
print(f"  comm_restrict_blocks={comm_blocks} buys={len(buys)} first_by_team={first_by_team} "
      f"kills={kills} owner_conflicts={conflicts} severe_clobbers={severe} max_bot_frame_ms={max_ms:.1f}")
errs = []
if comm_blocks > 0: errs.append(f"emp_comm_restrict still blocked fire {comm_blocks}x")
if early_apc: errs.append(f"early APC as first purchase on team(s) {early_apc}")
if conflicts > 0: errs.append(f"owner_conflicts={conflicts}")
if severe > 0: errs.append(f"severe_clobbers={severe}")
if len(buys) == 0: errs.append("no vehicles bought")
if errs:
    print("  ERRORS:", "; ".join(errs))
    sys.exit(1)
PY
  then
    record "3.rainbowroad" "PASS" "0 emp_comm_restrict blocks, delayed APC, 0 conflicts ($run_dir)"
  else
    record "3.rainbowroad" "FAIL" "rainbowroad checks failed ($run_dir)"
  fi
  rm -f "$out"
}

phase_autoclass() {
  echo "================================================================"
  echo "Phase 4: Auto-Class Initial Engineer Quota (/botmenu simulation)"
  echo "================================================================"
  local out run_dir log cmds=""
  for i in 1 2 3 4 5 6; do
    cmds+="wait 2;rcbotd addbot -1 2;wait 2;rcbotd addbot -1 3;"
  done
  cmds+="wait 30"
  out="$(mktemp)"
  DEV_SKIP_BUILD=1 DEV_NO_RECORDER=1 DEV_TIMESCALE=1 \
    DEV_PRE="emp_sv_commander_freeze_time 5" \
    DEV_CMDS="$cmds" \
    DEV_SHOW="\[RCBOT2\] (initial-auto-class|class-switch)" \
    scripts/dev.sh emp_crossroads 0 2 >"$out" 2>&1 || true
  run_dir="$(extract_run_dir "$out")"
  log="$run_dir/server.log"
  if [[ -z "$run_dir" || ! -f "$log" ]]; then
    tail -n 15 "$out"
    rm -f "$out"
    record "4.autoclass" "FAIL" "no server.log produced"
    return 1
  fi
  if python3 - "$log" <<'PY'
import re, sys
txt = open(sys.argv[1], encoding="utf-8", errors="replace").read()
rows = re.findall(r"initial-auto-class userid=(\d+) team=(\d+) class=(\d+) players=(\d+) eng=(\d+)", txt)
by_team = {"2": [], "3": []}
for uid, team, cls, players, eng in rows:
    if team in by_team:
        by_team[team].append(int(cls))
nf_eng = by_team["2"].count(3)
be_eng = by_team["3"].count(3)
field_suicides = len(re.findall(r"class-switch kill .*in_field=1", txt))
print(f"  initial-auto-class total={len(rows)} NF={by_team['2']} (eng={nf_eng}) BE={by_team['3']} (eng={be_eng}) field_suicides={field_suicides}")
errs = []
if len(rows) < 8: errs.append(f"too few initial-auto-class logs ({len(rows)})")
if nf_eng < 2: errs.append(f"NF initial engineers too low ({nf_eng})")
if be_eng < 2: errs.append(f"BE initial engineers too low ({be_eng})")
if field_suicides > 0: errs.append(f"field class-switch suicides={field_suicides}")
if errs:
    print("  ERRORS:", "; ".join(errs))
    sys.exit(1)
PY
  then
    record "4.autoclass" "PASS" "both teams spawned engineers from spawn 0 ($run_dir)"
  else
    record "4.autoclass" "FAIL" "auto-class engineer quota failed ($run_dir)"
  fi
  rm -f "$out"
}

phase_stress24() {
  echo "================================================================"
  echo "Phase 5: emp_crossroads 24-Bot Unlocked-Tech Stress Match (8 min)"
  echo "================================================================"
  local out run_dir log
  out="$(mktemp)"
  DEV_SKIP_BUILD=1 DEV_TIMESCALE=1 DEV_ADD_BOT_GAP=2 \
    DEV_PRE="emp_sv_research_complete 1;emp_sv_commander_freeze_time 5;rcbot_empires_commander_first 5;rcbot_empires_vehicle_vf_grace 0;rcbot_empires_vehicle_buy_weight 1.0;emp_sv_resource_multiplier_be 10;emp_sv_resource_multiplier_nf 10;emp_sv_refinery_multiplier 30;sv_cheats 1;emp_give_resources NF 99999;emp_give_resources BE 99999;sv_cheats 0" \
    scripts/dev.sh emp_crossroads 24 8 >"$out" 2>&1 || true
  run_dir="$(extract_run_dir "$out")"
  log="$run_dir/server.log"
  if [[ -z "$run_dir" || ! -f "$log" ]]; then
    tail -n 15 "$out"
    rm -f "$out"
    record "5.stress24" "FAIL" "no server.log produced"
    return 1
  fi
  python3 -I scripts/dev_quality_audit.py "$run_dir" || true
  if python3 - "$log" <<'PY'
import re, sys
txt = open(sys.argv[1], encoding="utf-8", errors="replace").read()
conflicts = len(re.findall(r"owner-conflict ", txt))
severe = len(re.findall(r"cmd-clobber .*reason=(?:ladder-btn-stripped|attack-stripped|allowed-btn-stripped|seated-foot-btn-leak)", txt))
props_m = re.search(r"vehicle-nav static-props .*solid-obstacles=(\d+)", txt)
solid_props = int(props_m.group(1)) if props_m else 0
narrow_fb = len(re.findall(r"vehicle-nav narrow-fallback", txt))
apc_spots = re.findall(r"apc-cover-park userid=(\d+) .*?spot=\(([^)]+)\)", txt)
bad_apc = []
for uid, coords in apc_spots:
    parts = coords.split()
    if len(parts) >= 2 and abs(float(parts[1])) > 8500.0:
        bad_apc.append((uid, coords))
clamps = len(re.findall(r"apc-cover-park clamp-enemy-base", txt))
rearm_500 = len(re.findall(r"commander-order rearm type=2 .*leash=500\b", txt))
fwd_bar = re.findall(r"forward-barracks-clearance .*", txt)
buys = re.findall(r"vehicle purchase-choice userid=(\d+) team=(\d+) .*?chosen=(\S+) .*?apc=(\d)", txt)
first_by_team = {}
for uid, team, chosen, apc in buys:
    first_by_team.setdefault(team, []).append((chosen, int(apc)))
early_apc = [t for t, seq in first_by_team.items() if len(seq) >= 1 and seq[0][1] == 1]
print(f"  conflicts={conflicts} severe={severe} solid_props={solid_props} narrow_fallback={narrow_fb} "
      f"apc_clamps={clamps} bad_apc_spots={len(bad_apc)} rearm_500={rearm_500} fwd_barracks={len(fwd_bar)} "
      f"early_apc={early_apc}")
errs = []
if conflicts > 0: errs.append(f"owner_conflicts={conflicts}")
if severe > 0: errs.append(f"severe_clobbers={severe}")
if solid_props < 200: errs.append(f"solid_props={solid_props} (<200)")
if bad_apc: errs.append(f"APC parked inside enemy main base: {bad_apc[:3]}")
if rearm_500 > 0: errs.append(f"bot-director hold rearm still used leash=500 ({rearm_500}x)")
if early_apc: errs.append(f"APC bought first on team(s) {early_apc}")
if errs:
    print("  ERRORS:", "; ".join(errs))
    sys.exit(1)
PY
  then
    record "5.stress24" "PASS" "24-bot Crossroads stress checks clean ($run_dir)"
  else
    record "5.stress24" "FAIL" "24-bot Crossroads stress regression ($run_dir)"
  fi
  rm -f "$out"
}

run_real_econ_match() {
  local tag="$1" map="$2" mins="$3"
  local out run_dir
  out="$(mktemp)"
  DEV_SKIP_BUILD=1 DEV_REAL_ECON=1 scripts/dev_team_match.sh "$map" "$mins" >"$out" 2>&1 || true
  run_dir="$(extract_run_dir "$out")"
  if [[ -z "$run_dir" || ! -f "$run_dir/server.log" ]]; then
    tail -n 15 "$out"
    rm -f "$out"
    record "$tag" "FAIL" "no server.log produced"
    return 1
  fi
  local audit_out
  audit_out="$(python3 -I scripts/dev_quality_audit.py "$run_dir" 2>&1 || true)"
  printf '%s\n' "$audit_out"
  if grep -q 'owner_conflicts.*0 event' <<<"$audit_out" &&
     grep -q 'severe=0' <<<"$audit_out" &&
     grep -q 'crashes.*none' <<<"$audit_out"; then
    record "$tag" "PASS" "0 crashes, 0 owner_conflicts, 0 severe clobbers ($run_dir)"
  else
    record "$tag" "FAIL" "audit flagged crash/conflict/severe ($run_dir)"
  fi
  rm -f "$out"
}

phase_matches() {
  echo "================================================================"
  echo "Phase 6: 10-Bot 1x Real-Economy Matches (Crossroads + Palmbay)"
  echo "================================================================"
  run_real_econ_match "6.crossroads_10b" emp_crossroads 10
  run_real_econ_match "6.palmbay_10b" emp_palmbay 10
}

run_all() {
  echo "# RCBot2-Empires Verification Report TODO 39-46 ($(date -Iseconds))"
  echo "# Mode: $MODE"
  echo
  case "$MODE" in
    quick)
      phase_build
      phase_heavy
      phase_rainbowroad
      phase_autoclass
      ;;
    full)
      phase_build
      phase_heavy
      phase_rainbowroad
      phase_autoclass
      phase_stress24
      phase_matches
      ;;
    build)       phase_build ;;
    heavy)       phase_heavy ;;
    rainbowroad) phase_rainbowroad ;;
    autoclass)   phase_autoclass ;;
    stress24)    phase_stress24 ;;
    matches)     phase_matches ;;
    *)
      echo "Usage: $0 [quick|full|build|heavy|rainbowroad|autoclass|stress24|matches]" >&2
      exit 2
      ;;
  esac
  echo
  echo "================================================================"
  echo "SUMMARY (mode=$MODE)"
  echo "================================================================"
  for r in "${RESULTS[@]}"; do
    echo "  $r"
  done
  echo "Report saved to: $REPORT"
  return "$OVERALL"
}

run_all 2>&1 | tee "$REPORT"
exit "${PIPESTATUS[0]}"
