#!/usr/bin/env python3
"""Offline unit tests for scripts/dev_quality_audit.py."""
import json
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dev_quality_audit as qa


def expect(cond, msg):
    if not cond:
        print(f"FAIL: {msg}", file=sys.stderr)
        sys.exit(1)


def main():
    with tempfile.TemporaryDirectory() as tmp:
        # 1. Bad run: triggers key FAIL checks (no-armour-weapon, far CV retreat,
        #    field class-switch kill, far refinery assign, bad seek-medic, reload loop, roam loop).
        bad_dir = os.path.join(tmp, "bad-run")
        ses_dir = os.path.join(tmp, "bad-ses")
        os.makedirs(bad_dir)
        os.makedirs(ses_dir)
        with open(os.path.join(bad_dir, "summary.txt"), "w") as f:
            f.write(
                "TOTAL  6000  500000  25  3  250  1200  4  20  3  0\n"
                "Crashes: none\n"
                f"Session: {ses_dir}\n"
            )
        with open(os.path.join(bad_dir, "server.log"), "w") as f:
            f.write(
                "[RCBOT2] vehicle fire userid=22 target=227 infantry=0 dist=1061 buttons= why=no-armour-weapon\n"
                "[RCBOT2] commander-cv retreat userid=4 reason=enemy-vehicle hp=0/0 threat_dist=1500 from=(10000 -5000 24) to=(8000 8100 28)\n"
                "[RCBOT2] class-switch kill userid=12 team=2 squad=1 squad_engineers=1 field=2 quota=3 since_spawn=57.6 spawn_dist=812\n"
                "[RCBOT2] commander-econ assign building=250 class=emp_building_refinery health=50/150 engineer_userid=11 requested=1 try=1 tier=core job=idle builder=1/1 dist=7800\n"
                "[RCBOT2] seek-medic start userid=5 engineer=3 hp=0/100 dist=500\n"
                "[RCBOT2] tactical-reload userid=3 weapon=weapon_emp_imp_smg2 clip=10/40 reserve=80 quiet=5.0\n"
                "[RCBOT2] tactical-reload userid=3 weapon=weapon_emp_imp_smg2 clip=10/40 reserve=80 quiet=5.0\n"
                "[RCBOT2] tactical-reload userid=3 weapon=weapon_emp_imp_smg2 clip=10/40 reserve=80 quiet=5.0\n"
                "[RCBOT2] tactical-reload userid=3 weapon=weapon_emp_imp_smg2 clip=10/40 reserve=80 quiet=5.0\n"
                "[RCBOT2] goal-roam fail userid=9 type=defend entity=444 class=emp_building_armory reason=route-ended\n"
                "[RCBOT2] goal-roam fail userid=9 type=defend entity=444 class=emp_building_armory reason=route-ended\n"
                "[RCBOT2] goal-roam fail userid=9 type=defend entity=444 class=emp_building_armory reason=route-ended\n"
                "[RCBOT2] goal-roam fail userid=9 type=defend entity=444 class=emp_building_armory reason=route-ended\n"
                "[RCBOT2] goal-roam fail userid=9 type=defend entity=444 class=emp_building_armory reason=route-ended\n"
                "[RCBOT_DIAG] owner-conflict userid=2 phase=handleWeapons winner=build_assignment second=turret_refinery count=2 active=build_assignment+turret_refinery suppressed=0\n"
                "[RCBOT_DIAG] cmd-clobber userid=4 owner=commander_move reason=attack-stripped before_btn=0x1 after_btn=0x0 stripped=0x1 move=(320,0)->(320,0) view=(0.0,90.0)->(0.0,90.0) enemy=1 ladder=0 conflict=0 suppressed=0\n"
            )
        # Snapshots: 2 bots pass within 200 HU without either dying + 2 friendly vehicles clumped + origin hover.
        with open(os.path.join(ses_dir, "snapshots.jsonl"), "w") as f:
            for k in range(50):
                t = k * 1.5
                # Origin-hovering commander (bot 2)
                f.write(json.dumps({"game_time": t, "bot_id": 2, "team": 2, "alive": True, "health": 100,
                                    "position": [4.0, -51.0, 40.0], "vehicle_entity": None}) + "\n")
                # Close encounter at t=3..6, separated later, neither dies
                x1 = 1000.0 if k in (2, 3) else 5000.0
                f.write(json.dumps({"game_time": t, "bot_id": 3, "team": 2, "alive": True, "health": 100,
                                    "position": [x1, 1000.0, 20.0], "vehicle_entity": None}) + "\n")
                f.write(json.dumps({"game_time": t, "bot_id": 4, "team": 3, "alive": True, "health": 100,
                                    "position": [1150.0, 1000.0, 20.0], "vehicle_entity": None}) + "\n")
                # Two friendly vehicles 150 HU apart
                f.write(json.dumps({"game_time": t, "bot_id": 5, "team": 2, "alive": True, "health": 100,
                                    "position": [3000.0, 3000.0, 20.0], "vehicle_entity": 300}) + "\n")
                f.write(json.dumps({"game_time": t, "bot_id": 6, "team": 2, "alive": True, "health": 100,
                                    "position": [3150.0, 3000.0, 20.0], "vehicle_entity": 301}) + "\n")

        bad = qa.audit_run(bad_dir)
        levels = {c["name"]: c["level"] for c in bad["checks"]}
        expect(levels["no_armour_weapon"] == "FAIL", "detects no-armour-weapon")
        expect(levels["cv_retreat_local"] == "FAIL", "detects 13,000 HU CV retreat")
        expect(levels["field_class_switch_suicide"] == "FAIL", "detects field class-switch kill")
        expect(levels["refinery_near_engineer"] == "FAIL", "detects far refinery assignment")
        expect(levels["seek_medic_sanity"] == "FAIL", "detects dead seek-medic trigger")
        expect(levels["tactical_reload_loops"] == "FAIL", "detects tactical-reload loop")
        expect(levels["goal_roam_loops"] == "FAIL", "detects goal-roam fail loop")
        expect(levels["stuck_share"] == "FAIL", "detects high stuck share")
        expect(levels["idle_share"] == "FAIL", "detects high idle share")
        expect(levels["owner_conflicts"] == "FAIL", "detects owner-conflict")
        expect(levels["cmd_clobbers"] == "FAIL", "detects severe cmd-clobber")
        expect(bad["owner_conflicts"] == 1 and bad["cmd_clobbers"] == 1 and bad["cmd_clobbers_severe"] == 1,
               "counts owner-conflicts and severe cmd-clobbers")
        expect(levels["camera_origin_hover"] == "WARN", "detects origin-hovering commander")
        expect(levels["vehicle_clumping_<320HU"] == "WARN", "detects vehicle clumping")
        expect(bad["snapshots"]["close_encounters"] == 1 and bad["snapshots"]["close_no_death"] == 1,
               "counts close encounter without death")

        # 2. Clean run: 0 FAILs.
        good_dir = os.path.join(tmp, "good-run")
        os.makedirs(good_dir)
        with open(os.path.join(good_dir, "summary.txt"), "w") as f:
            f.write("TOTAL  6000  650000  12  1  30  300  15  18  2  0\nCrashes: none\n")
        with open(os.path.join(good_dir, "server.log"), "w") as f:
            f.write(
                "[RCBOT2] commander-cv retreat userid=4 reason=enemy-vehicle hp=0/0 threat_dist=1500 from=(10000 -5000 24) to=(11500 -5500 24)\n"
                "[RCBOT2] class-switch kill userid=3 team=2 squad=0 squad_engineers=0 field=0 quota=1 since_spawn=5.0 spawn_dist=100\n"
                "[RCBOT2] commander-econ assign building=230 class=emp_building_refinery health=50/150 engineer_userid=4 requested=1 try=1 tier=core job=idle builder=1/1 dist=943\n"
                "[RCBOT2] sniper shot userid=4 target=5 dist=1400 scoped=1 state_known=1 shots=1 toggle_fails=0\n"
            )
        good = qa.audit_run(good_dir)
        expect(good["fail_count"] == 0, f"clean run has 0 FAILs (got {good['fail_count']})")
        good_levels = {c["name"]: c["level"] for c in good["checks"]}
        expect(good_levels["owner_conflicts"] == "PASS" and good_levels["cmd_clobbers"] == "PASS",
               "clean run passes arbitration checks")

        # 2b. Non-severe cmd-clobber (e.g. view-overridden) warns without failing.
        warn_dir = os.path.join(tmp, "warn-clobber-run")
        os.makedirs(warn_dir)
        with open(os.path.join(warn_dir, "summary.txt"), "w") as f:
            f.write("TOTAL  6000  650000  12  1  30  300  15  18  2  0\nCrashes: none\n")
        with open(os.path.join(warn_dir, "server.log"), "w") as f:
            f.write(
                "[RCBOT_DIAG] cmd-clobber userid=3 owner=vehicle reason=view-overridden before_btn=0x0 after_btn=0x0 stripped=0x0 move=(0,0)->(0,0) view=(-5.7,137.1)->(0.0,0.0) enemy=0 ladder=0 conflict=0 suppressed=0\n"
            )
        warn_res = qa.audit_run(warn_dir)
        warn_levels = {c["name"]: c["level"] for c in warn_res["checks"]}
        expect(warn_levels["owner_conflicts"] == "PASS", "no owner-conflict passes")
        expect(warn_levels["cmd_clobbers"] == "WARN", "non-severe cmd-clobber warns")
        expect(warn_res["cmd_clobbers"] == 1 and warn_res["cmd_clobbers_severe"] == 0,
               "tracks non-severe cmd-clobber counts")

        # 3. Team plan package (TODO 25-32): lanes, build-up, fight flow, frames, lane spawns, all-in defense.
        plan_dir = os.path.join(tmp, "plan-run")
        os.makedirs(plan_dir)
        with open(os.path.join(plan_dir, "summary.txt"), "w") as f:
            f.write("TOTAL  6000  650000  12  1  30  300  15  18  2  0\nCrashes: none\n")
        lines = [
            "[RCBOT2] commander-econ lane-escort team=2 lane=1 engineer_userid=5 res_index=3 point=(1 2 3) cv_distance=4000 fraction=0.30",
            "[RCBOT2] commander-econ lane-barracks team=2 lane=1 uid=5 eng=1 pos=(1 2 3) fraction=0.45",
            "[RCBOT2] commander-econ lane-barracks-walk team=3 lane=2 engineer_userid=8 goal=(1 2 3) fraction=0.44",
            "[RCBOT2] team-director team=2 buildup-done t=312 lanes=2 refinery_lanes=2 forward_barracks=2",
            "[RCBOT2] spawn-select lane userid=5 lane=1 spawn_id=40 at=(1 2) front=900",
            "[RCBOT2] spawn-select userid=5 team=2 class=1 reason=lane spawn_id=40 dist_front=900 cands=3 enabled=3 apcs=0 base_attack=0 ids=40",
            "[RCBOT2] spawn-select userid=6 team=2 class=1 reason=base spawn_id=32 dist_front=9000 cands=3 enabled=3 apcs=0 base_attack=0 ids=32",
            "[RCBOT2] team-director team=3 all-defend start vehicles=2 t=500",
            "[RCBOT2] vehicle all-defend userid=9 veh=300 home=(1 2 3) dist=6000",
            "[RCBOT2] vehicle apc-flee userid=10 veh=301 lost=90/800 in=3.0s pos=(1 2 3)",
            "[RCBOT2] bot-frame us=61000 think_us=50000 move_us=11000 bots=31 top=5:9000/8000,6:7000/6000,7:5000/4000",
        ]
        for k in range(10):
            lines.append(f"[RCBOT2] skirmish start userid={k} enemy_userid=20 dist=600 band=300-900 class=1 vehicle=0 flank=0 rear=0")
            lines.append(f"[RCBOT2] skirmish end userid={k} reason=enemy-far secs=1.{k} steps=1 blocked=0 pauses=0 covers=1 odds_back=0 flanks=0 rear=0 class_mode=0")
        lines.append("[RCBOT2] skirmish switch userid=1 enemy_userid=21 dist=500 secs=3.0")
        with open(os.path.join(plan_dir, "server.log"), "w") as f:
            f.write("\n".join(lines) + "\n")
        plan = qa.audit_run(plan_dir)
        levels = {c["name"]: c["level"] for c in plan["checks"]}
        expect(plan["lane_escorts"] == 1 and plan["lane_barracks"] == 1 and plan["lane_barracks_walks"] == 1,
               "counts lane escorts, barracks and walks separately")
        expect(plan["buildup_done"] == {"2": 312.0} and levels["lane_buildup"] == "PASS", "reads build-up end per team")
        expect(plan["spawn_lane"] == 1 and plan["spawn_total"] == 2, "counts lane spawns against all spawn selections")
        expect(plan["all_defend"] == 1 and plan["vehicle_all_defend"] == 1 and plan["apc_flee"] == 1, "counts all-in defense and APC flee")
        expect(plan["bot_frames_15ms"] == 1 and plan["bot_frame_max_us"] == 61000 and levels["bot_frames_>=15ms"] == "WARN",
               "slow bot frame over 50 ms warns")
        expect(plan["skirmish_starts"] == 10 and plan["skirmish_switches"] == 1 and plan["skirmish_median_secs"] < 2.0 and
               levels["skirmish_flow"] == "WARN", "short fights (median < 2 s) warn")
        nobuild_dir = os.path.join(tmp, "nobuild-run")
        os.makedirs(nobuild_dir)
        with open(os.path.join(nobuild_dir, "summary.txt"), "w") as f:
            f.write("TOTAL  6000  650000  12  1  30  300  15  18  2  0\nCrashes: none\n")
        with open(os.path.join(nobuild_dir, "server.log"), "w") as f:
            f.write(lines[0] + "\n")
        nobuild = qa.audit_run(nobuild_dir)
        expect({c["name"]: c["level"] for c in nobuild["checks"]}["lane_buildup"] == "WARN",
               "lanes active but build-up never finished warns")

        # 4. Etappe 2 blind-spot regression tests:
        # 4a. MATCH_FLOW VIOLATION (R3/R4), multi-level split_levels(), and parser error visibility.
        mf_dir = os.path.join(tmp, "match-flow-run")
        os.makedirs(mf_dir)
        with open(os.path.join(mf_dir, "server.log"), "w") as f:
            f.write(
                # Map 1: clean short opening before map change
                "[RCBOT2] match-flow event=start t=0 curtime=1\n"
                "[RCBOT2] match-flow state t=10 team=2 tickets=300 res=200 research=active built=ref:1,radar:0,vf:0,bar:1,arm:0,pad:0 raw=ref:0,radar:0,vf:0,bar:0,arm:0,pad:0 rawlist=- vehicles=0 phase=PUSH\n"
                # Map 2: clock resets to t=0; team 2 hoards with research=idle for 240s -> R4 VIOLATION
                "[RCBOT2] match-flow event=start t=0 curtime=500\n"
                "[RCBOT2] match-flow state t=60 team=2 tickets=300 res=1200 research=idle built=ref:1,radar:1,vf:1,bar:1,arm:0,pad:0 raw=ref:0,radar:0,vf:0,bar:0,arm:0,pad:0 rawlist=- vehicles=0 phase=PUSH\n"
                "[RCBOT2] match-flow state t=300 team=2 tickets=300 res=1200 research=idle built=ref:1,radar:1,vf:1,bar:1,arm:0,pad:0 raw=ref:0,radar:0,vf:0,bar:0,arm:0,pad:0 rawlist=- vehicles=0 phase=PUSH\n"
            )
        mf = qa.audit_run(mf_dir)
        mf_levels = {c["name"]: c["level"] for c in mf["checks"]}
        expect(mf_levels["match_flow"] == "WARN", "MATCH_FLOW VIOLATION surfaces as WARN")
        expect(any("VIOLATION" in d and "[map 2]" in d for d in mf["match_flow_deviations"]),
               f"captures VIOLATION with multi-map prefix (got {mf['match_flow_deviations']})")
        expect(mf["crashes"] == "none (log-only)" and mf_levels["crashes"] == "PASS",
               "clean log-only run without summary.txt passes as none (log-only)")

        bad_flow = os.path.join(tmp, "BROKEN_FLOW.md")
        with open(bad_flow, "w") as f:
            f.write("# incomplete table with missing keys\n")
        mf_err = qa.audit_run(mf_dir, flow_path=bad_flow)
        mf_err_levels = {c["name"]: c["level"] for c in mf_err["checks"]}
        expect(mf_err["match_flow_error"] is not None and mf_err_levels["match_flow"] == "FAIL",
               "MATCH_FLOW parser error fails visibly instead of being swallowed")

        # 4b. Direct server.log crash detection without summary.txt (DEV_NO_RECORDER=1),
        #     plus SM exceptions, viewangles non-finite, void-suicide, engine errors, and warnings.
        sec_dir = os.path.join(tmp, "safety-run")
        os.makedirs(sec_dir)
        with open(os.path.join(sec_dir, "server.log"), "w") as f:
            f.write(
                "Segmentation fault (core dumped)\n"
                "L 12/07/2026 - 12:00:01: [SM] Exception reported: Client index 0 is invalid\n"
                "L 12/07/2026 - 12:00:01: [SM] Blaming: rcbot2_empires.smx\n"
                "[RCBOT2] viewangles non-finite bot=NF_01 axis=0 angles=(nan 0.0 0.0)\n"
                "[RCBOT2] void-suicide userid=7 pos=(0 0 -9000)\n"
                "Failed to load plugin addons/rcbot2/bin/rcbot.2.sdk2013.so: undefined symbol: _ZN11CBotEmpires3FooEv\n"
                "[RCBOT2] WARNING: unknown game binary, Linux-only offset features are OFF\n"
                "DataTable warning: player: Out-of-range value\n"
            )
        sec = qa.audit_run(sec_dir, short_scenario=True)
        sec_levels = {c["name"]: c["level"] for c in sec["checks"]}
        expect(sec_levels["crashes"] == "FAIL" and sec["log_crashes"] == 1,
               "detects crash in server.log without summary.txt")
        expect(sec_levels["sm_exceptions"] == "FAIL" and sec["sm_exceptions"] == 1,
               "detects SM exception + Blaming as 1 exception")
        expect(sec_levels["viewangles_non_finite"] == "FAIL" and sec["viewangles_non_finite"] == 1,
               "detects viewangles non-finite")
        expect(sec_levels["void_suicide"] == "FAIL" and sec["void_suicides"] == 1,
               "detects void-suicide")
        expect(sec_levels["engine_plugin_errors"] == "FAIL" and sec["engine_plugin_errors"] == 1,
               "detects Failed to load plugin / undefined symbol")
        expect(sec_levels["log_warnings"] == "WARN" and sec["rcbot_warnings"] == 1 and sec["datatable_warnings"] == 1,
               "surfaces RCBOT2 WARNING and DataTable warning as WARN")

        # 4c. nav-path-slow, nav-vehicle-slow, threat-map us_max, suppressed counts, and stall-escalate storm.
        perf_dir = os.path.join(tmp, "perf-suppressed-run")
        os.makedirs(perf_dir)
        stall_lines = [
            f"[RCBOT2] stall-escalate who=vehicle stage=3 reason=pad-no-progress-give-up userid=3 veh=500 stalls={i}"
            for i in range(10)
        ]
        with open(os.path.join(perf_dir, "server.log"), "w") as f:
            f.write(
                "[RCBOT2] nav-path-slow us=185000 nearest_us=100 astar_us=184000 detour_us=900 cost_calls=90000 astar_ok=1 result=0 start_area=1 goal_area=2 from=(0 0 0) to=(100 0 0) dist=100 userid=2\n"
                "[RCBOT2] nav-vehicle-slow us=31200 passes=1 full=1 snapped=0 strict_hit=0 allow_partial=1 from=(0 0) to=(100 0)\n"
                "[RCBOT2] threat-map team=2 updates=20 us_avg=5000.0 us_max=42000.4 sources=5 peak=3.0 hot=10 blocks=0\n"
                "[RCBOT_DIAG] owner-conflict userid=2 phase=handleWeapons winner=a second=b count=2 active=a+b suppressed=9\n"
                "[RCBOT_DIAG] cmd-clobber userid=4 owner=commander_move reason=attack-stripped before_btn=0x1 after_btn=0x0 stripped=0x1 move=(0,0)->(0,0) view=(0,0)->(0,0) enemy=1 ladder=0 conflict=0 suppressed=4\n"
                + "\n".join(stall_lines) + "\n"
            )
        perf = qa.audit_run(perf_dir, short_scenario=True)
        perf_levels = {c["name"]: c["level"] for c in perf["checks"]}
        expect(perf["nav_path_slow"] == 1 and perf["nav_path_slow_max_us"] == 185000,
               "parses nav-path-slow")
        expect(perf["nav_vehicle_slow"] == 1 and perf["nav_vehicle_slow_max_us"] == 31200,
               "parses nav-vehicle-slow")
        expect(perf["threat_map_max_us"] == 42000, "parses threat-map us_max")
        expect(perf["cpu_spikes_15ms"] == 3 and perf_levels["cpu_spikes_>=15ms"] == "FAIL",
               "severe nav-path-slow (>=150ms) fails cpu_spikes_>=15ms")
        expect(perf["owner_conflicts"] == 10 and perf["owner_conflicts_logged"] == 1 and perf["owner_conflicts_suppressed"] == 9,
               "includes suppressed count in owner_conflicts")
        expect(perf["cmd_clobbers"] == 5 and perf["cmd_clobbers_severe"] == 5 and perf["cmd_clobbers_suppressed"] == 4,
               "includes suppressed count in cmd_clobbers and cmd_clobbers_severe")
        expect(perf["stall_escalate_total"] == 10 and perf["stall_escalate_stage3"] == 10 and perf_levels["stall_escalations"] == "FAIL",
               "stage=3 stall-escalate storm fails stall_escalations")

        # 4d. refinery_near_engineer separates fresh try=1 placement (FAIL) from orphan reassign / damage repair.
        ref_dir = os.path.join(tmp, "ref-reassign-run")
        os.makedirs(ref_dir)
        with open(os.path.join(ref_dir, "server.log"), "w") as f:
            f.write(
                "[RCBOT2] commander-econ assign building=174 class=emp_building_refinery health=50/150 engineer_userid=3 requested=1 try=1 tier=core job=idle builder=1/1 dist=1432 wished=0\n"
                "[RCBOT2] commander-econ assign building=174 class=emp_building_refinery health=130/150 engineer_userid=9 requested=1 try=2 tier=front job=idle builder=1/1 dist=7514 wished=0\n"
                "[RCBOT2] commander-econ assign building=616 class=emp_building_refinery health=142/150 engineer_userid=9 requested=1 try=1 tier=front job=idle builder=1/1 dist=6136 wished=0\n"
            )
        ref_res = qa.audit_run(ref_dir, short_scenario=True)
        ref_levels = {c["name"]: c["level"] for c in ref_res["checks"]}
        expect(ref_levels["refinery_near_engineer"] == "PASS",
               "orphan try>=2 reassign and damaged front-tier repair do not FAIL refinery_near_engineer")
        expect(ref_res["refinery_far_assigns"] == 0 and ref_res["refinery_reassign_far_assigns"] == 2,
               "tracks initial_far separately from reassign_far")

        # 4e. Short-scenario unmanned target-CV combat kill (water=0, no commander, kind=cv goal) passes,
        #     while drowned CVs (water=1), active-commander CVs, or full-match cv-lost strictly FAIL.
        tgt_cv_dir = os.path.join(tmp, "short-target-cv-kill")
        os.makedirs(tgt_cv_dir)
        with open(os.path.join(tgt_cv_dir, "server.log"), "w") as f:
            f.write(
                "[RCBOT2] vehicle goal userid=3 kind=cv at=(-608 -12990 -146) dist=19611 fair=1\n"
                "[RCBOT2] match-flow event=cv-lost t=171 team=2 at=(-619 -12987 -146) water=0\n"
            )
        tgt_short = qa.audit_run(tgt_cv_dir, short_scenario=True)
        expect({c["name"]: c["level"] for c in tgt_short["checks"]}["give_ups_and_cv_lost"] == "PASS" and
               tgt_short["cv_lost"] == 0 and tgt_short["target_cv_kills"] == 1,
               "short attack drill destroying unmanned enemy target CV (water=0) passes as target_cv_kills=1")
        tgt_full = qa.audit_run(tgt_cv_dir, short_scenario=False)
        expect({c["name"]: c["level"] for c in tgt_full["checks"]}["give_ups_and_cv_lost"] == "FAIL" and
               tgt_full["cv_lost"] == 1,
               "full match cv-lost still strictly FAILs")

        drown_cv_dir = os.path.join(tmp, "short-drowned-cv")
        os.makedirs(drown_cv_dir)
        with open(os.path.join(drown_cv_dir, "server.log"), "w") as f:
            f.write(
                "[RCBOT2] vehicle goal userid=3 kind=cv at=(-608 -12990 -146) dist=19611 fair=1\n"
                "[RCBOT2] match-flow event=cv-lost t=90 team=2 at=(-619 -12987 -146) water=1\n"
            )
        drown_short = qa.audit_run(drown_cv_dir, short_scenario=True)
        expect({c["name"]: c["level"] for c in drown_short["checks"]}["give_ups_and_cv_lost"] == "FAIL" and
               drown_short["cv_lost"] == 1,
               "drowned CV (water=1) strictly FAILs even in short scenarios")

        cmd_cv_dir = os.path.join(tmp, "short-active-commander-cv-lost")
        os.makedirs(cmd_cv_dir)
        with open(os.path.join(cmd_cv_dir, "server.log"), "w") as f:
            f.write(
                "[RCBOT2] commander-econ seat attempt=1 team=2 userid=3\n"
                "[RCBOT2] vehicle goal userid=4 kind=cv at=(-608 -12990 -146) dist=19611 fair=1\n"
                "[RCBOT2] match-flow event=cv-lost t=150 team=2 at=(-619 -12987 -146) water=0\n"
            )
        cmd_short = qa.audit_run(cmd_cv_dir, short_scenario=True)
        expect({c["name"]: c["level"] for c in cmd_short["checks"]}["give_ups_and_cv_lost"] == "FAIL" and
               cmd_short["cv_lost"] == 1,
               "active-commander CV lost strictly FAILs even in short scenarios")

    print("quality audit tests PASS")


if __name__ == "__main__":
    main()
