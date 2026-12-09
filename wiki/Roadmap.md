# Roadmap

Source: [docs/OPEN_WORK.md](../docs/OPEN_WORK.md) (authoritative public priority order and run references). Snapshot: **2026-12-09**. Prioritization rule: what a player notices in 10-bot 1× matches (`emp_crossroads`, `emp_palmbay`) comes first; park a topic with a one-line finding after about one session without measurable gain.

## Current baseline (2026-12-09)

- **Offline unit tests:** `scripts/run_unit_tests.sh` **77/77 PASS**; `scripts/run_updater_tests.sh --live` **41/41 PASS**.
- **Regression suite:** `scripts/dev_check.sh` **6/6 PASS** (`unit` + `chain`, `long-move`, `pad`, `turret`, `revive`); `scripts/check_sourcemod.sh --require` **PASS** (0 errors, 0 warnings); `0` undefined Empires symbols, MSVC-clean.
- **1× match verification (08.–09.12., `emp_crossroads`, `emp_coast`, `emp_palmbay`, `emp_canyon`, `emp_mvalley`, `emp_rainbowroad_b4`):** **0 crashes**, **`owner_conflicts=0`**, **`cmd_clobbers severe=0`**, **`vehicle give-up=0`**, **`cv_lost=0`**, **`no_armour_weapon=0`**, **`stuck_share=0.0%`** across the latest 1× verification matches (`emp_coast` 14b 8m `20261209-144424`: `wall-chain-lost=0`, `rpg-shot 3/3` at 2481–2861 HU, `sniper_scope 3/3 (toggle_fails=0)`; `emp_crossroads` 10b 10m real-econ `20261209-153109`: NF/BE M1 OK `0:23/0:27`, `last-exit-respawn=0`, `stage3=0`, `p99=2.98 ms`).
- **Completed milestones (Nov–Dec 2026):**
  - Central `EmpiresActionOwner` arbitration (including `SQUAD_SPATIAL_MOVE`, `MEDIC_SEEK_WAIT`, `preserveKitOnWalk`, unified `PreemptionPlan` incl. `clearUseBuild`, 66-Hz HE/RPG overlays), modular vehicle/commander split, binary-heap A\* & directed Tarjan-SCC reachability, terrain-following `PlanDetourFast`.
  - Full infantry combat & squad stack (`bot_empires_skirmish.cpp`, `rcbot_empires_squad_doctrine`, `rcbot_empires_group_push`, `rcbot_empires_squad_cohesion`, `rcbot_empires_tactical_callouts`, Scout hide/flank/binos/scoped sniper, Grenadier RPG vehicle-center lock / mortar / road mines, Rifleman HE frag & sticky grenades, Engineer deployables/wall chains/turret upgrades/seismics/heal/revive).
  - Terrain & chokepoint vehicle steering (`TODO 48`): map-load NavMesh clearance distance-field, curved chassis turning-arc tentacles in `ctx-steer`/K-Turn/`Reverse-Retreat`, Pure-Pursuit lookahead, throttle-crawl & slope-slide stall watches, bounded 1-/2-step curved `local-escape` with breadcrumb backtracking, and `<= 1400 HU` `VEHICLE_CLIP_BLOCKED` gating.
  - Opening economy & fair intel: lane opening build order placing Refineries 1/2 + outer lane refineries and coupled lane Forward Barracks before Radar, immediate engineer-quota re-check on CV entry & zero-engineer Radar unblocking, scaled fair building/CV sight (`4800 HU` + `+150 HU` probe), and terrain-projected Spawn-APC cover-parking & flank staging.
  - Map coverage & special cases: 22/22 multiplayer navmeshes, `emp_dmz_b1` crouch-jump rescue & gated-flag suppression (`5.16`), `emp_slaughtered` built-stair probe (`5.17`), `emp_rainbowroad_b4` off-navmesh void-floor & turret rim floor guards, steep-curb last-exit protection, and training-map / sudden-death crash-free smokes.
  - Portability, ops & player interaction: SendProp/DataMap reads (`6.9`), geometric Windows commander placement fallback, zero-dependency Linux & Windows server updaters (`scripts/update_rcbot2.sh`, `scripts/update_rcbot2.ps1`) attached to GitHub Releases, update-safe SourceMod idle standby (`sm_rcbot_idle_standby`), `!votebots` majority vote with auto-default (`sm_rcbot_votebots_enabled -1`), portable pre-round bot commander voting (`rcbot_empires_commander_vote`), and human tank-spotting priority for Grenadiers (`rcbot_empires_human_tank_spot_priority`).

## Open priorities

| Area | Status | Next step |
|---|---|---|
| **Live human playtest** | Open | Verify recent human-facing features and 09.12. fixes in a real player session: `/botmenu` & `!votebots`, pre-round bot commander voting with human priority, human tank spotting -> Grenadier RPG/mortar response, human ammo calls & proactive resupply, human commander orders & CV handover, horn boarding / squad ride-along, squad-chat `revive` & `!sl`, EngiBot free tickets & round-start count, `TODO 48` terrain driving, opening Refs+Forward Barracks order, refinery wall chains, and `emp_rainbowroad_b4` bridge combat. |
| **Map & match edge cases** | Open | `emp_mvalley` infantry dam-ramp crossing, `emp_slaughtered` full match, full sudden-death round switch, 22-bot `be_gate1` congestion (`3.16b`), natural Lawliet match trigger (`5.14b`). |
| **Remaining Linux-only minor offsets** | Open | Optional Windows/update porting for revive skill/ragdoll origin, EngiBot team-ledger deduction, engineer rank skills, and direct wages transfer without `sm_give` (all safely guarded off on Windows; see [Windows](Windows.md)). |

## Parked (no measured gain, reopen on evidence)

- `3.12` Crossroads repair-pad entrance timeouts, `3.15` Rainbowroad corner `(-7461, -911)`, experimental local vehicle maneuvers (`rcbot_empires_vehicle_maneuvers 0`), build-site spectator camera, commander walling/recycling/artillery.

For detailed item histories, run folders and measurements, see [docs/OPEN_WORK.md](../docs/OPEN_WORK.md).
