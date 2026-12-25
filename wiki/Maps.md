# Maps

Sources: [README.md](../README.md) (map coverage, known issues), [docs/OPEN_WORK.md](../docs/OPEN_WORK.md) (items 5.11, 5.12, 5.16, 5.17, 3.9, 3.9a, 3.15, 5.8c, 5.8e), `reverse-engineering/notes/maps.md`, `scripts/dev_navgen.sh`, `scripts/dev_maps.sh`, `tools/`.
Snapshot 2026-12-07. Run IDs name test runs (folders under `dev-runs/` of the test server).

## Coverage

All 22 multiplayer maps in the test inventory have a generated navmesh (`empires/maps/<map>.nav`). On `emp_mvalley`, the new mesh loads and infantry on both teams can stall below the buildable dam ramps on the way to the dam resource point.

| Map | Navmesh / run state | Notes |
|---|---|---|
| `emp_crossroads` | yes; main benchmark | **No flags.** 10-bot 1x real-econ benchmark; 32-min 18-bot run + mapchange `20261122-131813`. Timed base-gate buttons skipped; built ramps (`emp_eng_map_brush`) detoured for vehicles/infantry (`20261124-180923`), unbuilt holograms ignored, APC gate transit verified (`20261124-181243`); pad entrance timeouts (3.12, parked); NF VF at `(-1500 -12900 -234)`; Lawliet tests run here. |
| `emp_palmbay` | yes; flag benchmark | Displacement terrain. Boat flags (`cp_boat`) captured by swimming to a ladder and climbing (verified `20261122-124651`, spawn-APC fix `131210`). NF finds no VF spot near its CV and builds remotely; NF/BE CV drives arrive cleanly with slope-aware steering, CV climb limit, CV clearance (`280/320 HU` + `±650×170 HU` drive-out corridor) and `expectFieldEngineers` refinery gating (`20261207-140828`: `FAIL=0`, `0× no-path`, `0/3 >3000 HU`, `cv_lost=0`, `give_ups=0`). Palm cluster (2800-3300, 800-1550) can still slow NF tanks; BE VF site reserved (5.8c). |
| `emp_coast` | yes | `20261122-124709`: 0.5 % stuck, two bots pushed flag 168 together. Centre flag inside a bunker: vehicles need a reachable support spot outside; upper-floor/ladder area `(725 1798 824)` can still stall infantry occasionally. Refineries (`5.8e`) now build cleanly (`CBuildStandTraceFilter` ignores `emp_resource_point`; 10-bot 1x real-econ match `20261128-161116`: NF/BE Radar 8/9 s, refineries 44/88 s, 0 `no_ground`, both VFs placed). Mapchange target of the long run (14,334 areas). |
| `emp_rainbowroad` (also `emp_rainbowroad_b4`, manual test map) | yes | Bill Nye jeep map (NF); some infantry routes fail, `start-area-not-found`/`goal-roam fail` leftovers (3.4); refinery turret placement intermittent (3.5); corner at (-7461, -911) parked (3.15); base expansion and jeep-start plans (5.8b, 3.11a, 3.11b); ramp detection not part of the planner. |
| `emp_streetsoffire` | yes | **No flags.** MOVE test target `(888 3085 -142)` used by `dev_check`; navmesh trap near (-4245 -5424) open (5.3); first-map quota test (`max_bots 4`). |
| `emp_cyclopean` | yes | Part of the default sweep list; fords not measured. |
| `emp_dmz_b1` | yes (18,101 areas) | Gates open by player count (thresholds 16/20/28/32); closed-gate mesh has 44 components. Runtime crouch-jump rescue links (`40..64 HU`) reconnect `northflag` (`+60.7 HU`) and team-gated flag suppression stops `midflag`/`southflag` loops while gates are shut (`20261207-151902`: `FAIL 3->0`, `goal_roam_loops 15->0`, `0× no-path` on `northflag`). |
| `emp_slaughtered` | yes | Tower flags (`nf_side_tower`/`imp_side_tower`) sit 176 HU above buildable `emp_eng_map_brush` stairs; `CCaptureGroundTraceFilter` + 5-point XY ground probe accepts built stairs and ignores unbuilt holograms (`20261207-152513`: `0× no-path`, 0 crashes). |
| `emp_mvalley` | yes (65,621 areas) | Completing either dam ramp sends a Disable input to its vehicle clip. Vehicle route scan `20261124-165211` rejected the clipped dam crossing and accepted a local route on the ramp platform. NF and BE infantry stalled below the ramps (`20261124-163007`, `20261124-163107`). Vehicle behavior in matches and routing after engineer construction remain open. |
| `con_district402`, `con_glycencity` | yes | Conquest smoke runs passed with 0 crashes (`20261122-130618`, `20261122-130917`). District changed maps after NF ticket depletion (`20261124-160100`). Sudden death remains open. |
| `con_eastborough`, `emp_arid`, `emp_bush`, `emp_canyon`, `emp_chain`, `emp_duststorm`, `emp_isle`, `emp_midbridge`, `emp_money` | generated 22.11. | Started cleanly without crash/plan flood; not otherwise evaluated. |
| `as_escort` | yes | PASS `20261122-130632`; all three doors including the `func_movelinear` pillar tunnel verified (`20261124-181431`). |
| `emp_boohouse_b1` | yes (603 areas, 1 component) | Commanderless indoor infantry flag map: walk-trigger `func_breakable` (`reveal_eyes_break`), 2-area porch-window crouch-jump (`+50..63 HU`), 13 `SF_DOOR_PTOUCH` rotating doors, and `46 HU` interior doorways verified in a 10-bot 1× match (`20261225-171011`: `stuck_share=0.0%`, `63` kills, `0` door blocks). Pre-existing 2-component `.nav` files are also auto-bridged at map load. |
| Training maps (`emp_tutorial_*`, `emp_vehicletraining_*`, `mm_crossroads`) | no `.nav` | Smoke-tested crash-free without a `.nav` file (`20261207-153157`/`153248`). |
| `tg_*` generated test maps | - | Exported test maps (for example `tg_nfcv1_20261116`); NF CV entry failure was fixed in the map export by raising the vehicle origin. |

## Per-map issue checklist when starting a run

1. Does a navmesh exist and do `tools/check_nav.py` components cover spawns, buildings and resource points?
2. Does the map have flags (not `emp_streetsoffire` or `emp_crossroads`)? Is it Conquest or escort (different end-of-round rules)?
3. Is there a team refinery at start (needed by `dev_orders.sh`, `dev_turret.sh` default maps)?
4. Are there gates/doors that depend on player count (`emp_dmz_b1`) or build-time barricades (`emp_eng_map_model`)?
5. Water: depth along vehicle routes (Palmbay, Cyclopean); boats reachable only by ladder.

## Generating a navmesh

- In game: load the map, `sv_cheats 1; p_nav_generate` (up to a minute), then `sv_cheats 0`; the file goes to `empires/maps/<map>.nav`.
- On the test server: `scripts/dev_navgen.sh <map>` (2 bots as seeds, ends when the file is saved, `-nowatchdog` because `CreateNavAreasFromNodes` runs in one
  frame and exceeds the watchdog on big maps; copy the map's own files first, as listed in `maps/<map>.res`). `DEV_NAVGEN_PRE="cmd;cmd"` runs commands first.
- Generator specifics (`navmesh/nav_mesh/nav_generate.cpp`): floods from players, or without `info_player_*` from commanders/barracks/resource/cap points; seeds above every `emp_cap_point` (boat decks);
  water-bottom ladders search 400 HU and are not dropped as "dangling"; doors, sliding gates (`func_door*`, `prop_door*`, `func_movelinear`), and walk-trigger `health=0` `func_breakable*` brushes broken by enabled `trigger_once`/`trigger_multiple` volumes count as passable (routing blocks closed doors while shut, `navmesh-gate`), and `JumpConnector` stitches up to two consecutive `NAV_MESH_JUMP` areas within `JumpCrouchHeight`.
  Improving unreachable areas and jump/climb edges is open (5.21).
- Map sweep: `scripts/dev_maps.sh [out] ["map:min:timescale ..."]` (default list: streetsoffire 1x, crossroads, cyclopean, palmbay, coast at timescale 2).

## Offline navmesh tools

Python 3 (+ Pillow); read `.nav`/`.bsp` only, never need the game; library in `tools/navlib/` (`navmesh.py`, `bsp.py`, `bsp_entities.py`, `static_props.py`, `terrain.py`).

| Tool | Use |
|---|---|
| `python3 -I tools/nav_overview.py <map>.nav --bsp <map>.bsp --terrain --props --vehicle-width 284 --log <run>/server.log --userid <uid> --crop x0,y0,x1,y1 --output <png>` | Top-down render: navmesh components, terrain slope (amber 30-45 deg, red > 45), static props, vehicle lane/bottlenecks (orange-pink), stuck marks and the driven track of one vehicle. Also `--size`, `--json`, `--marks`. **Look at the image first for spatial bugs.** |
| `python3 tools/check_nav.py <map>.nav [--bsp <map>.bsp]` | Area/component counts; spawn, commander, barracks, refinery, resource entities located on the mesh; exit 1 if a point is off the main component (default `--reach-hu 384`). |
| `python3 -I tools/test_nav_tools.py [maps_dir]` | Smoke test that displacement heights match the navmesh (skips without `emp_palmbay`). |

The in-game `empires_nav_scan` command checks the infantry hull by default. Supply a vehicle width to check a vehicle route and test the direct segment for active vehicle clips. Use in-game traces to verify clearance. Further map measurements are in [Reverse Engineering](Reverse-Engineering.md).
