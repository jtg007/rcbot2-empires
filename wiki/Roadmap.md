# Roadmap

Source: [docs/OPEN_WORK.md](../docs/OPEN_WORK.md) (authoritative public priority order and run references). Snapshot: **2026-12-08**. Prioritization rule: what a player notices in 10-bot 1× matches (`emp_crossroads`, `emp_palmbay`) comes first; park a topic with a one-line finding after about one session without measurable gain.

## Current baseline (2026-12-08)

- **Offline unit tests:** `scripts/run_unit_tests.sh` **65/65 PASS**.
- **Regression suite:** `scripts/dev_check.sh` **6/6 PASS** (`unit` + `chain`, `long-move`, `pad`, `turret`, `revive`); `scripts/dev_quality.sh fast` **9/9** all **`0 FAIL, 0 WARN`**.
- **1× match acceptance (`milestone-20261208-post-b3`, 14 runs incl. 10-bot real-economy `emp_crossroads`/`emp_palmbay`/`emp_canyon`, `emp_mvalley` 10b, and `emp_rainbowroad_b4` 24b):** **0 crashes**, **`owner_conflicts=0`**, **`cmd_clobbers severe=0`**, **`vehicle give-up=0`**, **`cv_lost=0`**, **`no_armour_weapon=0`** across all 14/14 runs; `emp_canyon` `0 FAIL`; `emp_rainbowroad_b4` 24b NF/BE VFs built in 44 s / 52 s with 16 vehicles fielded, `0× emp_comm_restrict` fire-blocks, and `cpu_max=11.3 ms`; `emp_mvalley` both dam ramps autonomously built to `400/400 HP` and unlocked with 0 vehicles routing onto the dead-end dam.
- **Completed milestones (Nov–Dec 2026):**
  - Central `EmpiresActionOwner` arbitration (including `SQUAD_SPATIAL_MOVE`, `MEDIC_SEEK_WAIT`, unified `PreemptionPlan`, 66-Hz HE/RPG overlays), modular vehicle/commander split, binary-heap A\* & directed Tarjan-SCC reachability, terrain-following `PlanDetourFast`.
  - Full infantry combat & squad stack (`bot_empires_skirmish.cpp`, `rcbot_empires_group_push`, `rcbot_empires_squad_cohesion`, `rcbot_empires_tactical_callouts`, Scout hide/flank/binos, Grenadier RPG/mortar/road mines, Rifleman HE frag & sticky grenades, Engineer deployables/turret upgrades/seismics/heal/revive).
  - Map coverage & special cases: 22/22 multiplayer navmeshes, `emp_dmz_b1` crouch-jump rescue & gated-flag suppression (`5.16`), `emp_slaughtered` built-stair probe (`5.17`), training-map & sudden-death crash-free smokes.
  - Portability, audit hardening & architecture cleanup: SendProp/DataMap replacement for core game reads (`6.9`), additive geometric commander placement fallback + per-spot server-rejection backoff for Windows / patched Linux (`bot_empires_placement_fallback.*`), hardened `dev_quality.sh` / CI unit-test & `spcomp` gates, surgical bugfixes (`force_offsets` Linux guard, HE/RPG upward pitch normalization, SourceMod `sm_RCBotSetProfileFloat` return), dead-code and obsolete one-shot fixture retirement + helper deduplication, `RCBotLocalYielding` decoupling from the optional recorder, and `CBotEmpires` thematic sub-struct encapsulation.
  - High-load playtest hardening (Etappen A1–A3 & B1–B3): shared building exit & friendly barracks OBB egress, unified building OBB sight / 3D aimpoint & push-hold/push-spread contracts, straight-to-nearest engineer surface repair with teammate spacing & under-fire interior/leeward shelter sprints, corridor reverse-retreat with 45 s `retreat-park` ceiling & passive armor-regen filtering, two-stage S-curve `stuck-reverse` with macro gate hysteresis & `prop_dynamic`/portal-lane fixes, team-wide give-up quarantine with choke routing penalties & strict asymmetric vehicle right-of-way, composite `AreasUnderBuildings` epoch caching with snapshot gate collection, and autonomous objective `emp_eng_map_brush` construction (bridges, dam ramps, tower stairs/legs, map repair pads) with immediate navmesh unlock.

## Open priorities

| Area | Status | Next step |
|---|---|---|
| **Live human playtest** | Open | Verify recent human-facing features in a real player session: `/botmenu` & `!votebots`, human commander orders & CV handover, horn boarding / squad ride-along, squad-chat `revive` & `!sl`, EngiBot free tickets & round-start count, `emp_rainbowroad_b4` bridge combat. |
| **Map & match edge cases** | Open | `refinery_near_engineer` orphan reassignment (`try>=2`) vs. initial build, `sniper_scope` `toggle_fails` under 24-bot load, `emp_rainbowroad_b4` outer refinery platform corner drops, `emp_mvalley` infantry dam-ramp crossing + `nav-vehicle-slow` (`231 ms`) + grenadier stall, `emp_slaughtered` full match, full sudden-death round switch, 22-bot `be_gate1` congestion (`3.16b`), natural Lawliet match trigger (`5.14b`). |
| **Remaining Linux-only minor offsets** | Open | Optional Windows/update porting for revive skill/ragdoll origin, EngiBot team-ledger deduction, engineer rank skills, and direct wages transfer without `sm_give` (all safely guarded off on Windows; see [Windows](Windows.md)). |

## Parked (no measured gain, reopen on evidence)

- `3.12` Crossroads repair-pad entrance timeouts, `3.15` Rainbowroad corner `(-7461, -911)`, experimental local vehicle maneuvers (`rcbot_empires_vehicle_maneuvers 0`), build-site spectator camera, commander walling/recycling/artillery.

For detailed item histories, run folders and measurements, see [docs/OPEN_WORK.md](../docs/OPEN_WORK.md).
