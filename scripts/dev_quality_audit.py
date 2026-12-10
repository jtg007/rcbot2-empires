#!/usr/bin/env python3
"""Automated bot quality & bug audit for RCBot2-Empires runs.

Inspects a test run directory (server.log, optional summary.txt, optional recorder
snapshots.jsonl) and evaluates gameplay quality, realism, combat, vehicles,
commander economy (including MATCH_FLOW.md), escalations, and CPU spikes.

Usage:
  scripts/dev_quality_audit.py RUN_DIR [--session DIR] [--json] [--no-fail]
  scripts/dev_quality_audit.py --compare BASE_RUN NEW_RUN
"""
import argparse
import collections
import json
import math
import os
import re
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
sys.path.insert(0, SCRIPT_DIR)
try:
    import match_flow
except ImportError:
    match_flow = None

# --- Log patterns ---
RE_CLASS_KILL = re.compile(
    r"\[RCBOT2\] class-switch kill userid=(\d+).*?since_spawn=([0-9.]+)\s+spawn_dist=([0-9.]+)"
)
RE_CV_RETREAT = re.compile(
    r"\[RCBOT2\] commander-cv retreat userid=(\d+).*?from=\(([^)]+)\)\s+to=\(([^)]+)\)"
)
RE_ECON_ASSIGN_REF = re.compile(
    r"\[RCBOT2\] commander-econ assign building=(\d+)\s+class=emp_building_refinery\b"
    r"(?:\s+health=(\d+)/(\d+))?.*?engineer_userid=(\d+)(?:.*?\btry=(\d+))?(?:.*?\btier=(\S+))?.*?\bdist=([0-9.]+)"
)
RE_SEEK_MEDIC = re.compile(
    r"\[RCBOT2\] seek-medic (start|none) userid=(\d+).*?hp=(-?\d+)/(\d+)"
)
RE_TACTICAL_RELOAD = re.compile(
    r"\[RCBOT2\] tactical-reload userid=(\d+)\s+weapon=(\S+)\s+clip=(\d+)/(\d+)"
)
RE_GOAL_ROAM_FAIL = re.compile(
    r"\[RCBOT2\] goal-roam fail userid=(\d+)\s+type=(\S+)\s+entity=(\d+).*?reason=(\S+)"
)
RE_SNIPER_SHOT = re.compile(
    r"\[RCBOT2\] sniper shot userid=(\d+).*?scoped=([01]).*?toggle_fails=(\d+)"
)
RE_MG_ENGAGE = re.compile(
    r"\[RCBOT2\] vehicle mg-engage userid=(\d+).*?fired=([0-9.]+).*?hp=(-?\d+)->(-?\d+)"
)
RE_DUCK_COUNT = re.compile(
    r"\[RCBOT2\] duck-count userid=(\d+)\s+groupwait=(\d+)\s+cover=(\d+)\s+skirmish=(\d+)\s+stuck=(\d+)\s+enemy=(\d+)\s+other=(\d+)"
)
RE_JUMP_COUNT = re.compile(
    r"\[RCBOT2\] jump-count userid=(\d+)\s+presses=(\d+)"
)
RE_STALL_ESCALATE = re.compile(
    r"\[RCBOT2\] stall-escalate\b(.*)"
)
RE_OWNER_CONFLICT = re.compile(
    r"\[RCBOT_DIAG\] owner-conflict\b(.*)"
)
RE_CMD_CLOBBER = re.compile(
    r"\[RCBOT_DIAG\] cmd-clobber\b(.*)"
)
SEVERE_CLOBBER_REASONS = frozenset({
    "ladder-btn-stripped",
    "attack-stripped",
    "allowed-btn-stripped",
    "seated-foot-btn-leak",
})
RE_PAIR = re.compile(r"(\w+)=([^\s]+)")
RE_US = re.compile(r"\bus=(\d+)\b")
RE_US_MAX = re.compile(r"\bus_max=([0-9]+(?:\.[0-9]+)?)\b")
RE_CRASH = re.compile(
    r"segmentation fault|core dumped|double free|signal 11|\baborted\b|corrupted (size|double)|"
    r"malloc\(\)|free\(\): |watchdog|host_error",
    re.I,
)
RE_ENGINE_PLUGIN_ERR = re.compile(
    r"undefined symbol|Failed to load plugin|ED_Alloc:\s*no free edicts"
)
RE_SM_EXCEPTION = re.compile(r"\[SM\]\s+Exception reported")
RE_SM_BLAMING = re.compile(r"\[SM\]\s+Blaming:|\bBlaming:\s+\S+\.smx")
RE_NON_FINITE = re.compile(r"\[RCBOT2\]\s+viewangles non-finite")
RE_VOID_SUICIDE = re.compile(r"\[RCBOT2\]\s+void-suicide")
RE_RCBOT_WARNING = re.compile(r"\[RCBOT2\]\s+WARNING")
RE_DATATABLE_WARNING = re.compile(r"DataTable warning")
RE_TOTAL_ROW = re.compile(
    r"^TOTAL\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)"
)
RE_CRASHES = re.compile(r"^Crashes:\s*(.+)$")
RE_SESSION = re.compile(r"^Session:\s*(.+)$")


def parse_int_field(fields, key, default=0):
    try:
        return int(fields.get(key, default))
    except (TypeError, ValueError):
        return default


def parse_vec(text):
    parts = text.strip().split()
    if len(parts) < 2:
        return (0.0, 0.0, 0.0)
    x = float(parts[0])
    y = float(parts[1])
    z = float(parts[2]) if len(parts) >= 3 else 0.0
    return (x, y, z)


def dist2d(a, b):
    return math.hypot(a[0] - b[0], a[1] - b[1])


def analyze_snapshots(session_dir):
    """Extract close-quarters encounters (<600 HU), vehicle clumping, and origin-hovering commander."""
    res = {
        "available": False,
        "close_encounters": 0,
        "close_no_death": 0,
        "vehicle_clump_ticks": 0,
        "vehicle_active_ticks": 0,
        "origin_hover_bots": [],
        "duration_s": 0.0,
        "max_alive_bots": 0,
    }
    snap_path = os.path.join(session_dir, "snapshots.jsonl")
    if not os.path.isfile(snap_path):
        return res
    res["available"] = True

    # Group snapshots into 1.5 s game_time buckets.
    buckets = collections.defaultdict(dict)
    death_times = collections.defaultdict(list)
    prev_alive = {}
    origin_hover_s = collections.defaultdict(float)
    last_t_per_bot = {}
    min_t, max_t = None, None

    with open(snap_path, "r", errors="replace") as fh:
        for raw in fh:
            raw = raw.strip()
            if not raw:
                continue
            try:
                rec = json.loads(raw)
            except ValueError:
                continue
            t = float(rec.get("game_time", 0.0))
            bid = rec.get("bot_id")
            if bid is None:
                continue
            if min_t is None or t < min_t:
                min_t = t
            if max_t is None or t > max_t:
                max_t = t

            alive = bool(rec.get("alive", False)) and int(rec.get("health", 0)) > 0
            if prev_alive.get(bid) and not alive:
                death_times[bid].append(t)
            prev_alive[bid] = alive

            pos = rec.get("position") or [0.0, 0.0, 0.0]
            team = int(rec.get("team", 0))
            veh = rec.get("vehicle_entity")
            if alive and team in (2, 3) and veh is None:
                if abs(pos[0]) < 100.0 and abs(pos[1]) < 100.0:
                    dt = min(3.0, max(0.0, t - last_t_per_bot.get(bid, t)))
                    origin_hover_s[bid] += dt
            last_t_per_bot[bid] = t

            bucket = int(round(t / 1.5))
            buckets[bucket][bid] = (t, team, alive, pos, veh)

    if min_t is not None and max_t is not None:
        res["duration_s"] = max(0.0, max_t - min_t)

    # Track close-quarters on-foot enemy encounters (< 600 HU) and vehicle clumping (< 320 HU).
    active_encounters = {}  # (a, b) -> (start_t, last_t)
    finished_encounters = []

    for b_idx in sorted(buckets.keys()):
        snap = buckets[b_idx]
        alive_bots = [(bid, team, pos, veh, t) for bid, (t, team, alive, pos, veh) in snap.items()
                      if alive and team in (2, 3)]
        if len(alive_bots) > res["max_alive_bots"]:
            res["max_alive_bots"] = len(alive_bots)

        # On-foot bots (skip origin-hovering seated commanders).
        on_foot = [x for x in alive_bots if x[3] is None and not (abs(x[2][0]) < 100.0 and abs(x[2][1]) < 100.0)]
        close_now = set()
        bucket_t = alive_bots[0][4] if alive_bots else b_idx * 1.5
        for i in range(len(on_foot)):
            b1, t1, p1, _, _ = on_foot[i]
            for j in range(i + 1, len(on_foot)):
                b2, t2, p2, _, _ = on_foot[j]
                if t1 == t2:
                    continue
                if abs(p1[2] - p2[2]) > 180.0:
                    continue
                d = dist2d(p1, p2)
                pair = (b1, b2) if b1 < b2 else (b2, b1)
                if d < 600.0:
                    close_now.add(pair)
                    if pair not in active_encounters:
                        active_encounters[pair] = [bucket_t, bucket_t]
                    else:
                        active_encounters[pair][1] = bucket_t

        # Close encounters that separated (> 900 HU or > 4.5 s gap).
        for pair in list(active_encounters.keys()):
            if pair in close_now:
                continue
            start_t, last_t = active_encounters[pair]
            if bucket_t - last_t >= 4.5:
                finished_encounters.append((pair[0], pair[1], start_t, last_t))
                del active_encounters[pair]

        # Vehicle clumping: >= 2 distinct friendly vehicles within 320 HU of each other.
        vehs_by_team = collections.defaultdict(dict)
        for bid, team, pos, veh, _ in alive_bots:
            if veh is not None and int(veh) > 0:
                vehs_by_team[team][int(veh)] = pos
        any_multi = False
        clumped = False
        for team, vmap in vehs_by_team.items():
            vlist = list(vmap.values())
            if len(vlist) >= 2:
                any_multi = True
                for i in range(len(vlist)):
                    for j in range(i + 1, len(vlist)):
                        if dist2d(vlist[i], vlist[j]) < 320.0:
                            clumped = True
                            break
                    if clumped:
                        break
        if any_multi:
            res["vehicle_active_ticks"] += 1
            if clumped:
                res["vehicle_clump_ticks"] += 1

    for pair, (start_t, last_t) in active_encounters.items():
        finished_encounters.append((pair[0], pair[1], start_t, last_t))

    for b1, b2, start_t, last_t in finished_encounters:
        res["close_encounters"] += 1
        died = False
        for bid in (b1, b2):
            for dt in death_times.get(bid, ()):
                if start_t - 0.5 <= dt <= last_t + 8.0:
                    died = True
                    break
            if died:
                break
        if not died:
            res["close_no_death"] += 1

    for bid, secs in sorted(origin_hover_s.items()):
        if secs >= 60.0:
            res["origin_hover_bots"].append({"bot_id": bid, "seconds": round(secs, 1)})
    return res


def audit_run(run_dir, session_override=None, short_scenario=False, flow_path=None):
    log_path = os.path.join(run_dir, "server.log")
    if not os.path.isfile(log_path):
        raise FileNotFoundError(f"Missing server.log in {run_dir}")

    summary_path = os.path.join(run_dir, "summary.txt")
    metrics = {
        "run_dir": os.path.abspath(run_dir),
        "run_name": os.path.basename(os.path.abspath(run_dir)),
        "crashes": "unknown",
        "log_crashes": 0,
        "log_crash_sample": "",
        "engine_plugin_errors": 0,
        "engine_plugin_error_sample": "",
        "sm_exceptions": 0,
        "sm_exception_sample": "",
        "viewangles_non_finite": 0,
        "void_suicides": 0,
        "rcbot_warnings": 0,
        "datatable_warnings": 0,
        "alive_s": 0,
        "moved": 0,
        "stuck_events": 0,
        "stuck_s": 0,
        "idle_s": 0,
        "kills": 0,
        "deaths": 0,
        "suicides": 0,
        "tk": 0,
        "session_dir": session_override,
        # Log metrics
        "no_armour_weapon": 0,
        "cv_retreats": 0,
        "cv_retreat_far": 0,
        "cv_retreat_max_dist": 0.0,
        "class_switch_kills": 0,
        "class_switch_field_kills": 0,
        "refinery_assigns": 0,
        "refinery_far_assigns": 0,
        "refinery_reassign_far_assigns": 0,
        "refinery_max_assign_dist": 0.0,
        "under_fire_holds": 0,
        "under_fire_ml": 0,
        "vehicle_give_ups": 0,
        "vehicle_stuck_reverses": 0,
        "vehicle_bail_outs": 0,
        "pad_no_progress": 0,
        "retreat_timeouts": 0,
        "crate_skips": 0,
        "cv_lost": 0,
        "target_cv_kills": 0,
        "navmesh_stuck": 0,
        "nav_detour_fail": 0,
        "skirmish_pause_order": 0,
        "skirmish_resume_order": 0,
        "skirmish_contact_cover": 0,
        "skirmish_hurt_switch": 0,
        "sniper_scoped": 0,
        "sniper_unscoped": 0,
        "sniper_toggle_fails": 0,
        "mg_engages": 0,
        "mg_engages_damaged": 0,
        "seek_medic_bad_hp": 0,
        "tactical_reload_loops": 0,
        "goal_roam_fail_loops": 0,
        "duck_total": 0,
        "duck_stuck_other": 0,
        "jump_total": 0,
        "cpu_max_us": 0,
        "cpu_spikes_15ms": 0,
        "nav_path_slow": 0,
        "nav_path_slow_max_us": 0,
        "nav_vehicle_slow": 0,
        "nav_vehicle_slow_max_us": 0,
        "threat_map_max_us": 0,
        "stall_escalate_total": 0,
        "stall_escalate_stage3": 0,
        "stall_escalate_by_who": {},
        "owner_conflicts": 0,
        "owner_conflicts_logged": 0,
        "owner_conflicts_suppressed": 0,
        "owner_conflicts_by_pair": {},
        "cmd_clobbers": 0,
        "cmd_clobbers_logged": 0,
        "cmd_clobbers_suppressed": 0,
        "cmd_clobbers_severe": 0,
        "cmd_clobbers_severe_suppressed": 0,
        "cmd_clobbers_by_reason": {},
        "match_flow_deviations": [],
        "match_flow_error": None,
        # 29.11. playtest 184942 package (TODO 25-32)
        "buildup_done": {},
        "lane_escorts": 0,
        "lane_barracks": 0,
        "lane_barracks_walks": 0,
        "skirmish_starts": 0,
        "skirmish_switches": 0,
        "skirmish_secs": [],
        "skirmish_median_secs": 0.0,
        "spawn_total": 0,
        "spawn_lane": 0,
        "all_defend": 0,
        "vehicle_all_defend": 0,
        "apc_flee": 0,
        "bot_frames_15ms": 0,
        "bot_frame_max_us": 0,
    }

    if os.path.isfile(summary_path):
        with open(summary_path, "r", errors="replace") as fh:
            for line in fh:
                s = line.strip()
                m = RE_TOTAL_ROW.match(s)
                if m:
                    metrics["alive_s"] = int(m.group(1))
                    metrics["moved"] = int(m.group(2))
                    metrics["stuck_events"] = int(m.group(3))
                    metrics["stuck_s"] = int(m.group(5))
                    metrics["idle_s"] = int(m.group(6))
                    metrics["kills"] = int(m.group(7))
                    metrics["deaths"] = int(m.group(8))
                    metrics["suicides"] = int(m.group(9))
                    metrics["tk"] = int(m.group(10))
                cm = RE_CRASHES.match(s)
                if cm:
                    metrics["crashes"] = cm.group(1).strip()
                sm = RE_SESSION.match(s)
                if sm and not metrics["session_dir"]:
                    cand = sm.group(1).strip()
                    if os.path.isdir(cand):
                        metrics["session_dir"] = cand

    stall_counts = collections.Counter()
    owner_conflict_counts = collections.Counter()
    cmd_clobber_counts = collections.Counter()
    reload_streak = {}  # uid -> (weapon, clip, count)
    reload_looped = set()
    roam_fail_counts = collections.Counter()  # (uid, entity) -> count

    with open(log_path, "r", errors="replace") as fh:
        log_lines = fh.readlines()

    prev_was_sm_exc = False
    teams_with_commander = set()
    has_cv_attack_goal = False
    cv_lost_events = []
    for line in log_lines:
        if "[RCBOT2] commander-econ " in line:
            tm_cmd = re.search(r"\bteam=(\d+)\b", line)
            if tm_cmd:
                teams_with_commander.add(tm_cmd.group(1))
        elif "[RCBOT2] commander-cv " in line:
            teams_with_commander.update(("2", "3"))
        if ("[RCBOT2] vehicle goal " in line and " kind=cv " in line) or (
                "lawliet end " in line and "reason=cv-destroyed" in line):
            has_cv_attack_goal = True
        # Direct server.log safety & engine checks (also active when DEV_NO_RECORDER=1).
        if RE_CRASH.search(line):
            metrics["log_crashes"] += 1
            if not metrics["log_crash_sample"]:
                metrics["log_crash_sample"] = line.strip()[:140]
        if RE_ENGINE_PLUGIN_ERR.search(line):
            metrics["engine_plugin_errors"] += 1
            if not metrics["engine_plugin_error_sample"]:
                metrics["engine_plugin_error_sample"] = line.strip()[:140]
        if RE_SM_EXCEPTION.search(line):
            metrics["sm_exceptions"] += 1
            if not metrics["sm_exception_sample"]:
                metrics["sm_exception_sample"] = line.strip()[:140]
            prev_was_sm_exc = True
        elif RE_SM_BLAMING.search(line):
            if not prev_was_sm_exc:
                metrics["sm_exceptions"] += 1
                if not metrics["sm_exception_sample"]:
                    metrics["sm_exception_sample"] = line.strip()[:140]
            prev_was_sm_exc = False
        else:
            prev_was_sm_exc = False
        if RE_NON_FINITE.search(line):
            metrics["viewangles_non_finite"] += 1
        if RE_VOID_SUICIDE.search(line):
            metrics["void_suicides"] += 1
        if RE_RCBOT_WARNING.search(line):
            metrics["rcbot_warnings"] += 1
        if RE_DATATABLE_WARNING.search(line):
            metrics["datatable_warnings"] += 1

        if "why=no-armour-weapon" in line:
            metrics["no_armour_weapon"] += 1
        elif "vehicle give-up " in line:
            metrics["vehicle_give_ups"] += 1
        elif "vehicle stuck-reverse " in line:
            metrics["vehicle_stuck_reverses"] += 1
        elif "bail-out" in line and "[RCBOT2]" in line:
            metrics["vehicle_bail_outs"] += 1
        elif "reason=pad-no-progress" in line:
            metrics["pad_no_progress"] += 1
        elif "retreat-timeout" in line and "[RCBOT2]" in line:
            metrics["retreat_timeouts"] += 1
        elif "vehicle crate-skip" in line:
            metrics["crate_skips"] += 1
        elif "event=cv-lost" in line:
            cv_tm = re.search(r"\bteam=(\d+)\b", line)
            cv_wt = re.search(r"\bwater=(\d+)\b", line)
            cv_lost_events.append((
                cv_tm.group(1) if cv_tm else "?",
                cv_wt.group(1) if cv_wt else "1",
            ))
        elif "[RCBOT2] navmesh-stuck " in line:
            metrics["navmesh_stuck"] += 1
        elif "nav-detour-fail" in line:
            metrics["nav_detour_fail"] += 1
        elif "skirmish pause-order" in line:
            metrics["skirmish_pause_order"] += 1
        elif "skirmish resume-order" in line:
            metrics["skirmish_resume_order"] += 1
        elif "reason=contact" in line and "skirmish" in line:
            metrics["skirmish_contact_cover"] += 1
        elif "hurt-switch-far" in line:
            metrics["skirmish_hurt_switch"] += 1
        elif "commander-econ hold-under-fire" in line:
            metrics["under_fire_holds"] += 1
        elif "commander-econ defense-ml-turret" in line:
            metrics["under_fire_ml"] += 1

        m = RE_CLASS_KILL.search(line)
        if m:
            metrics["class_switch_kills"] += 1
            since_spawn = float(m.group(2))
            spawn_dist = float(m.group(3))
            in_field = not ((since_spawn < 12.0 and spawn_dist < 400.0) or (since_spawn < 65.0 and spawn_dist < 120.0))
            if in_field:
                metrics["class_switch_field_kills"] += 1

        m = RE_CV_RETREAT.search(line)
        if m:
            metrics["cv_retreats"] += 1
            d = dist2d(parse_vec(m.group(2)), parse_vec(m.group(3)))
            if d > metrics["cv_retreat_max_dist"]:
                metrics["cv_retreat_max_dist"] = round(d, 0)
            if d > 3500.0:
                metrics["cv_retreat_far"] += 1

        m = RE_ECON_ASSIGN_REF.search(line)
        if m:
            metrics["refinery_assigns"] += 1
            hp_cur = int(m.group(2)) if m.group(2) is not None else 50
            try_n = int(m.group(5)) if m.group(5) is not None else 1
            tier = m.group(6) if m.group(6) is not None else "core"
            d = float(m.group(7))
            if d > metrics["refinery_max_assign_dist"]:
                metrics["refinery_max_assign_dist"] = round(d, 0)
            if d > 3000.0:
                is_initial_build = (try_n == 1 and tier == "core" and hp_cur <= 60)
                if is_initial_build:
                    metrics["refinery_far_assigns"] += 1
                else:
                    metrics["refinery_reassign_far_assigns"] += 1

        m = RE_SEEK_MEDIC.search(line)
        if m:
            hp = int(m.group(3))
            hp_max = max(1, int(m.group(4)))
            if hp <= 0 or (hp / float(hp_max)) >= 0.50:
                metrics["seek_medic_bad_hp"] += 1

        m = RE_TACTICAL_RELOAD.search(line)
        if m:
            uid, weap, clip = int(m.group(1)), m.group(2), int(m.group(3))
            prev = reload_streak.get(uid)
            if prev and prev[0] == weap and prev[1] == clip:
                cnt = prev[2] + 1
                reload_streak[uid] = (weap, clip, cnt)
                if cnt == 4:
                    metrics["tactical_reload_loops"] += 1
                    reload_looped.add((uid, weap))
            else:
                reload_streak[uid] = (weap, clip, 1)

        m = RE_GOAL_ROAM_FAIL.search(line)
        if m:
            roam_fail_counts[(int(m.group(1)), int(m.group(3)))] += 1

        m = RE_SNIPER_SHOT.search(line)
        if m:
            if m.group(2) == "1":
                metrics["sniper_scoped"] += 1
            else:
                metrics["sniper_unscoped"] += 1
            if int(m.group(3)) > 0:
                metrics["sniper_toggle_fails"] += 1

        m = RE_MG_ENGAGE.search(line)
        if m:
            metrics["mg_engages"] += 1
            if int(m.group(4)) < int(m.group(3)):
                metrics["mg_engages_damaged"] += 1

        m = RE_DUCK_COUNT.search(line)
        if m:
            vals = [int(m.group(i)) for i in range(2, 8)]
            metrics["duck_total"] += sum(vals)
            metrics["duck_stuck_other"] += vals[3] + vals[5]  # stuck + other

        m = RE_JUMP_COUNT.search(line)
        if m:
            metrics["jump_total"] += int(m.group(2))

        if "[RCBOT2] team-director " in line and " buildup-done " in line:
            tm = re.search(r"team=(\d+) buildup-done t=([\d.]+)", line)
            if tm:
                metrics["buildup_done"][tm.group(1)] = float(tm.group(2))
        elif "[RCBOT2] commander-econ lane-escort " in line:
            metrics["lane_escorts"] += 1
        elif "[RCBOT2] commander-econ lane-barracks-walk " in line:
            metrics["lane_barracks_walks"] += 1
        elif "[RCBOT2] commander-econ lane-barracks " in line:
            metrics["lane_barracks"] += 1
        elif "[RCBOT2] skirmish start " in line:
            metrics["skirmish_starts"] += 1
        elif "[RCBOT2] skirmish switch " in line:
            metrics["skirmish_switches"] += 1
        elif "[RCBOT2] skirmish end " in line:
            sm = re.search(r"secs=([\d.]+)", line)
            if sm:
                metrics["skirmish_secs"].append(float(sm.group(1)))
        elif "[RCBOT2] spawn-select lane " in line:
            metrics["spawn_lane"] += 1
        elif "[RCBOT2] spawn-select userid=" in line:
            metrics["spawn_total"] += 1
        elif "[RCBOT2] team-director " in line and " all-defend start " in line:
            metrics["all_defend"] += 1
        elif "[RCBOT2] vehicle all-defend " in line:
            metrics["vehicle_all_defend"] += 1
        elif "[RCBOT2] vehicle apc-flee " in line:
            metrics["apc_flee"] += 1
        elif "[RCBOT2] bot-frame us=" in line:
            fm = re.search(r"bot-frame us=(\d+)", line)
            if fm:
                metrics["bot_frames_15ms"] += 1
                metrics["bot_frame_max_us"] = max(metrics["bot_frame_max_us"], int(fm.group(1)))

        m = RE_STALL_ESCALATE.search(line)
        if m:
            metrics["stall_escalate_total"] += 1
            fields = dict(RE_PAIR.findall(m.group(1)))
            if fields.get("stage") == "3":
                metrics["stall_escalate_stage3"] += 1
            key = f"{fields.get('who', '?')}:{fields.get('reason', '?')}"
            stall_counts[key] += 1

        m = RE_OWNER_CONFLICT.search(line)
        if m:
            fields = dict(RE_PAIR.findall(m.group(1)))
            suppressed = max(0, parse_int_field(fields, "suppressed", 0))
            inc = 1 + suppressed
            metrics["owner_conflicts"] += inc
            metrics["owner_conflicts_logged"] += 1
            metrics["owner_conflicts_suppressed"] += suppressed
            owner_conflict_counts[fields.get("active", "?")] += inc

        m = RE_CMD_CLOBBER.search(line)
        if m:
            fields = dict(RE_PAIR.findall(m.group(1)))
            suppressed = max(0, parse_int_field(fields, "suppressed", 0))
            inc = 1 + suppressed
            metrics["cmd_clobbers"] += inc
            metrics["cmd_clobbers_logged"] += 1
            metrics["cmd_clobbers_suppressed"] += suppressed
            reason = fields.get("reason", "?")
            owner = fields.get("owner", "?")
            if reason in SEVERE_CLOBBER_REASONS:
                metrics["cmd_clobbers_severe"] += inc
                metrics["cmd_clobbers_severe_suppressed"] += suppressed
            cmd_clobber_counts[f"{owner}:{reason}"] += inc

        if ("[RCBOT2] nav-detour " in line or "[RCBOT2] vehicle-nav " in line or
                "[RCBOT2] nav-path-slow " in line or "[RCBOT2] nav-vehicle-slow " in line):
            um = RE_US.search(line)
            if um:
                us = int(um.group(1))
                if "[RCBOT2] nav-path-slow " in line:
                    metrics["nav_path_slow"] += 1
                    metrics["nav_path_slow_max_us"] = max(metrics["nav_path_slow_max_us"], us)
                elif "[RCBOT2] nav-vehicle-slow " in line:
                    metrics["nav_vehicle_slow"] += 1
                    metrics["nav_vehicle_slow_max_us"] = max(metrics["nav_vehicle_slow_max_us"], us)
                if us > metrics["cpu_max_us"]:
                    metrics["cpu_max_us"] = us
                if us >= 15000:
                    metrics["cpu_spikes_15ms"] += 1
        elif "[RCBOT2] threat-map " in line:
            um = RE_US_MAX.search(line) or RE_US.search(line)
            if um:
                us = int(round(float(um.group(1))))
                metrics["threat_map_max_us"] = max(metrics["threat_map_max_us"], us)
                if us > metrics["cpu_max_us"]:
                    metrics["cpu_max_us"] = us
                if us >= 15000:
                    metrics["cpu_spikes_15ms"] += 1

    for cv_team, cv_water in cv_lost_events:
        if (short_scenario and cv_water == "0" and has_cv_attack_goal and
                cv_team not in teams_with_commander):
            metrics["target_cv_kills"] += 1
        else:
            metrics["cv_lost"] += 1

    secs = sorted(metrics["skirmish_secs"])
    metrics["skirmish_median_secs"] = round(secs[len(secs) // 2], 1) if secs else 0.0
    metrics.pop("skirmish_secs", None)
    metrics["goal_roam_fail_loops"] = sum(1 for _, c in roam_fail_counts.items() if c >= 5)
    metrics["stall_escalate_by_who"] = dict(stall_counts.most_common(12))
    metrics["owner_conflicts_by_pair"] = dict(owner_conflict_counts.most_common(12))
    metrics["cmd_clobbers_by_reason"] = dict(cmd_clobber_counts.most_common(12))

    # Match flow rules (MATCH_FLOW.md) — only meaningful in full matches, not short scenarios.
    resolved_flow = flow_path if flow_path is not None else os.path.join(REPO_ROOT, "MATCH_FLOW.md")
    if not short_scenario and match_flow is not None and os.path.isfile(resolved_flow):
        try:
            with open(resolved_flow, "r", encoding="utf-8") as fh:
                lim = match_flow.parse_limits(fh.read())
            levels = match_flow.split_levels(log_lines)
            multi = len(levels) > 1
            for level_idx, level_lines in enumerate(levels, 1):
                events, states = match_flow.parse_log(level_lines)
                all_t = [x["t"] for x in events] + [x["t"] for x in states]
                end_t = max(all_t) if all_t else 0.0
                prefix = f"[map {level_idx}] " if multi else ""
                for team in (2, 3):
                    if any(x["team"] == team for x in events) or any(x["team"] == team for x in states):
                        rows = match_flow.check_team(team, events, states, lim, end_t)
                        for name, status, detail in rows:
                            if status in ("LATE", "MISSING", "VIOLATION", "FAIL"):
                                metrics["match_flow_deviations"].append(
                                    f"{prefix}{match_flow.TEAMS[team]} {name}: {status} ({detail})"
                                )
        except Exception as exc:
            metrics["match_flow_error"] = f"{type(exc).__name__}: {exc}"

    # Recorder snapshot analysis
    snap_info = analyze_snapshots(metrics["session_dir"]) if metrics["session_dir"] else {"available": False}
    metrics["snapshots"] = snap_info

    # --- Evaluate checks (PASS / WARN / FAIL) ---
    checks = []

    def check(cat, name, level, detail):
        checks.append({"category": cat, "name": name, "level": level, "detail": detail})

    # 1. Stability, safety & movement
    if metrics["crashes"] not in ("none", "unknown"):
        detail = metrics["crashes"]
        if metrics["log_crashes"] > 0:
            detail += f" (server.log: {metrics['log_crashes']} hit(s))"
        check("stability", "crashes", "FAIL", detail)
    elif metrics["log_crashes"] > 0:
        metrics["crashes"] = f"YES (server.log: {metrics['log_crashes']})"
        check("stability", "crashes", "FAIL",
              f"{metrics['log_crashes']} hit(s) in server.log ({metrics['log_crash_sample']})")
    elif metrics["crashes"] == "unknown":
        metrics["crashes"] = "none (log-only)"
        check("stability", "crashes", "PASS", metrics["crashes"])
    else:
        check("stability", "crashes", "PASS", metrics["crashes"])

    check("stability", "engine_plugin_errors",
          "FAIL" if metrics["engine_plugin_errors"] > 0 else "PASS",
          f"{metrics['engine_plugin_errors']} hit(s)" +
          (f" ({metrics['engine_plugin_error_sample']})" if metrics["engine_plugin_error_sample"] else ""))
    check("stability", "sm_exceptions",
          "FAIL" if metrics["sm_exceptions"] > 0 else "PASS",
          f"{metrics['sm_exceptions']} exception(s)" +
          (f" ({metrics['sm_exception_sample']})" if metrics["sm_exception_sample"] else ""))
    check("stability", "viewangles_non_finite",
          "FAIL" if metrics["viewangles_non_finite"] > 0 else "PASS",
          f"{metrics['viewangles_non_finite']} event(s)")
    check("stability", "void_suicide",
          "FAIL" if metrics["void_suicides"] > 0 else "PASS",
          f"{metrics['void_suicides']} event(s)")
    check("stability", "log_warnings",
          "WARN" if (metrics["rcbot_warnings"] > 0 or metrics["datatable_warnings"] > 0) else "PASS",
          f"rcbot_warnings={metrics['rcbot_warnings']} datatable_warnings={metrics['datatable_warnings']}")

    if metrics["alive_s"] > 0:
        stuck_pct = 100.0 * metrics["stuck_s"] / metrics["alive_s"]
        idle_pct = 100.0 * metrics["idle_s"] / metrics["alive_s"]
        check("movement", "stuck_share",
              "FAIL" if stuck_pct > 3.0 else ("WARN" if stuck_pct > 1.5 else "PASS"),
              f"{stuck_pct:.1f}% ({metrics['stuck_s']}s / {metrics['alive_s']}s, events={metrics['stuck_events']})")
        check("movement", "idle_share",
              "FAIL" if idle_pct > 18.0 else ("WARN" if idle_pct > 10.0 else "PASS"),
              f"{idle_pct:.1f}% ({metrics['idle_s']}s / {metrics['alive_s']}s)")
        bot_min = metrics["alive_s"] / 60.0
        ducks_pm = metrics["duck_stuck_other"] / max(1.0, bot_min)
        jumps_pm = metrics["jump_total"] / max(1.0, bot_min)
        check("movement", "bobbing_and_hops",
              "WARN" if (ducks_pm > 8.0 or jumps_pm > 12.0) else "PASS",
              f"duck(stuck+other)={metrics['duck_stuck_other']} ({ducks_pm:.1f}/bot-min), jumps={metrics['jump_total']} ({jumps_pm:.1f}/bot-min)")

    check("movement", "goal_roam_loops",
          "FAIL" if metrics["goal_roam_fail_loops"] > 0 else "PASS",
          f"{metrics['goal_roam_fail_loops']} bot/entity pairs failed >=5x")

    st_tot = metrics["stall_escalate_total"]
    st_s3 = metrics["stall_escalate_stage3"]
    if short_scenario:
        st_lvl = "FAIL" if (st_tot >= 40 or st_s3 >= 10) else ("WARN" if (st_tot >= 15 or st_s3 >= 3) else "PASS")
        st_detail = f"total={st_tot} stage3={st_s3}"
    else:
        bot_min = metrics["alive_s"] / 60.0 if metrics["alive_s"] > 0 else 0.0
        st_pm = (st_tot / bot_min) if bot_min >= 10.0 else 0.0
        st_lvl = ("FAIL" if (st_tot >= 120 or st_s3 >= 25 or st_pm > 1.5)
                  else ("WARN" if (st_tot >= 40 or st_s3 >= 5 or st_pm > 0.5) else "PASS"))
        st_detail = f"total={st_tot} stage3={st_s3}" + (f" ({st_pm:.2f}/bot-min)" if bot_min >= 10.0 else "")
    check("movement", "stall_escalations", st_lvl, st_detail)

    # 2. Combat & infantry
    if snap_info.get("available"):
        enc = snap_info["close_encounters"]
        nod = snap_info["close_no_death"]
        pct = (100.0 * nod / enc) if enc > 0 else 0.0
        lvl = "WARN" if (enc >= 5 and pct > 65.0) else "PASS"
        check("combat", "close_encounters_<600HU", lvl,
              f"{nod}/{enc} without death ({pct:.0f}%)" if enc > 0 else "0 recorded")
    sniper_total = metrics["sniper_scoped"] + metrics["sniper_unscoped"]
    if sniper_total > 0:
        lvl = "FAIL" if metrics["sniper_toggle_fails"] > 0 else ("WARN" if metrics["sniper_unscoped"] > metrics["sniper_scoped"] else "PASS")
        check("combat", "sniper_scope", lvl,
              f"scoped={metrics['sniper_scoped']} unscoped={metrics['sniper_unscoped']} toggle_fails={metrics['sniper_toggle_fails']}")
    check("combat", "seek_medic_sanity",
          "FAIL" if metrics["seek_medic_bad_hp"] > 0 else "PASS",
          f"bad_hp_triggers={metrics['seek_medic_bad_hp']}")
    check("combat", "tactical_reload_loops",
          "FAIL" if metrics["tactical_reload_loops"] > 0 else "PASS",
          f"loops={metrics['tactical_reload_loops']}")

    # 3. Vehicles
    check("vehicles", "no_armour_weapon",
          "FAIL" if metrics["no_armour_weapon"] > 0 else "PASS",
          f"{metrics['no_armour_weapon']} ticks aiming at armour without armour-damaging ammo")
    cv_detail = (
        f"give_ups={metrics['vehicle_give_ups']} cv_lost={metrics['cv_lost']}"
        + (f" target_cv_kills={metrics['target_cv_kills']}" if metrics["target_cv_kills"] > 0 else "")
        + f" stuck_reverses={metrics['vehicle_stuck_reverses']} bail_outs={metrics['vehicle_bail_outs']}"
    )
    check("vehicles", "give_ups_and_cv_lost",
          "FAIL" if (metrics["cv_lost"] > 0 or metrics["vehicle_give_ups"] > 2) else ("WARN" if metrics["vehicle_give_ups"] > 0 else "PASS"),
          cv_detail)
    if snap_info.get("available") and snap_info["vehicle_active_ticks"] > 0:
        cpct = 100.0 * snap_info["vehicle_clump_ticks"] / snap_info["vehicle_active_ticks"]
        check("vehicles", "vehicle_clumping_<320HU",
              "WARN" if cpct > 20.0 else "PASS",
              f"{snap_info['vehicle_clump_ticks']}/{snap_info['vehicle_active_ticks']} multi-vehicle ticks ({cpct:.0f}%)")
    if metrics["mg_engages"] > 0:
        hit_pct = 100.0 * metrics["mg_engages_damaged"] / metrics["mg_engages"]
        check("vehicles", "mg_damage_rate",
              "WARN" if (metrics["mg_engages"] >= 5 and hit_pct < 35.0) else "PASS",
              f"{metrics['mg_engages_damaged']}/{metrics['mg_engages']} dealt damage ({hit_pct:.0f}%)")

    # 4. Commander & economy
    check("commander", "cv_retreat_local",
          "FAIL" if metrics["cv_retreat_far"] > 0 else "PASS",
          f"retreats={metrics['cv_retreats']} far(>3500)={metrics['cv_retreat_far']} max_dist={metrics['cv_retreat_max_dist']:.0f}")
    ref_lvl = ("FAIL" if metrics["refinery_far_assigns"] > 0
               else ("WARN" if metrics["refinery_reassign_far_assigns"] >= 3 else "PASS"))
    check("commander", "refinery_near_engineer",
          ref_lvl,
          f"assigns={metrics['refinery_assigns']} initial_far(>3000)={metrics['refinery_far_assigns']} "
          f"reassign_far={metrics['refinery_reassign_far_assigns']} max_dist={metrics['refinery_max_assign_dist']:.0f}")
    if snap_info.get("available"):
        hover = snap_info["origin_hover_bots"]
        check("commander", "camera_origin_hover",
              "WARN" if hover else "PASS",
              ", ".join(f"#{h['bot_id']}:{h['seconds']}s" for h in hover) if hover else "none")
    if not short_scenario:
        if metrics["match_flow_error"]:
            check("economy", "match_flow", "FAIL", f"parser error: {metrics['match_flow_error']}")
        else:
            mf_n = len(metrics["match_flow_deviations"])
            if mf_n > 0:
                check("economy", "match_flow", "WARN", f"{mf_n} deviation(s)")
            else:
                check("economy", "match_flow", "PASS", "0 deviations")

    # 5. Realism, arbitration smoke detectors & escalations
    check("realism", "field_class_switch_suicide",
          "FAIL" if metrics["class_switch_field_kills"] > 0 else "PASS",
          f"total={metrics['class_switch_kills']} in_field={metrics['class_switch_field_kills']}")
    conflict_top = ", ".join(f"{k}={v}" for k, v in list(metrics["owner_conflicts_by_pair"].items())[:4])
    conflict_sup = (
        f" [logged={metrics['owner_conflicts_logged']} suppressed={metrics['owner_conflicts_suppressed']}]"
        if metrics["owner_conflicts_suppressed"] > 0 else ""
    )
    check("arbitration", "owner_conflicts",
          "FAIL" if metrics["owner_conflicts"] > 0 else "PASS",
          f"{metrics['owner_conflicts']} event(s){conflict_sup}" + (f" ({conflict_top})" if conflict_top else ""))
    clobber_top = ", ".join(f"{k}={v}" for k, v in list(metrics["cmd_clobbers_by_reason"].items())[:4])
    clobber_sup = (
        f" [logged={metrics['cmd_clobbers_logged']} suppressed={metrics['cmd_clobbers_suppressed']}]"
        if metrics["cmd_clobbers_suppressed"] > 0 else ""
    )
    check("arbitration", "cmd_clobbers",
          "FAIL" if metrics["cmd_clobbers_severe"] > 0 else ("WARN" if metrics["cmd_clobbers"] > 0 else "PASS"),
          f"total={metrics['cmd_clobbers']} severe={metrics['cmd_clobbers_severe']}{clobber_sup}" +
          (f" ({clobber_top})" if clobber_top else ""))

    # 6. Performance (includes nav-detour, vehicle-nav, nav-path-slow, nav-vehicle-slow, threat-map us_max)
    cpu_lvl = ("FAIL" if metrics["cpu_max_us"] >= 150000
               else ("WARN" if metrics["cpu_spikes_15ms"] > 10 or metrics["cpu_max_us"] >= 40000 else "PASS"))
    check("perf", "cpu_spikes_>=15ms",
          cpu_lvl,
          f"max={metrics['cpu_max_us']/1000.0:.1f}ms spikes(>=15ms)={metrics['cpu_spikes_15ms']} "
          f"(nav_path_slow={metrics['nav_path_slow']} nav_veh_slow={metrics['nav_vehicle_slow']} "
          f"threat_max={metrics['threat_map_max_us']/1000.0:.2f}ms)")
    # Whole bot frame (rcbot_empires_frame_profile, TODO 27): start lag when all bots leave the spawn.
    check("perf", "bot_frames_>=15ms",
          "WARN" if metrics["bot_frames_15ms"] > 50 or metrics["bot_frame_max_us"] >= 50000 else "PASS",
          f"frames={metrics['bot_frames_15ms']} max={metrics['bot_frame_max_us']/1000.0:.1f}ms")

    # 7. Team plan (TODO 25/31/32): lanes, build-up before the push, lane spawns, all-in defense.
    lane_activity = metrics["lane_escorts"] + metrics["lane_barracks"] + metrics["lane_barracks_walks"]
    if lane_activity > 0 or metrics["buildup_done"]:
        done = ", ".join(f"team{t}@{v:.0f}s" for t, v in sorted(metrics["buildup_done"].items())) or "none"
        lvl = "WARN" if lane_activity > 0 and not metrics["buildup_done"] else "PASS"
        check("teamplan", "lane_buildup", lvl,
              f"escorts={metrics['lane_escorts']} barracks={metrics['lane_barracks']} walks={metrics['lane_barracks_walks']} buildup_done={done}")
    if metrics["spawn_total"] + metrics["spawn_lane"] > 0:
        check("teamplan", "lane_spawns", "PASS",
              f"lane={metrics['spawn_lane']} of {metrics['spawn_total']} spawn selections")
    if metrics["all_defend"] or metrics["vehicle_all_defend"] or metrics["apc_flee"]:
        check("teamplan", "base_defense_all", "PASS",
              f"all_defend={metrics['all_defend']} vehicles_home={metrics['vehicle_all_defend']} apc_flee={metrics['apc_flee']}")
    # Fight flow (TODO 26): very short fights mean stop-and-go restarts.
    if metrics["skirmish_starts"] >= 10:
        check("combat", "skirmish_flow",
              "WARN" if metrics["skirmish_median_secs"] < 2.0 else "PASS",
              f"starts={metrics['skirmish_starts']} switches={metrics['skirmish_switches']} median={metrics['skirmish_median_secs']}s")

    metrics["checks"] = checks
    metrics["fail_count"] = sum(1 for c in checks if c["level"] == "FAIL")
    metrics["warn_count"] = sum(1 for c in checks if c["level"] == "WARN")
    return metrics


def print_report(m):
    print(f"== Bot Quality Audit: {m['run_name']}")
    print(f"   FAIL: {m['fail_count']}  WARN: {m['warn_count']}  "
          f"Kills: {m['kills']}  Deaths: {m['deaths']}  Suic: {m['suicides']}  "
          f"Stall-escalate: {m['stall_escalate_total']}")
    for c in m["checks"]:
        print(f"  [{c['level']:4s}] {c['category']:10s} {c['name']:28s} {c['detail']}")
    if m["stall_escalate_by_who"]:
        top = ", ".join(f"{k}={v}" for k, v in list(m["stall_escalate_by_who"].items())[:8])
        print(f"  Stall breakdown: {top}")
    if m["match_flow_deviations"]:
        print("  Match-flow deviations:")
        for d in m["match_flow_deviations"]:
            print(f"    - {d}")


def print_compare(a, b):
    print(f"== Compare: BASE={a['run_name']}  vs  NEW={b['run_name']}")
    rows = [
        ("FAIL checks", a["fail_count"], b["fail_count"], False),
        ("WARN checks", a["warn_count"], b["warn_count"], False),
        ("Kills", a["kills"], b["kills"], True),
        ("STUCK events", a["stuck_events"], b["stuck_events"], False),
        ("Stuck s", a["stuck_s"], b["stuck_s"], False),
        ("Idle s", a["idle_s"], b["idle_s"], False),
        ("navmesh-stuck", a["navmesh_stuck"], b["navmesh_stuck"], False),
        ("stall-escalate", a["stall_escalate_total"], b["stall_escalate_total"], False),
        ("no-armour-weapon", a["no_armour_weapon"], b["no_armour_weapon"], False),
        ("cv-retreat far", a["cv_retreat_far"], b["cv_retreat_far"], False),
        ("ref-assign far", a["refinery_far_assigns"], b["refinery_far_assigns"], False),
        ("field class-kill", a["class_switch_field_kills"], b["class_switch_field_kills"], False),
        ("vehicle give-ups", a["vehicle_give_ups"], b["vehicle_give_ups"], False),
        ("goal-roam loops", a["goal_roam_fail_loops"], b["goal_roam_fail_loops"], False),
        ("owner-conflicts", a.get("owner_conflicts", 0), b.get("owner_conflicts", 0), False),
        ("cmd-clobbers", a.get("cmd_clobbers", 0), b.get("cmd_clobbers", 0), False),
        ("nav-path-slow", a.get("nav_path_slow", 0), b.get("nav_path_slow", 0), False),
        ("nav-veh-slow", a.get("nav_vehicle_slow", 0), b.get("nav_vehicle_slow", 0), False),
        ("CPU max (ms)", round(a["cpu_max_us"] / 1000.0, 1), round(b["cpu_max_us"] / 1000.0, 1), False),
        ("bot frames>=15ms", a.get("bot_frames_15ms", 0), b.get("bot_frames_15ms", 0), False),
        ("skirmish median s", a.get("skirmish_median_secs", 0.0), b.get("skirmish_median_secs", 0.0), True),
        ("lane escorts", a.get("lane_escorts", 0), b.get("lane_escorts", 0), True),
        ("lane barracks", a.get("lane_barracks", 0), b.get("lane_barracks", 0), True),
    ]
    sa, sb = a.get("snapshots", {}), b.get("snapshots", {})
    if sa.get("available") and sb.get("available"):
        pa = round(100.0 * sa["close_no_death"] / sa["close_encounters"], 1) if sa["close_encounters"] else 0.0
        pb = round(100.0 * sb["close_no_death"] / sb["close_encounters"], 1) if sb["close_encounters"] else 0.0
        rows.append(("close<600 no-death%", pa, pb, False))
    for label, va, vb, higher_better in rows:
        if va == vb:
            mark = "="
        elif (vb > va) == higher_better:
            mark = "▲"
        else:
            mark = "▼"
        print(f"  {label:20s} {str(va):>8s} -> {str(vb):<8s} {mark}")


def main():
    ap = argparse.ArgumentParser(description="Automated RCBot2-Empires bot quality audit.")
    ap.add_argument("run_dir", nargs="?", help="Run directory containing server.log")
    ap.add_argument("--session", help="Explicit recorder session directory")
    ap.add_argument("--compare", nargs=2, metavar=("BASE_RUN", "NEW_RUN"),
                    help="Compare two run directories side by side")
    ap.add_argument("--json", action="store_true", help="Output JSON instead of text")
    ap.add_argument("--no-fail", action="store_true", help="Always exit 0 (report only)")
    ap.add_argument("--short", action="store_true", help="Short scenario run (skip MATCH_FLOW checks)")
    args = ap.parse_args()

    if args.compare:
        a = audit_run(args.compare[0])
        b = audit_run(args.compare[1])
        if args.json:
            print(json.dumps({"base": a, "new": b}, indent=2))
        else:
            print_compare(a, b)
        return 0

    if not args.run_dir:
        ap.error("provide RUN_DIR or --compare BASE_RUN NEW_RUN")

    res = audit_run(args.run_dir, session_override=args.session, short_scenario=args.short)
    if args.json:
        print(json.dumps(res, indent=2))
    else:
        print_report(res)
    if not args.no_fail and res["fail_count"] > 0:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
