#!/usr/bin/env bash
# Fast 1x parallel A/B driving benchmark for Empires vehicles (rcbot_empires_vehicle_control_v2 0 vs 1).
# Runs at DEV_TIMESCALE=1 (mandatory so CBot::think runs at true 33 Hz game-time rather than 8 Hz),
# testing pure full-map transit without mid-map tank-brawl distortion:
#   1) coast_light : 2 wheeled NF Light Tanks (chassis 2, !pivots, ~750 HU/s) across emp_coast hills & S-bends
#   2) cross_heavy : 2 tracked BE Heavy Tanks (chassis 13, pivots) in column across emp_crossroads gates & corners
#
# Usage:
#   scripts/dev_drive_bench.sh [drive-seconds]
#   scripts/dev_drive_bench.sh --summarize <label:run_dir> [<label:run_dir> ...]
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

summarize_runs() {
  python3 -I - "$@" <<'PY'
import os, re, sys

ctrl_re = re.compile(
    r"\[RCBOT2\] vehicle ctrl-stats userid=(\d+) veh=(\d+) ch=(-?\d+) v2=(\d+) "
    r"ticks=(\d+) avg_spd=([-0-9.]+) flips=(\d+) over=(\d+) avg_err=([-0-9.]+) "
    r"yaw_k=([-0-9.]+) brk_k=([-0-9.]+)"
)
cpu_re = re.compile(
    r"\[RCBOT2\] cpu-profile(?:-final)? .*?avg_us=([0-9.]+).*?median_us=([0-9.]+).*?max_us=([0-9.]+)"
)
sub_re = re.compile(r"us_vehicle_steer=([0-9.]+)\(")
tick_re = re.compile(r"\btick=(\d+)")

rows = []
for spec in sys.argv[1:]:
    if ":" in spec:
        label, run_dir = spec.split(":", 1)
    else:
        label, run_dir = os.path.basename(spec), spec
    log_path = os.path.join(run_dir, "server.log")
    if not os.path.isfile(log_path):
        print(f"MISSING {label}: {log_path}", file=sys.stderr)
        continue

    latest_ctrl = {}
    back_turns = 0
    kturns = 0
    stucks = 0
    give_ups = 0
    adv_blocked = 0
    last_tick = None
    start_tick = None
    first_fire_tick = None
    cpu_avgs, cpu_meds, steer_us = [], [], []

    with open(log_path, errors="replace") as f:
        for line in f:
            mt = tick_re.search(line)
            if mt:
                last_tick = int(mt.group(1))
            if "BENCH_GO" in line and start_tick is None:
                start_tick = last_tick
            if "[RCBOT2] vehicle fire " in line and start_tick is not None and first_fire_tick is None and last_tick is not None:
                first_fire_tick = last_tick

            mc = ctrl_re.search(line)
            if mc:
                uid, veh, ch, v2, ticks, spd, flips, over, err, yk, bk = mc.groups()
                key = (uid, veh)
                ticks_i = int(ticks)
                prev = latest_ctrl.get(key)
                if prev is not None and ticks_i < prev["ticks"]:
                    latest_ctrl[(uid, veh + f"_old_{len(latest_ctrl)}")] = prev
                latest_ctrl[key] = {
                    "ticks": ticks_i,
                    "spd_sum": float(spd) * ticks_i,
                    "flips": int(flips),
                    "over": int(over),
                    "err_sum": float(err) * ticks_i,
                }
                continue

            if "[RCBOT2] vehicle back-turn start " in line:
                back_turns += 1
            elif "[RCBOT2] vehicle kturn-start " in line:
                kturns += 1
            elif "[RCBOT2] vehicle stuck-reverse " in line or "[RCBOT2] vehicle stuck-push " in line:
                stucks += 1
            elif "[RCBOT2] vehicle give-up " in line:
                give_ups += 1
            elif "[RCBOT2] vehicle advance-blocked " in line:
                adv_blocked += 1
            elif "[RCBOT2] cpu-profile" in line:
                mp = cpu_re.search(line)
                if mp:
                    cpu_avgs = [float(mp.group(1)) / 1000.0]
                    cpu_meds = [float(mp.group(2)) / 1000.0]
                ms = sub_re.search(line)
                if ms:
                    steer_us = [float(ms.group(1))]

    tot_ticks = sum(v["ticks"] for v in latest_ctrl.values())
    avg_spd = sum(v["spd_sum"] for v in latest_ctrl.values()) / tot_ticks if tot_ticks else 0.0
    tot_flips = sum(v["flips"] for v in latest_ctrl.values())
    tot_over = sum(v["over"] for v in latest_ctrl.values())
    avg_err = sum(v["err_sum"] for v in latest_ctrl.values()) / tot_ticks if tot_ticks else 0.0
    flip_rate = 100.0 * tot_flips / tot_ticks if tot_ticks else 0.0
    over_rate = 100.0 * tot_over / tot_ticks if tot_ticks else 0.0
    t_fire = f"{(first_fire_tick - start_tick) / 66.0:.1f}s" if (start_tick is not None and first_fire_tick is not None and first_fire_tick >= start_tick) else "-"
    c_med = cpu_meds[0] if cpu_meds else 0.0
    c_avg = cpu_avgs[0] if cpu_avgs else 0.0
    st_us = steer_us[0] if steer_us else 0.0

    rows.append((
        label, tot_ticks, avg_spd, flip_rate, over_rate, avg_err,
        t_fire, back_turns, kturns, stucks, give_ups, adv_blocked, c_med, c_avg, st_us, os.path.basename(run_dir)
    ))

hdr = (
    f"{'Run':<16} {'Ticks':>6} {'AvgSpd':>7} {'Flip%':>6} {'Over%':>6} {'AvgErr':>6} "
    f"{'ArrivS':>7} {'BackT':>5} {'KTurn':>5} {'Stuck':>5} {'GiveU':>5} {'AdvBlk':>6} "
    f"{'CPUmed':>7} {'SteerUs':>8}  Dir"
)
print(hdr)
print("-" * len(hdr))
for r in rows:
    print(
        f"{r[0]:<16} {r[1]:>6d} {r[2]:>7.0f} {r[3]:>6.2f} {r[4]:>6.2f} {r[5]:>6.1f} "
        f"{r[6]:>7} {r[7]:>5d} {r[8]:>5d} {r[9]:>5d} {r[10]:>5d} {r[11]:>6d} "
        f"{r[12]:>6.2f}m {r[14]:>6.0f}us  {r[15]}"
    )
PY
}

if [[ "${1:-}" == "--summarize" ]]; then
  shift
  summarize_runs "$@"
  exit 0
fi

drive_sec="${1:-65}"

if [[ "${DEV_SKIP_BUILD:-0}" != 1 ]]; then
  built="$(scripts/dev_build.sh)"
  hash="$(sha256sum < "$built")"
  export DEV_BUILD_HASH="${DEV_BUILD_HASH:-${hash%% *}}"
fi

out="$(mktemp -d /tmp/rcbot2-drive-bench.XXXXXX)"
port0="${DEV_PORT:-49935}"
game_min=$(( (drive_sec + 119) / 60 + 1 ))

# Format: name|map|roster|debug_team|research_complete|wait_chassis_regex
scenarios=(
  "coast_light|emp_coast|2:1 2:1 3:1|2|0|(1|2)"
  "cross_heavy|emp_crossroads|2:1 3:1 3:1|3|1|(10|11|13)"
)

idx=0
labels=()
for scen in "${scenarios[@]}"; do
  IFS='|' read -r sname map roster dteam res ch_re <<<"$scen"
  for v2 in 0 1; do
    idx=$((idx + 1))
    tag="${sname}_v2_${v2}"
    labels+=("$tag:$idx")
    port=$((port0 + idx * 10))
    pre="rcbot_empires_auto_commander 0;rcbot_empires_vehicle_hold 1;rcbot_empires_vehicle_debug_team $dteam;emp_sv_research_complete $res;rcbot_empires_vehicle_control_v2 $v2;rcbot_empires_frame_profile 1"
    cmds="waitfor 120 ^\[RCBOT2\] vehicle bought .* chassis=$ch_re ;wait 3;echo BENCH_GO;mark;rcbot_empires_vehicle_hold 0;wait $drive_sec;echo BENCH_DONE;waitfor 5 ^BENCH_DONE"
    (
      status=0
      RCBOT_CPUS="" DEV_PORT="$port" DEV_SKIP_BUILD=1 DEV_TIMESCALE=1 DEV_NO_RECORDER=1 \
        QUICK_ROSTER="$roster" QUICK_PRE="$pre" QUICK_CMDS="$cmds" \
        QUICK_UNTIL='^BENCH_DONE' QUICK_SHOW='vehicle (bought|ctrl-stats|give-up|kturn-start|back-turn start)|BENCH_GO|BENCH_DONE' \
        scripts/dev_quick.sh "$map" "$game_min" >"$out/run${idx}.log" 2>&1 || status=$?
      echo "$status" >"$out/run${idx}.status"
    ) &
    sleep 2
  done
done

wait

failed=0
specs=()
for item in "${labels[@]}"; do
  tag="${item%%:*}"
  i="${item##*:}"
  run_dir="$(sed -nE 's/^== Run: .*\((.*)\)$/\1/p' "$out/run${i}.log" | head -n 1)"
  st="$(cat "$out/run${i}.status" 2>/dev/null || echo 1)"
  if [[ -z "$run_dir" || ! -f "$run_dir/server.log" ]]; then
    echo "FAIL $tag: no server.log (exit=$st, log=$out/run${i}.log)" >&2
    failed=1
    continue
  fi
  if [[ "$st" != 0 ]] || grep -qE 'Crashes: YES|RCBot2 not loaded|Server did not become ready' "$out/run${i}.log"; then
    echo "FAIL $tag: server error (exit=$st, log=$out/run${i}.log)" >&2
    grep -hE 'Crashes: YES|RCBot2 not loaded|Server did not become ready' "$out/run${i}.log" >&2 || true
    failed=1
  fi
  specs+=("$tag:$run_dir")
done

if (( ${#specs[@]} > 0 )); then
  summarize_runs "${specs[@]}"
fi
echo "Bench logs: $out"
exit "$failed"
