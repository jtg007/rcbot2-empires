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

    print("quality audit tests PASS")


if __name__ == "__main__":
    main()
