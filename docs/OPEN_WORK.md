# Open work

Use a matching saved run for the baseline. Choose a short scenario for a specific mechanic or a 10-bot match at 1x for its interaction with the team. Reuse runs for related checks and close each item when its
remaining case has measured results and a run reference.
Check free space before long recordings and remove only recordings you created.
Prioritize by match impact and timebox each topic; see
[the contributor instructions](../AGENTS.md#working-rules).

**Parked** (no measured gain in the default setting): vehicle physics fine-tuning
(handbrake steering, curve speed control, local maneuver selection, default 0;
obstacles passed in 1.6–1.9 s instead of 9–20 s, but open-road speed dropped, match
BE median 244 → 153 HU/s) and a scripted spectator camera for build-site screenshots.

## 0. Priority order

1. **Palmbay vehicles (3.27, 5.14a).** In a 10-bot 1x match (`20261122-124651`) bots climbed the boat ladders and started a capture, no ladder blockage lasted over 20 s, and no APC was lost in water. A spawn APC no longer takes a push or enemy-CV goal: it parks out of sight or waits at a staging point, leaves a spot where it lost 15 % of hull and armor within 15 s, and retreats below 60 % hull (`20261125-175209`: retreats at 75/61/52 of 150 HP instead of 26–38; lifetime not distinguishable in one match). Open: the staging point 2500 units before an enemy building can still lie in reach of its base defense, and the NF commander vehicle on `emp_palmbay` could drown on the drive to a remote factory site. Context steering now treats hits on drivable slopes as free, CV routes avoid areas steeper than 22° and a CV without a path stops (short test, 3 bots at 4x: 3/4 arrived and 0/4 reached the shore lowland, against 0/4 arrived and 4/4 lowland before). Still open: a 10-bot 1x Palmbay match, and the CV crawling up the plateau hill at (7880 7444).
2. **Front support (3.10c, 5.26, 3.25, 5.30).** Engineers can answer a human infantry ammo request, infantry can seek navmesh cover under fire, and a seated commander can assign one attacking grenadier to an APC seen by a teammate. Observe actual refills, target engagement and resumption of the original objective. These changes have a Linux x86 build; gameplay verification is pending.
3. **Team roles (5.4, 5.8, 5.28).** In a 10-bot Coast match at 1x (`20261122-124709`) two bots ordered to push flag 168 stayed together and reached it. Review pressure on flags and the role of the last free infantry bot with players. Defender kill-spawn on a base alert was confirmed in Crossroads (`20261124-162008`, respawned 672 HU from the CV instead of 11,361 HU).
4. **Lawliet (5.14b).** Forced Crossroads runs at 1x destroyed the enemy CV on the first rush in six runs (45–63 s of assault), and after fixing boarding aim/distance (`20261122-223256`) a forced 4-minute Crossroads run boarded cleanly (`aboard=3/3`, `cv-stunned`, BE CV HP 1.00 → 0.55). Run `021732` also recorded a crate 388 units from the CV. Open cases are boarding under the automatic match trigger (which previously timed out once in `20261122-213339`), a crew member actually replenishing grenades, and a Scout throwing again after an APC respawn. The driver seat is checked before departure and disconnected crew members release their assignments.
5. **Target knowledge (3.20).** `rcbot_empires_fair_intel` (default 1) gives each team a board of enemies it could know (spotting, radar/camera, teammate sight, bot sight reports, memory 10/20/180 s) plus the enemy start base; director, commander, mortar, infantry goals, tank defend/hunt/push, spawn APC anchor and the Lawliet rush read it. A forced Lawliet run with it destroyed the CV. Earlier A/B pairs showed abandoned own vehicles at the front (a second NF pad in the factory exit lane, tanks jammed at the origin of the only known building); with the factory exit lane kept free and a fanned push hold point the last Crossroads pair had stuck 86 against 83 and one vehicle give-up each, with kills and engagements on par. Open: a spawn APC can still stage on the Crossroads middle crossing and be abandoned there (one case); knowledge of enemy buildings stays thin (one known building for most of a match), so pushes concentrate on it. Check on a flag map and with human players.
6. **Human test findings (26.11., 11v11, real economy).** Built and short-tested, each with its own cvar (see README): walking bots look ahead instead of at teammate reports, keep their target, turn toward an unseen shooter, get up after a revive (duck), snipers scope in and pace their shots, vehicle MGs drop dead targets, aim low or run a soldier over when they do no damage, and bot commander buildings stand at human height. Open: their effect in the next human game, sniper hit rate, a tank stuck at its own gate on the way to the repair pad, vehicle MG damage at 600-1100 units, badly hurt bots standing in the open.
7. **Defaults switched on 27.11. without a human test.** Context steering at tight passages, the threat map and the four infantry look/combat cvars (see README) are on. Measured: gate reversals and give-ups down at the Crossroads east gate, 10-bot matches without crashes or more stuck bots; the threat map consumers rarely trigger with 10 bots. Open: effect in a human game and with 20+ bots, tactical reload fires rarely (once in two 8-9 minute runs). Fixed the same day: engineers no longer pick a build stand spot inside the footprint of the building (an unfinished repair pad let them stand on its base and the finished pad enclosed them).
8. **`emp_dmz_b1` vehicles and economy.** Fixed in 8-minute DMZ short tests: tanks no longer rock at the foot of a hill (hill hangs 3/3 runs -> 0/20), a route drive without net progress for 10 s escalates (a tank beside a small base building turned or pushed for 8 minutes in 2 of 6 runs), holding vehicles brake and pull the handbrake (falls off the north slope 0/3/6 -> 0/0/0 per run), unreachable ammo crates are skipped. Engineer quota (`rcbot_empires_engineer_quota`, default `-1`, auto `max(1, (players + 2) / 4)` field engineers not counting the commander) is now implemented and verified (clearing old class skills before `changeequipment` so `ValidateLoadout` commits the switch; living bots with a valid playable class are no longer trapped in `WAITING_FOR_RESPAWNABLE`). Open: a 10-bot 1x real-economy DMZ recheck.
9. **Next human session.** Verify the EngiBot purchase with SourceMod, commander orders, vehicle handover, and the 28.11. fixes (class-switch quota, commander CV stay, 3-lane squad flanks, combat v2).
10. **Squad builders (28.11., second Coast 11v11 human test).** Field-engineer switches now stay pending on living bots until death (before, a spawn guard dropped them: two bots stayed riflemen all match and squads built nothing). Each bot squad wants up to two engineers (`rcbot_empires_squad_engineers`), a picked bot still at a spawn respawns at once (including when the team is still below its field-engineer quota before squads form), and soldiers build unfinished own buildings with E (`rcbot_empires_use_build`, scripted radar test 7/7, refinery test 50 → 150 HP in 56.3 s). Also fixed: an engineer looped in the wall-chain reset after placing a camera (the kit only clears its point counter with an item selected), and bots re-planned an unreachable turret-retreat point hundreds of times. 10-bot Coast 1x, single runs: first refinery 3:54/4:32 instead of 6:04/6:35. Open: match effect with players, the cost of instant respawns, NF losing vehicles before the front.
11. **Idle reduction, Canyon playtest & Coast hangs/economy (28.11.).** Fixed infantry locking on targets across the map (`rcbot_empires_enemy_max_dist` 3000) and never hearing footsteps (`rcbot_empires_footstep_speed` 150); cleared stale `APPROACH_ENEMY` locks when schedules empty out of sight, improved `goal-roam`/defend patrol, skipped revives on class-switching bots, ignored `emp_resource_point`/`emp_building_vehicle_physbox` on the E-build trace, read `m_iClip1` safely from the live weapon edict for tactical reload, synchronized `vf-grace` on built factories, and enforced CV/building/prop gaps for commander buildings including Radar (10-bot 1x real-econ Canyon `20261128-222418` vs. `214026`/`215254`: Idle `880/471 s` → `241 s` / 4.1 %, `STUCK` `24/23` → `10`, Kills `7/6` → `14`). On `emp_coast`, fixed `GO_LADDER_UP` climbing straight to the ladder top before stepping onto `top_left`/`top_right` areas, upgraded floor/ceiling stuck checks to player-hull sweeps, kept `lastObservedArea` during airborne turret jumps (eliminating infinite `NO_PROGRESS` resets on ML turrets), prioritized `Mechanical → APC Spawn → Upgraded Chassis → Medium Tank` before level-2 turrets (and Heavy Tank before level-3 turrets), and added surplus building/driver scaling above 1500/2500 resources (10-bot 1x real-econ Coast `20261128-230321` vs. `172232`: Stuck `511 s` / 8.7 % → `71 s` / 1.2 %, 0 bunker hangs, 0 building stalls, captures `5` → `7`). Open: 11v11 human retests on Canyon and Coast (including surplus spending above 1500 resources).
12. **Human-like behavior package (29.11., from Coast `230321` / Canyon `222418` logs).** Fixed `seek-medic` walking to seated CV commanders (commanders detach `m_hVehicle=-1`, report `IsInAVehicle=false`, and move to `(0,0,0)`; now excluded via `ReadCommanderMode` + `(0,0,0)` fallback; short test `20261129-002930` PASS); restricted scout sabotage to `m_bFullyBuilt` buildings (`CEmpBuilding::CanBeSabotaged` 0x613360) with a 30 s per-building cooldown after timeouts; ignored ammo crates and teammates within 44 HU of start in `CSkirmishTraceFilter` and allowed brief hurt cover for pinned skirmishes and long open build walks (`> 450 HU`); tightened flag capture arrival radius `150 → 90 HU` with a progress watchdog (nudge closer at 5 s, end stalled hold after +6 s); ignored `emp_resource_point`/restriction/physbox volumes in `SeismicLaneClear` (short test `20261129-001708`: NF refinery `150 → 50 HP`) and added live reserve reading, 0.2 s `IN_RELOAD` hold, and a 30 s stall guard to `tactical-reload`. Verified in 10-bot 1x real-econ Canyon `20261129-003123` vs. `222418`: sabotage timeouts `13 → 0`, `seismic none hit=emp_resource_point` `9 → 0`, `tactical-reload` `20 (13× loop) → 2 (0 loops)`, `stall-escalate` `7 → 1`, Idle `241 → 210 s` (3.5 %), `R1` OK for both teams. Open: flag-map match verification (`capture-hold`, close-quarters bunker skirmish) and 11v11 human retests.
13. **Coast vehicles and Canyon engineers (29.11.).** Gate steering blends the route direction into the passage entry axis, and the route stall check pauses during a planned stop (one NF Light at 1x, two A/B pairs: counter-swing 40 -> 0 and 83 -> 5 HU; false `route-no-progress` while holding 4 -> 0). From Canyon `20261129-003123`: the commander escort now stops 500 HU beside a distant resource point (`rcbot_empires_escort_standoff`; the centre goal blocked the refinery site), and a resumed refinery-turret job yields to the engineer holding the claim. Both are built but not measured: in four short runs the commander pulled the only field engineer back to base builds. `scripts/dev_deploy.sh` builds walls again (runs without the auto commander). A route detour around engineer walls (`rcbot_empires_nav_wall_detour`) was initially kept off on 29.11., then fixed and enabled by default (`1`) on 04.12. (detours solid walls `> 64 HU` for infantry and `> 18 HU` for vehicles; crouch-jumps fresh `55–58 HU` pieces). Open: match effect on Coast and Canyon.
14. **Canyon 22-bot playtest fixes and quality audit (29.11.).** From the playtest logs: refinery escorts wait for their own engineer, the commander does not build comfort buildings under vehicle attack (ML turret or saving instead), tanks fan out at push holds instead of queuing in a column, the CV retreats only to repair pads within 3000 units, vehicles without armour-piercing ammo no longer hold vehicles or buildings as targets, class-switch suicides happen only at the spawn, and ordered infantry pause, flank and take cover under fire (each with its own cvar, see README). Canyon 10-bot 1x real economy: kills 5 -> 10, STUCK 21 -> 19. `scripts/dev_quality.sh` audits saved runs for these bugs (`--audit`, `--compare`) and runs fast/match/full suites. Also fixed: defenders re-picking an unreachable base-alert building or own flag every think (`rcbot_empires_goal_alert_respect_avoid`; trigger did not occur in the 12-minute A/B, match effect open), tanks alternating between two unreachable crates (four-crate memory, 90 s each), and vehicle route plans tracing every nav area against every building (`rcbot_empires_nav_occupied_cache`: median 12.1 -> 0.12 ms, plans >= 15 ms 6 -> 0, no difference to the old result in 243 checks). Open: detour planning when a vehicle starts inside its factory box (up to 78 ms once), engineer above turret height.
15. **Waves 6-9, commander camera & human horn boarding (04.-05.12.).** Built and verified in offline unit tests (`55/55 PASS`), `scripts/dev_check.sh` (`6/6 PASS`: `unit`, `chain`, `long-move`, `pad`, `turret`, `revive`), `dev_wallwalk.sh` (`20261204-235554` OK), and `dev_cvwalk.sh` (`20261204-235621` OK): Guard-drives-empty-tank with vocal ack and custom-loadout preservation, hybrid 5 s / chat human vehicle handover, `!sl` / `revive` / `ammo` chat hooks, human `emp_kick_commander` kick-vote following (`ConCommand::Dispatch` hook, verified `20261205-114020`: immediate `LEFT_SEAT` + 90 s CV holdoff), human driver horn boarding & ride-along (`rcbot_empires_horn_boarding`, `emp_activate_vehichorn` hook, squad-first then team within 1400 HU, disembark at combat/hotspot/dying/front stop, verified `20261205-113619`), bot commander RTS camera off `(0,0,0)` (re-applied post-`RunPlayerMove`, verified `20261205-113421`: `camera_origin_hover: none`), class/chassis/tank limits (`rcbot_empires_allowed_classes`, `rcbot_empires_min_*`, `rcbot_empires_max_chassis_tier`, native `emp_params::m_bTeamRestrictFactory` check, artillery exclusion, SourceMod `sm_bottanks` & `sm_botminclass`), 3 randomized commander research doctrines with custom tank weapon/armor/engine loadouts and per-weapon ballistics, true multi-plate CV/tank armor repair, indoor building revive fix (`emp_building_vehicle_physbox`/`emp_resource_point`), `CONTENTS_GRATE` tank fire line, Rifleman/LMG crouch-fire, RPG standoff & `4800 HU` turret engagement, Grenadier infantry mortar, friendly/enemy carcass recycling, active prop steering (`rcbot_empires_nav_prop_avoid`), `emp_dmz` movable gate/lock brush avoidance, lane-aware forward barracks spawning, pure-bot squad cohesion/powers/tank support, and commander/build-assign guards on tank escort & vehicle repair walks. Baseline 10-bot 1x real-econ matches (`20261205-110517` Crossroads, `110526` Palmbay, `110540` DMZ): 0 crashes, 0.0%/1.0%/0.0% stuck, Palmbay confirmed custom loadouts/Fission engine/squad powers/67% MG damage and DMZ confirmed movable gate avoidance; Crossroads caught the `emp_eng_restrict` vs `m_bTeamRestrictFactory` bug (fixed; 10-bot 1x Crossroads verification `20261205-114714`: 0 crashes, `vf-restricted` `18 -> 0`, vehicles bought `0 -> 2` with `R5 OK` and 100% MG damage, `camera_origin_hover: WARN -> PASS none`, kills `17 -> 24`, suicides `1 -> 0`, `STUCK 30 -> 26`). Open: live human playtest.
16. **User-feedback bundle (05.12., build `8c7a67cc5563f623`).** Built and verified in offline unit tests (`55/55 PASS`), short tests (squad-chat `revive` & SL handoff `20261205-124023`/`124458`/`130403`, engineer kit holster & hurt cover `123835`, human tank repair deselect & non-ping-pong side rotation `124507`), and `scripts/dev_check.sh` (`6/6 PASS` in 43 s): squad-chat-only `revive` (`say_squad` / `say_team ;...` matching SquadControl Plus, 4/6/8/10 points, 20 s hold, temporary Engineer promotion + lead restore even when the human SL is dead, and real-human SL handoff fix in `readLeadActuationParty` + dead-leader `tickEmpiresDeadSquadLeadership`); engineer kit holstering (`rcbot_empires_engineer_holster_kit 1`) on walk/sight/hurt, enemy-deconstruct & barracks-repair fire breakouts, 18% unseen hurt-cover threshold, anti-vehicle cover during long build walks (`stage == 1, > 450 HU`); distributed multi-forward-barracks spawning & core-only base-alert engineer pull; human vehicle repair `engSelect 0` deselect, `PickNextRepairSide` (eliminates side-0↔side-2 ping-pong), 220 HU/s speed grace, 10 s repair-pad post-damage cooldown (`CEmpTank::DoRepairs` `0x69a760`), pad `no-path` escalation, commander & engineer turret drive-lane exclusion, and aligned `CONTENTS_GRATE` fire-line/LOS traces (`0x4600400b`). RE confirmed EngiBot minimap colors (`DT_PlayerResource`) are client-side only; EngiBot recycling is already implemented in `bot_empires_engibot.cpp`. Open: live human playtest.
17. **Architecture, playtest bundle & EngiBot ticket/round-start config (06.–07.12., build `7687a4550e061b2f`).** Built and verified in offline unit tests (`57/57 PASS`), `scripts/dev_check.sh` (`6/6 PASS`), `scripts/dev_engibot.sh` (`4/4 PASS`: `tickets`, `start`, `buy`, `level`), `scripts/dev_verify_t39_46.sh quick` (`6/6 PASS`), and Crossroads 10b/24b matches (`20261206-193742`, `202500`: `0` severe cmd clobbers, `0` crashes): central `EmpiresActionOwner` arbitration, modular vehicle/commander split, balanced squad lane distribution & wider bot-director sector leash, faster forward-barracks construction & corridor-clearance placement, fixed initial auto-class engineer quota, anti-infantry tank MG selection & cannon-splash fallback, Heavy 2+2 weapon groups, smoother vehicle steering, strict vehicle ramp/prop filtering (`emp_comm_restrict` fire-line fix, bucketed `AreaVehicleNarrow` cache, infantry-only steep-block), human-present 4-bot squad cap, EngiBot free tickets (`rcbot_empires_engibot_free_tickets 1`, stays dead at 0 tickets; join-gate clock fixed to `curtime`), and free round-start EngiBots (`rcbot_empires_engibot_start_count 0`).
18. **AP 1 & AP 3–7 completion bundle (07.12.): navmesh performance, engineer/commander placement, vehicle tactics, map edge cases & SendProp portability.** Built and verified in offline unit tests (`58/58 PASS`), `scripts/dev_check.sh` (`6/6 PASS`), clean build (`scripts/build_empires.sh` PASS, 0 MSVC issues, 0 undefined Empires symbols), and 10-bot 1x real-economy matches (`emp_palmbay` `20261207-140828`, `emp_crossroads` `20261207-144256`, `emp_dmz_b1` `20261207-151902` — all `FAIL: 0`, `owner_conflicts=0`, `cmd_clobbers severe=0`, `0` crashes):
    - **AP 1:** Closed the `engineer_repair+objective_attack` conflict, fixed the `stuck-reverse` edge-handbrake deadlock (`ShouldHoldEdgeHandbrake`), and fixed `dev_ammo.sh` `debug-ammo;mark` timing.
    - **AP 3:** Binary-heap A\* (`NavAreaBuildPathHeap`), directed Tarjan-SCC reachability, flat `areaId` caches, and terrain-following `PlanDetourFast` (`bot_frames >= 15 ms` `150 -> 87`, `barracks planned=0` `9 -> 0`, `stuck=0.0%`).
    - **AP 4:** `expectFieldEngineers` refinery gating (`refinery_near_engineer` `5/6 -> 0/3 > 3000 HU`), CV clearance (`280/320 HU`) + `±650×170 HU` CV drive-out corridor (`BE-CV 0× no-path`), turret/build elevation checks (`<= 32/36 HU`), and 6-pose wall build-up repositioning.
    - **AP 5:** Proactive squad ride-along & Rainbowroad start jeep (`rcbot_empires_squad_ride_along 1`), vehicle danger zones (`rcbot_empires_vehicle_danger_cost 2.0`), `ApcParkSpotFree`, Lawliet boarding/auto-trigger fixes (`dev_lawliet` `4/4`), moving-leader east-gate queue yield (`dev_gate east` `7/8`).
    - **AP 6:** Runtime crouch-jump rescue (`40..64 HU`, `emp_dmz_b1` `FAIL 3 -> 0`, `goal_roam_loops 15 -> 0`, `0× no-path` on `northflag`), `emp_slaughtered` built-stair probe (`0× no-path`), bot `Bad SetLocalAngles(-nan)` fix on `cv-drive start`, `SkirmishSightGrace` (2.5 s), Rifleman HE frag grenade lob, and crash-free training-map/sudden-death smokes.
    - **AP 7:** Portable SendProp/DataMap reads (`EmpiresFindEntityPropPtr`, `EmpiresIsSpawnPointEnabled`) for team resources, research, resource points, vehicle armor, turret restrictions, respawn gate, ragdoll handles, wages read, velocity, and `spawnEnabled` (`docs/WINDOWS.md` updated); removed ~6,000-line dead `bot_navmesh_poc*` spike; eliminated spurious test-server startup warnings; added [docs/FAQ.md](FAQ.md).
    - **Open:** live human playtest (AP 2).
19. **Audit consolidation & Windows placement fallback (07.12., stages 1–6).** Completed doc/cvar sync, hardened `scripts/dev_quality.sh` / `dev_quality_audit.py` (`VIOLATION`, `nav-path-slow`, crash/SM-exception/`non-finite` checks without recorder, `suppressed` conflict counts) and CI gates (`unit_tests` + `spcomp`), surgical fixes (`#ifdef __linux__` guard on `rcbot_empires_force_offsets`, SourceMod `sm_RCBotSetProfileFloat` return & `LoadExternal` path, HE/RPG upward pitch normalization + 66-Hz overlay, strict human-order wreck/wall deconstruct abort), dead-code/obsolete one-shot fixture retirement + helper deduplication, `RCBotLocalYielding` recorder decoupling, `EmpiresActionOwner` modal completion (`SQUAD_SPATIAL_MOVE`, `MEDIC_SEEK_WAIT`, unified `PreemptionPlan`), `CBotEmpires` sub-struct encapsulation, and the additive geometric commander placement fallback (`bot_empires_placement_fallback.{h,cpp}`) with per-spot rejection backoff (60–300 s) whenever `CanPlaceNative()` returns `Unavailable` (`60/60` offline unit tests PASS; native Linux path unchanged). Open: live human playtest and Windows dedicated server test report.
20. **Etappen A1–A3 & B1–B3 gameplay, congestion, nav caching & map-brush bundle (07.–08.12.).** Built and verified in offline unit tests (`65/65 PASS`), `scripts/check_sourcemod.sh --require` (PASS), `scripts/dev_check.sh` (`6/6 PASS`), and `scripts/dev_quality.sh fast` (`0 FAIL`, `0 WARN`, `owner_conflicts=0`, `cmd_clobbers=0`, `dev_gate.sh east 2` `passed=2 reversals=0 give-ups=0` in both runs):
    - **A1:** Separated 66-Hz foot-combat overlays from stationary special weapons in action preemption, unified live buyer eligibility across buy admission and `DeferToRicherBuyer`, replaced sticky per-bot `wantJeep` with central team opening-jeep reservation, and synthesized buildup frontline rally push goals.
    - **A2:** Shared building exit contract with map-independent `FrontYaw` and deterministic friendly barracks OBB egress onto external NavMesh anchors.
    - **A3:** Unified building OBB sight & 3D aimpoint contract (`bot_empires_vehicle_aim.h`) and unified push-hold arrival, handbrake, escalation & push-spread anti-pingpong contract (`bot_empires_vehicle_push_contract.h`).
    - **B1:** Honest `NO_SPOT` commander rejection reasons, straight-to-nearest OBB surface repair with teammate spacing & fire-proof stall rotation (`bot_empires_engineer_surface.h`), and two-tier under-fire engineer shelter sprints into barracks interior or leeward cover with clean `EmpiresActionOwner` arbitration.
    - **B2:** Controlled corridor `Reverse-Retreat` on `pivot-blocked` / tight throats, retreat handbrake & passive Composite/Regenerative armor trickle fixes, 45 s hard `retreat-park` cap & tight-throat no-park anti-pingpong (`bot_empires_vehicle_retreat.h`); two-stage S-curve `stuck-reverse` with stepped lateral offsets, `TOOLSBLOCKLIGHT` corner `startsolid` / `prop_dynamic` / multi-lane `StartExitsThroughBuildings` fixes, and macro gate hysteresis on distant moving goals (`bot_empires_vehicle_corridor.h`); bounded team-wide give-up quarantine (180 s TTL, > 200 HU move invalidation), dynamic choke `hotCost` penalties in vehicle A\*, and strict asymmetric right-of-way total order on friendly vehicle encounters (`bot_empires_vehicle_quarantine.h`).
    - **B3:** Composite 12-slot LRU `AreasUnderBuildings` epoch cache (`OccupiedEpochCache`) with flat generation-array stamping, cached 16-HU XY gap union-find, and single-pass snapshot `movableGates` (`rcbot_empires_nav_occupied_cache 2` live verification: 32/32 checks with `missing=0 extra=0`, `epoch_hits=25/misses=7` across two vehicle widths); autonomous objective `emp_eng_map_brush` construction (`bot_empires_map_brush.h`, `TIER_MAP` via `BUILD_ASSIGNMENT`) fixing neutral `team==0` repair, `WorldSpaceSurroundingBounds` AABB geometry, tall bridge/ramp abutment elevation (`IsStandElevationValidForSpan`), `FSOLID_TRIGGER` filtering (`emp_eng_restrict`), and immediate navmesh unlock (`NotifyMapBrushBuilt`), verified on `emp_mvalley` (`dam_ramp_nf_buildable` built `10 -> 400/400` in 72.0 s on attempt 1 + `state=open links=0`) with 0 false autonomous assignments on `emp_crossroads` base gate ramps.
    - **14-run 1× acceptance verification (08.12., `milestone-20261208-post-b3`):** `scripts/dev_quality.sh full` (`fast` 9/9 all `0 FAIL, 0 WARN`; 10-bot 1× real-economy `emp_canyon` `20261208-132225` `0 FAIL`, `emp_crossroads` `125959` & `emp_palmbay` `131113` with `cv_lost=0` and 1× `refinery_near_engineer` FAIL each), `emp_mvalley` 10b 1× (`133439`: both dam ramps autonomously built to `400/400 HP` and unlocked, 0 vehicles routing onto the dead-end dam), and `emp_rainbowroad_b4` 24b 1× (`134617`: NF VF completed in 44 s with 10 vehicles and BE VF in 52 s with 6 vehicles without an 11-HU engineer stall, `0× emp_comm_restrict` fire-blocks, `0× nav-vehicle-slow`, `cpu_max=11.3 ms`, `10× reverse-retreat`). Across all 14/14 runs: **0 crashes, `owner_conflicts=0` (0 logged / 0 suppressed), `cmd_clobbers severe=0`, `vehicle give-up=0`, `cv_lost=0`, `no_armour_weapon=0`, `retreat-park` stall `0 s`**, confirming field class-switch suicide gating (`0` in-field), vehicle `push-spread`, `forward-barracks-clearance` across 4 maps, `static-props` + arbitration under 24-bot load, refinery-turret claim handoff, scout `resource-clear` rotation, and `emp_palmbay` `cv_lost=0`.
    - **Open:** live human playtest (AP 2: optical forward-barracks placement check, human 4/5 squad cap, horn boarding, squad-chat `revive`/`!sl`, human commander), `refinery_near_engineer` separation between initial build (`try=1`) and orphan reassignment (`try>=2`), `sniper_scope` `toggle_fails=3` (`20/24` scoped on Rainbowroad 24b), `emp_rainbowroad_b4` outer refinery platform corner void drops (`±13511..13714, ±1678..1731`), and `emp_mvalley` infantry crossing over the built dam ramp + `emp_slaughtered` full match.
21. **Playtest hardening (P0-a/b, P1-a/b) & player-interaction bundle (Etappe F1, 08.12., build `9431594770f2d8ff`).** Built and verified with `scripts/dev_build.sh` (`0` undefined Empires symbols, MSVC-safe), `scripts/check_sourcemod.sh --require` (`0` errors / `0` warnings), `scripts/run_unit_tests.sh` (**72/72 PASS**), and `scripts/dev_quality.sh fast` (**4/4 stages & 9/9 audits: `FAIL=0`, `owner_conflicts=0` incl. `suppressed=0`, `cmd_clobbers severe=0`, `0` crashes**):
    - **P0-a (`bot_empires_building_exit.h`, `bot_navmesh_stuck_block.h`, `bot_navmesh_api.cpp`):** Geometry-verified BE/NF barracks egress (`±48` double doors, foyer/baffle doglegs), general chest-height `LineCrossesWall` for all solid buildings, rotated OBB `IsGoalAtRotatedBuildingObb`, and unified `SkipNonPlayerSolid` + `ClassifyBuriedFloorStuck` against `func_vehicleclip` floor-drops (`emp_coast` 1× `20261208-144832` & `emp_mvalley` 1× `20261208-160215`/`162109`: 0 hangs).
    - **P0-b (`bot_empires_perf_cache.h`, `bot_empires_vehicle_kturn.h`, `bot_navmesh_api.cpp`, `bot_empires_vehicle_{drive,repair,exit}.cpp`):** 6-slot `VehiclePadCooldownTable` with structural `VehicleNavWorldEpoch()`, `BuildVehiclePath` pass short-circuit + per-area clip bitset + epoch-coupled negative/strict-bypass/partial-frontier caches + `1.35×` weighted A\* (`> 25k` areas), bidirectional 3-point K-Turn & smooth `ROLLING_ARC` (`emp_streetsoffire` 14b 6m 1× `20261208-155359`: `pad-entry-no-path` `348 -> 0`, `nav-vehicle-slow` `585 -> 17`, K-Turns `14/17 aligned`; `emp_mvalley` 10b 5m 1× `20261208-162109`: `FAIL=0`, `nav-vehicle-slow` max `231.2 -> 96.4 ms`, `give-ups=0`).
    - **P1-a & P1-b (`bot_empires_fire_line.h`, `bot_empires_vehicle_clearance.h`, `bot_empires_ammo_resupply.h`, `bot_empires_team_director.*`, `bot_empires_commander_economy.*`):** Separate optical sight vs. grate-blocking fire-line (`0x4600400b`/`0x42c0608b`), chassis turret/roof overhead clearance contract, human infantry ammo call routing (`emp_menu_command 29/14`) + guarded proactive pass-by resupply, and spatial flank separation with 30 s hysteresis + coupled per-lane refinery & forward barracks buildout.
    - **Etappe F1 (`scripting/rcbot2_empires.sp`, `bot_empires_commander_vote.h`, `bot_empires_tank_spot.h`):**
      * Native SourceMod `!votebots` majority vote (`sm_rcbot_votebots_solo_instant 0`, `sm_rcbot_votebots_percent 0.50` simple majority `Yes > No`, `sm_rcbot_votebots_fail_cooldown 45`, includes dead NF/BE players in respawn timer, falls back to all connected humans when no human is on NF/BE yet, immediate completion once all eligible humans vote, bots never receive a vote menu).
      * Portable pre-round bot commander voting (`rcbot_empires_commander_vote 1`) via `DT_EmpParams::m_bCommanderExists`/`m_iGamePhase`/`m_flCommanderVoteEnd`, `DT_PlayerResource::m_bWantsCommand`, and `emp_commander_vote_{add_in,drop_out}` / `emp_commander_vote <ent_index>`: 100 % human priority (0 bot candidates and immediate bot opt-out if a human applies later), direct CV seat-1 spawn adoption (`m_commanderEntry.stage = 4`), and clean walk-in fallback when voting is off/expired. Verified at 1×: both teams elected directly into CV (`20261208-191835-emp_crossroads-4b-2m`, `FAIL=0 WARN=0`) and late human opt-in triggered bot opt-out within 0.4 s (`20261208-192029-emp_crossroads-3b-2m`, `FAIL=0 WARN=0`).
      * Human tank-spotting priority for Grenadiers (`rcbot_empires_human_tank_spot_priority 1`): bounded per-team `HumanSpottedVehicleTable` (`(entIndex, serial)`, 20 s TTL, immediate eviction on death/team-change/reset) from `emp_menu_command 19/16/18` + crosshair trace (`0x4600400b`, alive-verified against carcass quirk); nearby Grenadiers (`<= 3400 HU`) engage with RPG (projectile mask `0x42c0608b`, never into grates/walls) or safe mortar arc (`>= 300 HU` friendly clearance) via `EmpiresActionOwner`, keeping `< 400 HU` close self-defense priority. Verified at 1× (`20261208-192117-emp_crossroads-2b-2m`: `emp_menu_command 19` -> `spotted-tank engage mode=mortar` & `mode=rpg` hit, `FAIL=0`, `owner_conflicts=0`, `cmd_clobbers severe=0`).
    - **Open:** live human playtest verifying `!votebots`, bot commander voting with humans, human tank-spotting, P1-a/b fixes, and remaining AP 2 blocks.
22. **Playtest follow-up hotfixes (08.12., build `b6d8877a7cd1aaf7`).** Built and verified with `scripts/dev_build.sh` (`0` undefined Empires symbols), `scripts/run_unit_tests.sh` (**72/72 PASS**), and `scripts/dev_check.sh` (**6/6 PASS**: `unit`, `chain` 11.8 s, `long-move` retries=0, `pad` 31 s `refit_sent=1`, `turret` 28 s `100/100`, `revive` 25 s):
    - **Immediate opening squad spread (`bot_empires_team_director.{h,cpp}`, `bot_empires_goal_roam.h`, `bot_empires_objective.cpp`):** `BuildupResourceScore()` orders unrefined own-half expansion nodes nearest-first per flank; `GoalForRoam()` + `ShouldReassignToDirectorGoal()` wire the Team Director's flank goals directly into `goal-roam` (including idle field engineers) so squads separate from second 1 instead of piling onto a single center flag while waiting for `emp_unit_order`.
    - **Fire-line non-solid volume filter (`bot_empires_fire_line.h`, `bot_empires_look.cpp`):** `ShouldIgnoreEntityClassForFireLine()` ignores `emp_eng_restrict`, `emp_comm_restrict`, `trigger_*`, `emp_resource_point`, `emp_cap_point`, ammo crates, `_physbox`, and close friendly players (`< 44 HU`), eliminating `710× fire-hold reason=start-solid` infantry shooting blocks on `emp_rainbowroad_b4`.
    - **Mapchange timer reset & follow-SL idle guard (`bot_empires.{h,cpp}`, `bot_mods.cpp`):** `EmpiresSquadTimersLevelReset()` clears static `curtime` squad/chat/follow timers in `CEmpiresMod::mapInit()`, and `handleEmpiresFollowBotSquadLeader`/`handleEmpiresFollowHumanSquadLeader` add `curtime`-rollback protection, `leaderOrigin` fallback on narrow bridges, and only return `true` when navigation is actually active (preventing 15-minute post-mapchange idle freezes in barracks/base).
    - **Commander turret self-build gate (`bot_empires_commander_economy.{h,cpp}`):** `CanCommanderSelfBuildRefineryTurret()` prevents the bot commander from abandoning the CV at `t=0` for an optional base refinery MG turret whenever any other living field engineer exists or before core base buildings (Barracks, Radar, unlocked VF when vehicles are enabled) are placed.
    - **Open:** live human playtest verification of the 4 hotfixes.
23. **Perf/Nav cleanup (C1–C3), server updaters & playtest polish (08.–09.12.).** Built and verified with `scripts/dev_build.sh`, `scripts/check_sourcemod.sh --require` (0/0), `scripts/run_updater_tests.sh --live` (**41/41 PASS**), and `scripts/dev_check.sh` (**6/6 PASS**):
    - **C1–C3:** Owned-string `PropKey` fix, allocation-free frame histogram, spatial-grid nav extent queries & mesh-revision cache sync, detour-proven observed infantry edge blocking (`TryBlockObservedInfantryEdge`), sector-prefix chat dedupe & kick-vote epoch, dynamic squad doctrine & combat-vehicle staggering (`rcbot_empires_squad_doctrine 1`), and update-safe SourceMod idle standby (`sm_rcbot_idle_standby 0`).
    - **Updaters & polish:** Zero-dependency Linux (`scripts/update_rcbot2.sh`) & Windows (`scripts/update_rcbot2.ps1`) server updaters with SHA-256 verification and GitHub Release assets; `sm_rcbot_votebots_enabled -1` auto-default following `rcbot_bots_enabled`; 5-cause Sniper scope fix (`bot_empires_sniper_logic.h`, `toggle_fails=0`); `refinery_near_engineer` core-preemption check & initial-vs-reassign audit split; `emp_rainbowroad_b4` off-navmesh void-floor guard + 4-way turret rim floor safety (`void_suicide=0`); and sticky/stun vehicle grenade enemy-abort alignment.
24. **Terrain vehicle steering (`TODO 48`), opening build order, refinery walls/APC/fair sight & safe root-cause fixes (09.12., build `1b1d135cbe007e84`).** Built and verified with `scripts/dev_build.sh` (`0` undefined Empires symbols, MSVC-clean), `scripts/run_unit_tests.sh` (**77/77 PASS**), `scripts/dev_check.sh` (**6/6 PASS**: `chain 11.7 s`, `long-move retries=0`, `pad 39 s refit`, `turret 32 s`, `revive 27 s`), `scripts/dev_deploy.sh` (`84 s`, `4/4 tries=0`), `scripts/dev_vehicle_obstacle.sh` (`1.88 s`), `scripts/dev_gate.sh east 2` (`reversals=0/1, give-ups=0`), and 1× matches (`emp_coast` 14b 8m `20261209-144424`, `emp_crossroads` 10b 10m real-econ `20261209-153109`):
    - **Terrain & chokepoint vehicle steering (`TODO 48`, `bot_empires_vehicle_escape.h`, `bot_empires_vehicle_context_steer.h`, `bot_empires_vehicle_kturn.h`, `bot_navmesh_api.cpp`):** Fixed distant cross-map `VEHICLE_CLIP_BLOCKED` handbrake false triggers (`<= 1400 HU`), added map-load static NavMesh clearance distance-field (multi-source Dijkstra keeping vehicle routes centered away from cliffs/slopes/props), curved chassis turning-arc tentacles in `ctx-steer`/K-Turn/`Reverse-Retreat` (pausing `ctx-steer` during K-Turn/escape), Pure-Pursuit lookahead, sustained throttle-crawl & slope-slide neutral-turn stall detectors, and a bounded 1-/2-step curved `local-escape` with 8-slot breadcrumb trail backtracking (`emp_coast`: `give-up 2->0`, `pivot-blocked 17->1`, `stuck-reverse 35->10`, `VEHICLE_CLIP_BLOCKED=0`).
    - **Combat/repair arbitration & opening order (`bot_empires_objective.cpp`, `bot_empires_vehicle_repair.cpp`, `bot_empires_goal_roam.h`, `bot_empires_commander_economy.{h,cpp}`):** Continuous guided-RPG aim sync onto `m_vViewAngles` (`view-overridden 404->1`), clean on-foot `REPAIR_ASSIST` locomotion/kit pipeline (`vehicle` clobbers `53->0`), `KeepCaptureHoldAlive()` + 60 s `capture-hold-stalled` backoff (`stuck_share 2.1%->0.0%`), and lane opening build order placing Refineries 1/2 + outer lane refineries and coupled lane Forward Barracks before Radar while protecting post-Radar VF/Pad/first-vehicle rollout.
    - **Refinery wall chains, Spawn-APC terrain cover-park, fair building sight & RPG vehicle lock (`bot_empires_action_owner.h`, `bot_empires_deployables.cpp`, `bot_empires_vehicle_aim.h`, `bot_empires_vehicle_combat.cpp`, `bot_empires_team_intel.h`, `bot_empires_skirmish.cpp`):** `EmpiresActionCapabilities::preserveKitOnWalk` keeps `kit+0x5c4` alive across short wall-chain steps (still switching to firearms on enemy sight/damage), bounded chain-loss recovery, `92..116 HU` stand spacing, `0.08 s` game-time tap release, building clearances (`520/240/160/85 HU`), `emp_resource_point` build-ray filtering & Stage-5 navmesh wall-buildup routing (`wall-chain-lost 9->0`, `deploy miss 14->0`); terrain-Z projection for Spawn-APC anchors/probes, `clamp-enemy-base` debounce (`156->0`), 4th cover ring (`2400 HU`) & flank staging; scaled fair building/CV sight (`4800 HU` + `+150 HU` probe); and vehicle-center `m_rpg.guideTarget` lock (`rpg-shot 3/3` at 2481–2861 HU).
    - **Safe root-cause fixes (`bot_navmesh_stuck_block.h`, `bot_navmesh_api.cpp`, `bot_empires_team_director.{h,cpp}`, `bot_empires_commander_economy.{h,cpp}`, `bot_empires_action_owner.h`, `bot_empires_use_build.cpp`, `bot_empires_engineer.cpp`):** Prevented infantry `steepLow` box blocks from sealing the bot's standing area or any area's last open exit (`last-exit 4->0`, `last-exit-respawn 2->0`); moved `engineerQuotaNext` into `TeamState` (mapchange reset) with immediate `EmpiresTriggerEngineerQuotaNow()` on CV entry + `ShouldReserveForOpeningRefinery()` zero-engineer Radar unblocking (Crossroads NF M1 `3:46->0:23 Ref / 0:53 Radar`); added `PreemptionPlan::clearUseBuild` with `LOOK_VECTOR` reset & `too-far` guard; and replaced bogus `WARN repair=result=FAIL reason=build-assign-ended` on completed builds (`27->0`) with `completeEmpiresEngineerRepairAction()`.
    - **Open:** live human playtest verifying all recent changes in real player sessions.
25. **Multi-wave playtest hardening (`TODO 53–82`, 10.12., build `b39acf4844cb1caf`).** Built and verified with `scripts/dev_build.sh` (`0` undefined Empires symbols, MSVC-clean), `scripts/run_unit_tests.sh` (**79/79 PASS**), `scripts/dev_check.sh` (**6/6 PASS**: `unit 79/79`, `chain 11.6 s`, `long-move retries=0`, `pad 37 s refit`, `turret 30 s`, `revive 27 s`), `scripts/dev_quality.sh fast` (`4/4` / `9/9` audits `0 FAIL`, `0 owner_conflicts`, `0 cmd_clobbers`), and 1× live verification runs (`emp_coast`, `emp_crossroads`, `emp_rainbowroad_b4`):
    - **Packages A–E (`TODO 53–63`):** Real lateral-span 3-lane map geometry, `< 50 %` finished-building lane defense (`ShouldDefendDamagedBuilding`), sequential VF (`FactoryBaySlot` + `vf-queue-wait`) & repair-pad (`pad-queue-wait`) staging queues, commanderless vehicle-arena auto-detection (`rcbot_empires_vehicle_arena_mode`), infantry full-auto burst cadence (`WEAP_FL_HOLDATTACK`), and `emp_eng_map_brush` nav alignment.
    - **Waves 1–3 (`TODO 64–75`):** Repair-pad queue hysteresis & tight-gap Ring-5+ placement search; 66-Hz guided-RPG sync (`beforePlayerCommand`/`applyCustomLookAngles`, up to 6 s lock) & Grenadier full-auto machine pistol; central idle grenade holster (`holsterEmpiresGrenadeIfHeld`); sticky/stun approach with firearm until `<= 340 HU`; armed tank infantry priority up to `1650 HU`/`dz <= 450 HU`; `BASE_SIEGE` main-base defense mode (`<= 3000 HU`, fair out-of-sight emergency kill-spawn max 3, combat tank recall `<= 5000 HU`); uncaptured-flag capture discipline (`ShouldAllowScoutHide`/`ShouldProtectFlagCapturerFromAlert`); anti-oscillation sector-order hold (`12/22 s`) & 20 s interrupted-goal memory; `LaneEscortRotation` & coalescing; upgraded Lv2/3 MG turret tracking (`2000/3000/4000 HU`, 4-circle nav avoidance, proactive `los-cover`, Grenadier RPG-first counter-fire, tank turret push priority); and team-wide lane carpooling (`ShouldBoardFriendlyLaneVehicle`, 3 s pickup brake, clean disembark).
    - **Wave 4 (`TODO 76–77`, `emp_coast` 1× `20261210-190131` & 21-min live playtest `20261210-191233`):** Tree/foliage clutter rejection for APC cover-park (`IsParkSpotClutteredByTrees`) + soft tree clearance halos; universal geometric terrain-highway cost (`rcbot_empires_vehicle_highway_cost`, `rcbot_empires_vehicle_road_overlay_bonus 0.16` 4-corner BSP road-quad tie-breaker); clearance-centered elastic corridor spine smoothing (`rcbot_empires_vehicle_corridor_smooth`); open-road steering slew damping, smooth replan handoff & situational right-hand passing (`rcbot_empires_vehicle_lane_pass`); and hull+roof repair-pad bay centerline probing (`SelectBestPadBayLateralOffset`, `kPadEntryArriveRadiusHU = 65`). Coast 1× road usage `38.2 % -> 67.5 %`, cruise steering sign flips `37.5 % -> 24.2 %`, live `vehicle lane-pass`, `0 give-ups`, `0 bail-outs`, `0 cv_lost`, `0 owner_conflicts`, `mg_damage_rate 76 % (41/54)`.
    - **Playtest follow-up 2 (`TODO 78–82`, `emp_rainbowroad_b4` 10b 1× `20261210-194910`):** Removed synthetic `lane-advance:-1` spots and gated buildup on real own-half objectives (`ShouldRestrictBuildupToOwnHalf`, max `150 s` / `90 s` with 1 forward barracks / off when `own_half_obj=0`, eliminating `453 s` `buildup-rally:-1` hangs -> `stuck_share 0.0 %`); closed 6 squad-splitting leaks (`kMaxGoals = 4`, balanced 4-squad lane assignment, local `alertHold`, own-lane flag hold, capped owned-flag passive defend share `<= 30 %`, flank-scoped engineer repair, forward barracks `spawnId` deduplication, bot commander squad exclusion `squad-commander-leave`); added proactive APC armor-flee (`ShouldApcFleeEnemyArmor`/`ShouldHoldApcArmorFlee` holding retreat `6–18 s` at 100 % HP until clear/reinforced); added deterministic 9-slot infantry corridor & wide-portal lateral march spread (`bot_navmesh_spread.h`, foot infantry only -> BE `1190 HU` road spread, NF parallel lanes); exempted all `rainbowroad`/`monochromeroad` variants from `vf-grace` (`reason=map-exempt` -> immediate Heavy Tank buys); and added nearby unfinished-building assist (`<= 1000 HU`, excluding `emp_eng_walls`) for free Engineers (`engineer nearby-unbuilt-assist`).
    - **Open:** live human playtest verifying `TODO 78–82` (especially proactive APC armor-flee and 4-squad Coast spread).
26. **VPhysics-aware vehicle controller v2 & Palmbay/Crossroads gameplay blocker bundle (16.12.).** Built and verified with `scripts/dev_build.sh` (`0` undefined Empires symbols, MSVC-clean), `scripts/run_unit_tests.sh` (**80/80 PASS**), `scripts/dev_check.sh` (**6/6 PASS**: `unit 80/80`, `chain 11.6 s`, `long-move retries=0`, `pad 44 s refit`, `turret 31 s`, `revive 28 s`), `scripts/dev_wallwalk.sh` (OK, `2.3 s`), 1× parallel A/B benchmark `scripts/dev_drive_bench.sh`, and 12-minute 1× real-economy matches on both `emp_palmbay` (`FAIL: 2 -> 0`) and `emp_crossroads` (`FAIL: 0`, `WARN: 3`):
    - **Vehicle controller v2 (`rcbot_empires_vehicle_control_v2 1`, `bot_empires_vehicle_control.h`):** Coordinate-safe 3D `+Y`-hull pose (`ExtractHullPose3D`), synchronized 33-Hz kinematics & lightweight online `yaw_k`/`brk_k` adaptation, path-intrinsic curvature feedforward, asymmetric convergence-envelope yaw-rate damping, `SteeringRest` fast-center snap, sidehill crab-angle tracking, pitch-compensated braking & arrival speed cap, column time-gap following, and wheeled rolling-arc/K-turn arbitration. `dev_drive_bench.sh` at 1×: `+21..31 HU/s` and `4.2 s` faster arrival on `emp_coast`, `back-turns 2 -> 0`, `0.00 ms` CPU overhead.
    - **Palmbay & Crossroads match blockers:** Sticky commander seat return after self-build (`SelectCommanderSeatCandidate`), soft own-CV-lane fallback strictly for `VehicleFactory` when all building lanes are clear (`AllowOwnCvLaneFallbackForFactory`), commander self-build deferral + cross-map engineer dispatch guard while an unlocked affordable VF can be placed immediately (`ShouldDeferCommanderSelfBuildForPendingFactory` / `ShouldSkipFarEngineerAssignWhenDeferringForVf` / `ShouldSwapFactoryForForwardBarracks`), sector-hold `avoid` respect (`ShouldEmitSectorHoldFallback`, `goal_roam_loops 1 -> 0`), timed box-block `keepLastExit` + `emp_eng_walls` behind-box exclusion (`0` wall-block traps / `0` `no-path-trap-respawn` suicides), early-match 360 s cap on `vf_grace` (`EffectiveVehicleGraceForMatchTime`, `reason=late-match`), CV-range-filtered + VF-offset repair-pad fallback (`NO_SPOT type=4` `6 -> 0`), and resumable radial-sorted `NearBuildingScan` (`us_commander_place` max `151.5 ms -> 15.8 ms`, `bot_frames_>=15ms` `289 -> 31` on Palmbay / `18` max `32.4 ms` on Crossroads).
27. **Vehicle flag capture & anti-runaway hold (`rcbot_empires_vehicle_flag_capture 1`, 23.12.).** Built and verified with `scripts/dev_build.sh` (`0` undefined Empires symbols, MSVC-clean), `scripts/run_unit_tests.sh` (**81/81 PASS**), `scripts/dev_check.sh` (**6/6 PASS**: `unit 81/81`, `chain 11.7 s`, `long-move retries=0`, `pad 31 s refit`, `turret 27 s`, `revive 25 s`), 1× A/B on `emp_vehicletraining_2013` (8 bots: baseline `0/6` flags captured -> fix **`6/6` neutral flags captured**, including `playersRequired=2` flags, `0 give-up-exit`, `0` false unreachable), and `emp_coast` Bunker non-regression check (`flag-cap-unreachable geom=0 probed=0 -> overwatch 30s`):
    - **Root cause & fix (`bot_mods.{h,cpp}`, `bot_empires_vehicle_flag_capture.h`, `bot_empires_vehicle*.{h,cpp}`):** Seated players in Empires trigger `emp_cap_point` capture brushes and count toward `playersRequired`, yet vehicles previously hardcoded a `1020..2200 HU` standoff ring around all flags, deadlocking vehicle-only maps (`emp_vehicletraining_2013`) and driving back out if pushed onto the flag. `CapturePointObservation` now exposes brush bounds and `playersRequired`; `EmpiresVehicleFlagCap` coordinates a bounded 1–3 vehicle capturer quota inside vehicle-reachable triggers (verified via `ClipRayToEntity(..., MASK_ALL)`, `VehicleCapSpotFree`, and `BuildVehiclePath`) while extra tanks hold outer overwatch, tightens approach arrival to `55 HU`, holds rotatable-turret tanks inside the zone while firing (`forceHoldWithTarget`), caches unreachable infantry-only flags (bunkers/boats/towers) for 30 s, includes unarmed Jeeps in front flag play, preserves Spawn-APC `apc-cover-park` on standard Commander maps, and holds any non-retreating vehicle already inside an uncaptured/contested flag until capture completes.
28. **DMZ player-capacity doors & placed walls for vehicles + immediate open-door unblocking + Barracks intruder visibility (23.12.).** Built and verified with `scripts/dev_build.sh` (`0` undefined Empires symbols, MSVC-clean), `scripts/run_unit_tests.sh` (**82/82 PASS**), `scripts/dev_check.sh` (**6/6 PASS**: `unit 82/82`, `chain 11.9 s`, `long-move retries=0`, `pad 30 s refit`, `turret 26 s`, `revive 24 s`), and targeted live checks (`emp_canyon` Barracks intruder 1× kill in 6 s; `emp_dmz_b1` closed-door north routing with 0 door stalls; `emp_crossroads` placed `emp_eng_walls` obstacle passed in `6.26 s` with 0 stucks; 24-bot `emp_dmz_b1` natural `players_unlock_bridge` closed → open transition unlocking `door_tunnel1` -> both teams advancing through the opened tunnel and capturing `southflag` with 0 false `northflag` suppression):
    - **DMZ auto doors, `func_clip_vphysics`, placed `emp_eng_walls` & open-door routing (`bot_empires_vehicle_gate_wall.h`, `bot_empires_world_snapshot.cpp`, `bot_navmesh_api.{h,cpp}`, `bot_navmesh_provider.cpp`, `bot_empires_vehicle_{combat,drive}.cpp`):** Added `func_clip_vphysics` (`CFuncVPhysicsClip::Spawn @ 0x5d6460`, `FSOLID_NOT_SOLID` + `m_bDisabled`) and thin barriers (`movableGates`, solid `emp_eng_walls > 18 HU`, built `emp_eng_map_model`) to vehicle portal-crossing edge checks across `CollectAreasOverlappingExtent` (fixing large `1050×1050` nav areas such as DMZ `Area 63`/`51`), rejected partial dead-ends into closed doors/walls, gated stale `route-keep` and blind straight-line fallback, added 2-vehicle epoch-coupled unreachable goal suppression (`VehicleUnreachableGoalCache`), and added `NotifyGateOpened()` + sliding wall-pocket link-drop detection + Z-axis & live clip checks in `VehicleNavWorldEpoch()` so infantry and vehicles immediately use newly opened doors.
    - **Barracks interior sight & indoor repair breakout (`bot_empires_fire_line.h`, `bot_globals.cpp`, `bot_empires_skirmish_logic.h`, `bot_empires_engineer.cpp`):** Filtered invisible `emp_building_*physbox` (`CEmpBuildingVehiclePhysbox::Spawn @ 0x619640`) and non-blocking restriction/trigger volumes from Empires optical sight traces (`CTraceFilterVis` / `CBotTraceFilterPassTwo`), and aborted indoor `barracks-repair` immediately when a visible enemy closes within `650 HU` or enters the barracks.
29. **Infantry base-breakout, walk-trigger `func_breakable` navgen/runtime bridging, symmetric crouch-jump rescue, `SF_DOOR_PTOUCH` rotating doors & narrow `46 HU` doorway centering (`emp_boohouse_b1`, 25.12.).** Built and verified with `scripts/dev_build.sh` (`0` undefined Empires symbols, MSVC-clean), `scripts/run_unit_tests.sh` (**82/82 PASS**), `scripts/dev_navgen.sh emp_boohouse_b1` + `tools/check_nav.py` (**`603/603` areas = `100.00 %` in 1 component, `0` unreachable spawn points across `66/66` pairs**; pre-existing 2-component `.nav` also auto-healed at map load to `main_scc = 593/594`), a 10-bot 1× match on `emp_boohouse_b1` (`20261225-171011`: **`stuck_share = 0.0 % (0 s / 1718 s)`**, **`idle_share = 1.3 %`**, **`63` kills**, `60` crouch-jumps, `0` `func_door_rotating` blocks, `owner_conflicts = 0`, `cmd_clobbers severe = 0`), and `scripts/dev_check.sh` (**6/6 PASS**: `unit 82/82`, `chain 11.6 s`, `long-move retries=0`, `pad 30 s refit`, `turret 25 s`, `revive 23 s`):
    - **Walk-trigger `func_breakable` & 2-area `JumpConnector` (`bot_empires_doors.h`, `EntityUtils.cpp`, `nav_generate.cpp`, `bot_navmesh_api.cpp`, `bot_navmesh_perf_logic.h`):** `ParseTriggerBrokenBreakables()` identifies `health=0` `func_breakable*` brushes broken by enabled `trigger_once`/`trigger_multiple` walk volumes (excluding button/secret breakables) for both `p_nav_generate` and map-load `BridgeTriggerBrokenBreakableGaps()` healing; fixed `JumpConnector::TryToConnect` passing `jumpArea` instead of `sourceArea` as `expectedNext` on 2-cell `NAV_MESH_JUMP` chains (bounded by `JumpCrouchHeight`/`DeathDrop`); and extended `ShouldAddCrouchJumpRescueClimb` symmetrically (4-pass fixed point) so sunken courtyards/bases with 1-way drops from `mainScc` reconnect alongside elevated plateaus.
    - **Touch-only rotating doors, low stepping props & narrow doorway centering (`bot_empires_doors.h`, `bot_navmesh_stuck_block.h`, `bot_navmesh_provider.cpp`, `bot_navmesh_spread.h`, `bot_navmesh_api.cpp`):** `DoorAhead()` presses `+use` only on `+use`-operable doors (`prop_door*` or `SF_DOOR_PUSE = 256` without `SF_DOOR_IGNORE_USE = 32768`, verified against `CBaseDoor::Use @ 0x5f73d0`) and avoids 60 s behind-box seals on unlocked `SF_DOOR_PTOUCH` doors, `prop_physics*` furniture, and low stepping props (`<= 66 HU`); `TryCenterNarrowCorridorCoord()` recenters `< 40 HU` 1-cell navmesh doorway strips between measured `31–68 HU` brush jambs with perpendicular doorway exit insets while keeping room-center insets on open corners and drops.
30. **Vehicle standing time, long-range vehicle fights, sky gaze, first vehicle & engineer cover loop (27.–28.12.).** Built and verified with `scripts/run_unit_tests.sh` (**82/82 PASS**), `scripts/dev_check.sh` (**6/6 PASS**) and six 10-bot 1× matches on `emp_crossroads` / `emp_palmbay` without a crash. All match figures are single runs; a test with human players is still open:
    - **Standing at flags (`bot_empires_vehicle_flag_capture.h`, `bot_empires_vehicle_{combat,drive}.cpp`):** Per-flag capture claims, an overhang watch and braking in front of solid obstacles. Share of vehicle time spent standing for 6 s or longer on `emp_vehicletraining_2013`: 8 bots 32 % → 14 % (`20261227-203928` → `212711`), 4 bots 27 % → 18 %.
    - **Long-range fights (`rcbot_empires_vehicle_long_range 1`):** In a scripted duel at 4290 HU (`20261227-214539`) both sides fired back after far hits; with the old rule for BE (`214546`) only NF fired. No far fight occurred in the 10-bot matches, and return fire beyond 5500 HU is covered by unit tests only.
    - **Gaze (`bot_empires_look.cpp`):** Bots no longer look at the map origin when they have no look target, and a look-around point from the commander view is dropped after leaving the CV.
    - **First vehicle:** Without a human Commander the team's first vehicle needs only `330` resources. Time from finished factory to first vehicle (one or two matches each): Crossroads NF 235 → 101 / 11 s, BE 290 → 28 / 41 s; Palmbay NF 100 → 128 / 80 s, BE 72 → 41 / 24 s.
    - **Engineer cover while building (`ShouldRelocateToShelter`, `HasArrivedAtShelter` in `bot_empires_engineer_surface.h`):** Engineers no longer cancel a build to run to the shelter they already stand at. Repeated arrivals at the same shelter on Palmbay: 14 (`20261227-213846`) → 0 in two matches (`20261228-001453`, `001458`), which also had fewer shelter runs overall (4 instead of 23 arrivals).
    - **Open:** 24–48 s waits in flags that need two players; surplus tanks idle on the overwatch ring; tanks standing near `(10190 -11190)` and crawling at a prop near `(-9460 -7620)` on `emp_vehicletraining_2013`; `emp_palmbay` flags 131/134 have no vehicle spot; a report that bots cannot be run over was not reproduced (11 of 12 bots died under a moving NF heavy tank).

## 1. Being measured

- [x] **Combat v2 wave 1 (`rcbot_empires_combat_v2`, default `3`), navmesh last-exit & vehicle-embedded escape, and goal-roam `point-lost` fix:** hidden current targets no longer block closer visible enemies (with plain-factor competition so targets do not ping-pong), corner look traces are cached for 0.2 s, infantry aim uses a bell-shaped settling error, and guided RPGs aim steadily without lead. `rcbot_empires_nav_keep_last_exit` (default `1`) caps permanent world-geometry link blocks at 60 s for the last open exit of the bot's current area, and bots embedded inside a vehicle/CV hull walk out or respawn cleanly (`vehicle-embedded-escape/-respawn`). Sector-hold `DEFEND` no longer picks an unheld flag, eliminating the `goal-roam` `point-lost` spam loop on `emp_palmbay` (10-bot 1x real-econ match `20261128-161127`: 1090 -> 0 `point-lost`, 0 `vehicle-embedded`, 0 `cv-lost`, 0.0 % stuck, `p99` tick 871 ms -> 30 ms). Two-stage curve braking (`rcbot_empires_vehicle_path_precision`, default `1`) is enabled by default.
- [x] **Engineer blocked after a rejected turret placement (K11):** a rejected placement leaves the kit's build
  item selected, so later repair attacks kept trying to place and no building gained health until the engineer
  died; the turret build action could also outlive its 20 s deadline because `WAITING_FOR_SELECTION` returned early while aim failed to converge. Engineers now deselect the item before repairing (`engineer-repair deselect`), check the action deadline inside `WAITING_FOR_SELECTION` (`aim-convergence-timeout`), and keep the 10 s watchdog (`stall-escalate who=engineer-build reason=deadline-missed`). Verified in 10-bot 1x real-econ Coast (`20261128-161116`) and Palmbay (`20261128-161127`) matches: 0 `who=engineer-build` stalls.
- [x] **Progress instead of fixed timers (`stall-escalate`):** each action checks locally whether it gets
  anywhere and escalates in steps (try differently, other goal, give up) with a `stall-escalate who=... reason=...`
  log line. Built: commander CV drive (25 s without net progress), vehicle buyers (skip unreachable route
  corners), engineers (20 s without health gain or movement: other stand spot, third stall gives the job back),
  infantry plans around vehicles, route drives (10 s without less remaining route, `route-no-progress`). No false triggers in 4x test runs; the original fault cases did not recur yet.
  Open: tanks on `emp_palmbay` still stall in the palm cluster (2800-3300, 800-1550) on the way to the front
  (palms probed, route points pushed off trunks, about one give-up per 14-minute run remains). Built: a stuck
  driver first backs clear for 3 s and replans (`clear-before-exit`) and holds out longer in the factory bay;
  empty own vehicles blocking the bay or ramp are adopted after 5 s (`bay-occupied`, `20261120-224310`: heavy
  tank driven out in 11 s), and a bot-abandoned field vehicle is retried once by another bot after 10 s
  (`adopt-abandoned`). Crossroads 10 bots (`20261120-223253`): 4 heavy tanks, 0 give-ups.
  Tank fights: the fire line ignores invisible `emp_eng_restrict` brushes (`20261121-105931`: 0 false
  blocks, direct hits at 750-2380 HU), and a persistent `fire-blocked` under 1500 HU escalates (6 s flank,
  then skip the target for 15 s).

- [x] **Match with production server values** (`emp_crossroads`, 10 bots, 20 min,
  production economy cvars, see `AGENTS.md`). Baseline: no vehicle in 20 minutes. Causes
  found: the commander could not get back into the CV when wedged against its hull (Use
  only fired within 200 of the CV origin); the CV drive goal lay inside a barracks
  footprint, the commander got out into a niche it could not leave; the commander left
  the CV to repair scratches (94–97 % HP) and the economy only runs in the seat. Fixes
  built and measured: hangs 232 → 10, research 61 at 324 s instead of 1034 s, both factories
  built. Vehicle purchases then failed silently: the game's `IsInFactory` traces up first, the
  buyer must stand under the factory roof (found with gdb). With that fix a bot bought and drove
  a light tank (quick run, 6 bots). Full match (10 bots, timescale 1, 20 min): BE bought and
  drove 3 vehicles, but NF built only one refinery: the bot chosen as commander kept starting
  refinery turrets (all failed) and lost its seat attempts. Fix built and measured in two
  15-min matches (in the second, both teams build radar and armory, NF also pad and factory); the
  five regression checks passed after the seat-reservation clock was corrected; that
  particular correction has not been tested with a human. A later pad test exposed an
  entry retry that could stall; the revised path passed the pad test, but the exact
  stalled situation has not recurred, so the fix is not yet demonstrated.
  Another match left the NF factory unfinished: the CV's building-avoidance search
  pulled its destination back to its starting point, outside the commander's walking
  range. The search now checks lateral destinations too. In a six-bot accelerated run
  NF completed its factory and a BE bot drove a purchased vehicle after 796 game seconds;
  the precise original configuration has not been repeated. An earlier regression run
  passed four checks; revive failed because the target was already alive, then passed
  on a separate retry.
  The revive harness now waits for the successful result rather than ending on an
  earlier unsuccessful attempt; a standalone run and all five regression checks passed,
  without reproducing the earlier premature-end situation.
  Final normal-speed match `20261114-141126-emp_crossroads-10b-20m`: both teams completed factories and each drove three purchased
  vehicles; one NF commander drive got stuck, then the next attempt reached the factory.
- [x] **Commander stalls on a refinery turret job (1.6):** in an 11v11 Coast match (`20261128-154057`), the NF commander left the CV before placing a Radar to build a refinery turret, got hijacked by distant spotted-enemy reports (`SCHED_FOLLOW_LAST_ENEMY` 5100–7346 HU away), and looped turret attempts without re-entering the CV. Fixed: spotted-enemy / `SCHED_FOLLOW_LAST_ENEMY` now ignore active commander/build/turret/deploy/revive/heal jobs and enemies beyond 2000 HU; the commander only leaves the CV for a refinery turret when no free field engineers exist and Radar/research is already placed, makes a single attempt per sortie, and immediately hands back to `tickCommanderEconomy()` to re-enter the CV. Verified in 10-bot 1x real-econ Coast (`20261128-161116`, NF/BE Radar placed at 0:08/0:09, both VFs placed) and Palmbay (`20261128-161127`).
- [x] **Resource goal reachability (5.20/5.18):** a generated-map run logged 185
  `no-path` results for resource targets on navmesh islands. `navmesh-plan-failed`
  now logs start/goal areas and components, goal candidates are filtered by
  component reachability before selection, and an unreachable goal is dropped at
  once. In the 10-bot Crossroads match `20261120-122757` there were 0
  `navmesh-plan-failed` and 0 `no-path` results (baseline `20261120-120044`: 168
  and 55). The remaining Rainbowroad resource failures are not re-measured.
- [ ] **Vehicle jam at the Crossroads BE gates (3.16b):** in a 22-bot match (`20261124-202404`) BE lost
  90:132 tickets despite 37:15 vehicles; waiting vehicles at `be_gate1` reversed five times, gave up
  and left wrecks in the lane. Route points in tight lanes are now centred, keep half a width off walls
  that run along the route, and get a straight approach point whose axis spans one vehicle width
  (`rcbot_empires_vehicle_wall_clearance`, `rcbot_empires_vehicle_narrow_cost`). `scripts/dev_gate.sh`,
  two vehicles at once, 4x: west exit 10/10 passed, 0 give-ups (lane logic off 10/10, 0; before the
  side-wall fix 7/10, 3); east gate 6/8 passed with the lane logic, 4/8 without. A queue (wait behind a
  moving own vehicle, head-on tie-break) was worse twice (east gate 4/10 vs. 9/11: both vehicles waited
  for each other) and is not included. A single BE heavy (`GATE_VEHICLES=1 scripts/dev_gate.sh east`) still
  enters `be_gate1` 45-55 degrees skewed from the north-west: the approach point is dropped because its
  straight run hits the gate wall (`rej_trace` in the `vehicle-nav` log), and the stuck check misses the
  crawl because turning in place resets it. An earlier crawl check raised give-ups in the two-vehicle
  test (4 vs. 1 in 4+4 runs) and a shorter run-in added reversals; both were not kept. In 10-bot matches the jam hardly forms, so the match effect is
  not measured; open: a 22-bot match, residual reversals at the lane entry.
- [ ] **Tank combat (3.21) and vehicle goals (3.24):** tanks hold position and fire
  at static buildings from 550–1500 HU, the fire-line check ignores physboxes, panels
  and vehicle clip brushes, and side-on facing is used only against armed targets in
  direct combat. Vehicles pick base defence, front flags, enemy refinery/barracks/
  factory/radar, then the CV. In `20261120-122757`: 6 vehicles bought (baseline 5),
  no facing stalls, a 2-vs-1 tank fight, two cannon refills at an ammo crate.
  **Turret aim fixed:** the tank turret reads the command view angles relative to the
  hull, not as world angles; cannon and MG shots flew rotated by the hull yaw and almost
  all missed. The bot now rotates its aim into the hull frame. The fire-line check also
  ignores resource points (shells pass through them in the game). Short test
  (`scripts/dev_quick.sh`, 1x): 0 hits before, 8/8 after (refinery 150 -> 92). 10-bot
  Crossroads match `20261120-132819`: tanks destroyed 4 refineries (before: 0), tank duels
  now deal real damage, 0 bail-outs (before: 4). Commander build assignments no longer
  pull an engineer off a running vehicle repair call. Buildings and the CV are targets only
  when in sight and when no vehicle or infantry target is in range.
  **Goals by game flow:** defend (enemy tank within 3000 of the own CV or a refinery), hunt
  (enemy tank within 6000 seen by the tank or a teammate), support the front from a point
  with room for the vehicle 1200–1600 before a contested flag (never into it), push on enemy
  buildings only without a contested front, then the CV. Retreating without a repair station
  parks at a free, reachable spot next to the own CV (no building within 200). Buyers get a
  walk limit by distance (90–300 s) and the commander's order leash no longer pulls them back.
  Commander buildings no engineer could take after 6 tries no longer stall the build order.
  10-bot Coast match, 10 min, 1x: 0 tanks (`20261120-154142`, 15 min, stalled economy) ->
  4 tanks (`20261120-165710`), all goal kinds used, 5 retreats, 3 repairs, 0 give-ups,
  0 bail-outs. MG lead fixed 21.11.: the vehicle MG is hitscan (`Speed` in `vehicle_weapons.txt`
  applies to projectile types 1-4 only), so the old range/1000 lead missed moving infantry.
  Without lead (log line `vehicle mg-engage`), moving infantry at 500-900 HU took 1.5 -> 23.2 HP/s
  in two Crossroads 10-bot 1x matches. Palmbay `160030` recorded hunt, front and CV goals. Priority when an APC and an immediate CV threat coexist is still open.
- [x] **Coast refineries without an engineer stand spot (5.8e):** diagnostic tracing (`20261128-160209`) showed `no_ground=64(solid=64,hit=emp_resource_point)` — the non-solid `emp_resource_point` placement volume blocked the work-spot ground probe. `CBuildStandTraceFilter` now ignores `emp_resource_point` in addition to `emp_building_vehicle_physbox`. Verified in a short Coast test (`20261128-160552`: `Res_Point_1` accepted on `try=1` and built to 150/150 HP in 9.1 s) and a 10-bot 1x real-econ Coast match (`20261128-161116`: NF/BE refineries finished at 44/88 s, 0 `no_ground`).
- [x] **Infantry against buildings and the CV (3.23):** grenadiers use RPG and mortar
  from a stand point outside the building box; in `20261120-122757` a grenadier
  destroyed an NF MG turret by mortar (100 → 61 → 22 → destroyed). Rifleman sticky
  charges (`weapon_emp_*_sticky_grenade`, ≤ 420 HU) and scout sabotage (`IN_USE`) are
  implemented; scout sabotage was confirmed live (`20261120-231458` on an enemy refinery),
  rifleman stickies once pressed fire before the grenade was in hand (no throw); the throw now
  waits for the grenade and was confirmed on an enemy refinery (damage alert right after).
- [ ] **Commander vehicle drive can get stuck:** in the production match an NF commander
  recovered on its second attempt. Identify the obstacle with a verified demo if it recurs.
  On `emp_slaughtered`, the CV stopped in front of the radar on the same approach at
  normal speed (`20261115-175843`) and at 4× (`20261115-175413`). The driver now keeps
  the detour around the radar and starts a reverse turn at low speed if the next point is
  behind the vehicle. With the same start and goal (`20261115-180657`), arrival took
  about 4 seconds at normal speed versus 8 before. At 4× it took 287 game ticks versus
  591 with only the self-vehicle exclusion (`20261115-180116`). Both new runs arrived
  after one planned reverse turn with no stall. All five checks in `dev_check` passed.
- [ ] **Refinery MG turrets fail silently** (BE 5/5, NF 1/2 in one match). The same spots worked
  in earlier runs. Turret allotment and engineer restrictions are possible causes.
  The game's `TextMsg` rejections use a different engine interface from the existing
  hook. Crossroads and Palmbay each reproduced a failed placement, then built the turret
  from a different spot and angle. Capture the reason for the failed attempt.
- [x] **Diagnostic logs off by default** (`rcbot_empires_debug_log`): two-bot runs
  `20261114-143708-emp_crossroads-2b-2m` and `20261114-143815-emp_crossroads-2b-2m`
  produced 23 and 90 `[RCBOT2]` lines with diagnostics explicitly off and on respectively;
  five regression checks passed with diagnostics on. Vehicle logging was not exercised.
  The user chose to keep diagnostics off by default for readable normal server logs;
  the test harness enables them, and manual runs can set the cvar to 1.
- [x] **MOVE completion distance (3.18).** Streetsoffire off-mesh orders ended 63 HU from a nearby edge target, 308 HU from a blocked ground target and 196 HU from its roof counterpart on the upper level. The bot reported completion without stalling.
- [ ] **Team director and bot commander orders (built, measuring, 5.4/5.8/5.28):** per team a small picture every
  1.5 s (phase push / base alert / stabilize, up to two push and two hold goals, alert target, tickets). Free infantry
  (no engineers, EngiBots, drivers, bots with a human order) is split ~50/30/20 push/hold/defense (with `rcbot_empires_lean_defense` 2, the default, no standing
  defender and no hold goal on the own side while no alert is active; defend/sector spots are patrolled every 12 s with `rcbot_empires_defend_patrol`), at least one
  defender on a base alert; the seated bot commander gives each group an *attack location* order on its goal
  (`commander-sector`), bots stay within 450 of it. Without reachable flags push goals are the nearest enemy
  refinery / forward barracks and the free resource point nearest the middle of the map. Defenders spawn and walk
  to the threatened building. Tactical kill-spawn (`rcbot_empires_kill_spawn`) re-deploys a defender or a far
  vehicle buyer under strict rules (no combat 6 s, spawn 3800 closer, tickets > 20 and 25 %, 90 s per bot).
  Measured with 10 bots at 4x: palmbay kills 13 vs 20 against the cvar off (the first version was passive: 1 vs 41),
  coast flag captured by an ordered bot; open: kill-spawn for defenders never triggered yet, contact rate on coast
  (kills 15 vs 33). Roles now last at least 40 s and an alert at a hold goal is answered by the holders
  (palmbay 4x push<->defense swaps 16/15 -> 10/9 per match); open: a team with only one free infantry bot still
  sent it back and forth when alerts at a forward refinery kept returning (Palmbay 1x run `171039`: nine push/defense switches for BE userid 11); now an
  alert lasts 40 s after its last trigger and moves to another building only for a clearly stronger threat, and a
  bot stalled at a building forbids that mesh link for 60 s (palmbay 1x: swaps 11 -> 8, max per bot 9 -> 3, a 4 min
  stall at the own barracks -> 68 s). How the roles feel needs a human test.
- [ ] **Hot zones (built, measuring, 8.1, `rcbot_empires_hot_zones`):** three deaths of a team on foot within
  30 s and 700 units make the spot hot for 90 s (each further death there renews it); that team's routes pay to
  enter and per unit inside, so the next wave detours. Only real kills count. Test kill zone at the NF base exit on
  Crossroads (9 bots, 4x, 5 on/off pairs): 41 vs 84 deaths in the zone. Earlier 10-bot matches rarely formed such
  clusters (about once in 15 matches), while 21-/22-bot matches naturally created, extended, and expired 10–26 hot
  zones per match (33 multi-bot runs total); in-match route detouring has no separate log line. Open: bots already on
  a route do not replan; waiting for armour, seismic or mortar on the spot.
- [x] **Self-preservation (verified in matches, 8.2, `rcbot_empires_self_preservation`):** two teammates (humans
  too) killed by the enemy within 8 s and 600 units of a bot make it fall back 300-450 units from the killer,
  preferably out of his sight, and crouch there for 5 s; in a fight it backs off and breaks the sight like when
  outnumbered. 20 s cooldown. Scripted test (`empires_test_near_death`): 316 units back, killer distance 800 ->
  1116. Naturally confirmed across 21 multi-bot matches (10-bot Palmbay and 21-/22-bot Crossroads/Rainbowroad runs,
  with hidden fallback spots, completed 5 s retreats, and in-combat `shaken` cover).
- [ ] **Engineers help human tanks (built, measuring, 8.3, `rcbot_empires_buddy_repair`):** a free engineer bot
  repairs a damaged own vehicle that stands within 1200 units, unasked, when a human drives it or it is parked
  empty; it uses the normal repair walk and works until hull and armor are full. Scripted test (empty damaged tank
  next to the engineer): repaired to full. A bot-only 10-bot match had no trigger and no change in building.
  Open: repair from behind cover, bots waiting while a human heals them, APC drivers waiting for a human to board.
- [ ] **Humans first (built, measuring, 8.3, `rcbot_empires_humans_first`):** engineers prefer hurt humans and leave
  a bot patient for a hurt human in reach, serve human ammo calls before bot calls, and a damaged human-driven
  vehicle nearby replaces a bot's repair call (a bot call waits while a human vehicle is repaired). Scripted heal
  test with a bot counted as human (`rcbot_empires_test_human_userid`): the engineer left the bot, healed the
  "human" from 42 to 100 and went back. The ammo and repair order is not tested in a scenario yet.
- [x] **Refinery walls, engineer walked away mid-click:** the commander's refinery escort took the engineer
  6200 units away while it clicked the first wall point (`wall-start-lost` three times). The escort now skips an
  engineer whose wall/radar job is at work or near its stand, like building assignments already did. Three pad
  runs with walls on: 3/3 full three-piece chains, no `wall-start-lost`.
- [x] **Low steep edges (8.1a):** a stuck at world geometry that blocks the feet with a face steeper than
  45 degrees but is free 20 higher blocks every mesh link within 32 units at once (`navmesh-steep-block`).
  Crossroads west bridge (-3800 -5087), same scenario: 45 stucks in 8 runs -> 5 in 6 runs, 0 plan failures.
- [x] **Water:** bots surface after 5 s with the head under water and avoid deep water when land is possible;
  vehicles ford only as deep as their body centre stays dry (the game stops the engine after 1 s and deals
  20 HP/s once the centre is wet). Palmbay boat flags are captured by swimming to the boat ladder, climbing
  onto the deck, and jumping back into the water afterwards (verified in 10-bot 1x match `20261122-124651`).
  Fords on `emp_cyclopean` are not measured yet.
- [ ] **Gates:** doors and sliding gates (`func_movelinear`) count as passable when generating, and routing
  blocks the links a gate covers while shut (`navmesh-gate`). Door-button parsing disambiguates duplicate
  targetnames by BSP origin (`emp_mvalley`), skips timed auto-closing buttons (Crossroads 15 s base gates),
  selects a front-side line-of-sight stand, releases claims on death, and supports `func_movelinear`
  (`as_escort` 3/3 including pillar tunnel verified in `20261124-181431`). Built `emp_eng_map_model` walls and
  `emp_eng_map_brush` ramps are detected live (`emp_crossroads` built ramp detoured in `20261124-180923`,
  APC gate drive verified in `20261124-181243`). On emp_dmz_b1 (paths open by player count) the
  `no-path` everywhere came from an enemy turret's danger circle being forbidden while the only open way ran
  through it; entering the circle is now very expensive instead of forbidden. Open: the DMZ flag rock has no
  upward link in the mesh (a crouch-jump link of about 52 would be needed). On emp_slaughtered the flag sits
  743 above the nearest mesh area and is skipped; how to get up there is open.

## 2. Needs a human player

- [ ] EngiBots (`/buildengibot`, community request): purchase, limit, leash, building help,
  base/pad vehicle repair (without repair calls and even with `rcbot_empires_vehicles 0`,
  `20261120-190522` 75 → 150 HP), guard return, physbox filtering, commander-econ exclusion,
  and map-change cleanup are implemented and pass `dev_engibot.sh` and `dev_check.sh`. Turret
  on an "attack location" order: placed on the second try and built 100/100 in 3.9 s (bot
  commander). Console command `buildengibot` as a fallback for `/` chat under SourceMod.
  First human test (15.11.) issues are fixed and the SourceMod crash fix moves the purchase
  to the next server frame; retest with a human player is open.

- [ ] Orders from a human commander (community test: guard/stop ignored, bots ran off). Now testable without a
  human: `rcbotd empires_test_unit_order` makes the commander bot send `emp_unit_order_list` + `emp_unit_order`
  like the game UI. Measured: move, abort, attack location and guard (infantry follow the guarded unit, engineers
  build or repair the guarded building: barracks, radar, armory, repair pad, factory). New
  `rcbot_empires_engineer_help_human`: with a human commander up to 2 engineers per team build and repair near the
  CV on their own. Open: attack target (type 3) on an enemy cannot be given by a bot commander (the game only accepts targets
  that were transmitted to the commander's client); the bot side shares the guard code. With a test hook that marks
  the enemy like a commander view does, attack target is accepted and the bot follows the target; a guard on a
  damaged refinery was repaired in 10 s (`scripts/dev_orders.sh`). Open: a navmesh trap on emp_streetsoffire near
  (-4245 -5424), confirmation with a real human commander.
  `Bad SetLocalAngles(..., -nan)` about twice a minute: a NaN view angle is now zeroed before the user command
  and logged (`viewangles non-finite`), the source is still open.

- [x] Hand the CV seat to a human commander: confirmed in an 11v11 human test (26.11.); move, guard and attack orders from the human commander were followed. Open: order abort, "Roger"/"Negative" replies.
- [ ] Vehicle MG effect, scout binocular spotting, engineer behaviour under a human commander.

## 3. Driving and intermittent bugs

- [x] **Server hitches from building detours with many bots.** With 22 bots, grid detours around buildings took up to 0.4-0.9 s per route (later up to ~290 ms). Like 0 A.D. rasterises static obstructions once, cells are now evaluated on demand and shared per building for 15 s, the start cell is searched only near the entry and A* stops at the first clear exit (`rcbot_empires_nav_detour_fast`). Rainbowroad, 22 bots, 8 minutes: plans over 50 ms 96 → 0, longest 115 → 27 ms, planning time 22.2 → 2.2 s; plan-both runs: 817 of 817 agree on success, 622 of 743 routes identical, most others within one cell.

- [x] **CV arrival and reverse turns (Palmbay):** the CV now slows to about 250 u/s in the last
  800 units before its goal (it used to arrive at 520-570 u/s and slide down the slope behind the NF
  build site), and reverse turns no longer restart while a vehicle still rolls backwards or keep
  throttling above 250 u/s backwards (a CV backed off a cliff near its base that way). Palmbay 4x:
  three of three site drives arrived on the plateau. Open: one CV wedged its nose under a static
  structure beside the NF refinery and could not back out (once in about 70 site drives); routes do
  not keep clearance from static props for a 284-wide vehicle. Confirm in a 10-bot 1x match.
- Compare normal steering and short handbrake inputs on open ground at matched entry
  speeds. Measure yaw change, lateral speed, space used and time to stable forward travel.
  The first two modes of `scripts/dev_turn.sh <1|2|3|4> [map] [nf|be]` sample the same steering input
  with and without a 0.2-second handbrake pulse after an in-place debug purchase.
  On Crossroads at normal speed, two pairs per chassis ran to completion on November 19.
  The NF Light used 875/833 HU and 852/859 HU of lateral space after two seconds.
  The BE AFV used 779/760 HU and 773/779 HU. Each pair lists steering alone first.
  Neither chassis consistently used less space with the pulse. Starting positions
  and entry speeds varied. Fixed starts and tighter speed matching remain open.
- Trial an anticipatory speed cap on regular NF Light and BE AFV routes.
  Straight braking from around 500 HU/s reduced speed below 80 HU/s in about
  1.0–1.1 seconds on Crossroads. The experimental `rcbot_empires_vehicle_curve_speed 1`
  setting uses up to three route corners to estimate the speed cap, with no
  added collision traces. Four corridor runs completed without a logged reverse
  recovery. A fixed-start comparison with measured clearance is still open.
  With six NF Light drivers on one server, two 12-second windows per setting
  averaged about 1.12 ms per tick off and 1.13 ms on, measured as server process
  CPU time. The driving workload varied between windows.
  Use `scripts/dev_vf_drive.sh [0|1] [map] [nf|be] ["x y z"]` for a short factory-first
  comparison with a regular purchase and 25 seconds of driving after the first route.
  All four Crossroads factory runs completed with no logged recoveries.
  Across 13 route samples per run, median speed with the cap off/on was
  783/642 HU/s for the NF Light and 784/567 HU/s for the BE AFV.
  In a separate match, BE AFVs were much slower and logged more recoveries
  during the two enabled windows. Combat and changing routes limit the
  comparison. The setting defaults to 0 pending a fixed-start comparison.

- Trial local maneuver selection for NF Light and BE AFV on regular routes
  with `rcbot_empires_vehicle_maneuvers 1` (default 0). The driver scores
  forward and reverse arcs, sweeps three body sections for obstacles and
  checks ground support. It caps speed using the available stopping distance
  and replans stalled approaches without blocking a navmesh connection.
  Early enabled runs stopped on the vehicle's own turret and on map/world
  geometry because every sampled arc was rejected. The trace now uses the
  vehicle collision filter, and the regular steering resumes when no sampled
  maneuver is valid. Both updated runs completed without recoveries or give-up,
  but median sampled speed fell from 774 to 534 HU/s for the NF Light and from
  772 to 478 HU/s for the BE AFV. Route progress measured between 2-second
  samples also fell. Starts and routes differed, so this is not a controlled
  A/B comparison. No driving gain is established, and the default remains off.
  The next revision checks the regular steering arc first and keeps the route
  controller's steering and throttle when it is clear. Alternative arcs are
  scored for blocked approaches and recovery. In enabled runs `20261119-122700`
  (NF) and `-122929` (BE), the driver still retried after stalls. Review found
  that the special recovery path also intercepted stalls when no maneuver had
  been applied. It now uses the existing reverse recovery in that case and
  suspends maneuver control until the reverse window ends.
  The confirmation runs `20261119-123633`/`-123746` (NF) and
  `-123858`/`-124012` (BE) completed without retries, give-up or falls.
  Median speed off/on was 794/498 HU/s for the NF Light and 779/689 HU/s for
  the BE AFV. The summed two-second sample segments were 15621/11975 HU and
  16017/14199 HU. Each run had 13 samples. The routes ended at different
  positions, so the comparison does not establish a driving gain. `dev_check`
  passed 5/5. The default remains 0 pending a fixed-start comparison.
  Verify progress from a fixed approach, turning response on different
  surfaces and server CPU cost before enabling it by default.
  The next revision used the turn-test samples, which show yaw rates of about
  85 deg/s at 680 HU/s (NF Light) and 67 deg/s at 725 HU/s (BE AFV), so the
  planner assumed radii about three times too large. It now uses a
  per-chassis lateral acceleration (800/680 HU/s², about 80 % of measured)
  with a 0.3-second steering lag. The curve speed cap uses the same values.
  Each step now sweeps one world-axis box sized to the exact body width at
  any heading, instead of three slice boxes that widened the body by up to
  40 units on diagonals. Arcs that leave the route line are penalized. A
  shared per-tick budget limits evaluations, and `vehicle maneuver-perf`
  reports the cost. `scripts/dev_vehicle_obstacle.sh` provides the fixed
  obstacle comparison.
  First obstacle round: the planner never saw the prop because the shared
  `StandardFilterRules` (`navmesh/util/UtilTrace.cpp`) rejects every entity
  when the trace mask contains `CONTENTS_MONSTER`, as `MASK_SOLID` does.
  Centred NF Light runs gave up in both modes. Planner cost was 11–41 µs per
  evaluation. The planner now has its own entity filter and 24 units of body
  clearance, and treats walkable-slope hits (normal z ≥ 0.7) as ground.
  `vehicle maneuver-block` logs what blocks the regular arc. The shared filter
  issue does not affect infantry navmesh following, which uses its own trace
  filters. It does affect the Local Explorer fallback, which Empires rarely
  reaches, and navmesh generation. It stays unchanged there to avoid baking
  props and brush entities into generated meshes.
  Later rounds: the planner now brakes when no arc is usable, penalizes
  blocked arcs, follows the route to its next corner, ignores kerbs up to
  48 units, treats `emp_resource_point` and entities it overlaps while moving
  as passable, and closes every link through a built engineer barricade
  for 60 seconds. With selection on, every obstacle variant was passed, offset
  ones in about 2 seconds without stopping, and NF factory drives matched the
  speed with selection off. Other maps and full matches remain to be tested; the default stays 0.
  A committed detour now picks one side of an entity on the route (smaller
  clear offset) and holds it, at a capped speed of about 520 HU/s. In the
  latest round, all four obstacle variants were passed in 1.6–1.9 seconds
  without stopping (9–20 seconds with selection off, two give-ups).
  Final check (10-bot matches at 1x, `dev_check` 5/5): on `emp_crossroads` the
  BE AFV median fell from 244 to 153 HU/s with selection on, stall recoveries
  dropped from 11 to 4, give-ups rose from 2 to 3, and planner cost peaked at
  379 µs. One detour around a map brush timed out and one NF Light gave up at
  the factory exit's vehicle physbox. On `emp_palmbay`, both BE obstacle runs
  passed, but the enabled BE factory drive missed its exit. NF factory
  placement failed (`NO_SPOT`) and the matches bought no vehicles. The default
  stays 0. Open: factory exit with selection on, the vehicle physbox at the
  exit, factory placement and vehicle purchases on `emp_palmbay`.
  Focused driving checks for the narrower selection passed on Crossroads and
  Palmbay. Crossroads VF medians with selection off/on were 768/728 HU/s for
  NF Light and 746/725 HU/s for the BE AFV (13 samples each). The Palmbay BE
  run with selection on reached the factory exit and averaged 561 HU/s; the
  off run timed out at the exit. Fixed-obstacle checks passed in 1.86 s for NF
  on Crossroads after the retry-release fix (the confirmation did not need a
  retry), 1.69 s for BE on Crossroads, and 2.05 s for BE on Palmbay. The
  confirmation runs had no stops. `dev_check` passed 5/5 with no crashes. A Sol 6.2 review
  identified a recovery risk that appeared in the 10-bot match. All three NF
  Light exits from the same Crossroads factory timed out, one with selection
  off and two with selection on. The straight exit runs before maneuver selection.
  The exit's ground and world traces reported clear while the vehicle stood still
  at full throttle. The two enabled drivers then gave up at the factory or its
  physbox. One committed a new detour at 71 HU during recovery, released it on
  the next retry, and later got stuck on foot at its abandoned tank nine times.
  The fixed Crossroads comparison reproduced the stall with the radar alone.
  At yaw 0°, the NF tank timed out in 20.6 s with 1812 HU remaining, and the
  sweep hit the radar's vehicle collision proxy. With the updated heading
  selector, the same site with the radar present used 90° and cleared in 1.8 s
  with 15 HU remaining. The BE control used −96° and cleared in 2.6 s with
  38 HU remaining. Both drove their routes and `dev_check` passed 5/5.
  An occupied bay (3.17) is now cleared by adopting the empty vehicle (see
  the stall-escalate item); recovering wrecks abandoned twice is still open. The default is 0.

- [ ] **Palmbay factory placement (5.8c):** `FindNearFactorySite` (100-unit ground grid,
  radius 3600, reachable + exit lane) now reserves a free base factory spot before the
  first building, and other buildings keep 1500 HU off it (Palmbay BE `(-7444 -9281)`,
  `20261120-235714`: BE factory built first in base, 6 tanks in 8 min, 0 give-ups, 7
  `navmesh-stuck`). As fallback (`near clear=0`, Palmbay NF), `FindRemoteFactorySite`
  scans 11500 HU radius / 2400 HU depth with cluster fallback ≥ 1 and navmesh-snapped CV
  goal (`20261120-225803`: both teams built VF + forward barracks, 7 heavy tanks, 0
  `walk-timeout`). Open: spawning at forward barracks (5.24) and sporadic NF commander
  CV entry stalls. A map-built factory with an unexpected team number is found by class
  name (5.22, confirmed on a test map with built-in factories).

- [x] **Crossroads navigation around large props (3.4g):** a stall at prop 185
  closed 398 edges for 60 s, and `prop_dynamic` 180 closed 2244 links twice in a
  10-bot match. Box blocking is now limited to plausible entity sizes (doors up to
  600 HU, `prop_dynamic` up to 256, others up to 450), skipped when the bot stands
  inside the box (only the one edge is blocked), and an escape route out of the
  block is kept. In `20261120-122757` the prop logged `links=0 box_skip=1` and
  there were no navmesh plan failures.

When the following cases recur, compare the relevant trace and route.

- Bot stuck inside barracks after leaving the CV (one cause fixed above; others possible).
- On Palmbay, ten hull traces hit the same NF barracks before the first
  commander timed out on foot. A replacement entered the same command vehicle.
- MG turret placement sometimes fails on Rainbowroad, Crossroads and Palmbay.
  In the latter two matches a retry from a different position built the turret
  to full health. Capture the rejection at placement.
- Three BE respawn attempts reported a timeout. All three bots later resumed
  tasks, consistent with the existing late-respawn recovery. Revisit if a bot
  remains idle after its next spawn opportunity.
- Vehicle bail-out before a fall: rare false triggers; the Bill Nye jeep still falls off alone.
- Palmbay: vehicles fell off the NF plateau cliffs after factory exits and back-turns. Vehicles that roll toward a drop while braking or backing up pull the handbrake (`rcbot_empires_vehicle_edge_handbrake`; east cliff: 2 falls in 7 factory exits without it, 0 in 4 with it), and heading/rear checks no longer count steep ground below the vehicle as safe (`rcbot_empires_vehicle_steep_ground`; 10-bot 1x matches: 0 falls and 0 cliff bail-outs in 2 matches with it, 2 falls and 4 cliff bail-outs in 3 without it, one fall and one bail-out of them on the BE side). Vehicle routes still only add cost for areas too narrow for the vehicle.
- Repair-pad entry blocked when the CV stands in it.
- A bot hangs at a map wall on `emp_rainbowroad` (-7461 -911); a parked vehicle is not
  blocked for infantry routes; an abandoned vehicle blocks the NF base for minutes.
- Navmesh islands (3.4d): refinery turret jobs check the route endpoint before claiming a stand. Rainbowroad run `122756` recorded five path failures for the same stand; follow-up `150857` recorded none. Door-button reachability and front-side line-of-sight stand selection are verified on `as_escort` (`20261124-181431`). Revive claims check the route endpoint against their interaction range and vehicles require a full route for parking beside the CV (awaiting gameplay verification). `GetNearestAreaId` supplies telemetry keys and helps select an edge on an existing route.

## 4. Missing features

- Remaining match-feel items (8.3, 8.5-8.6): wait briefly while a human heals a bot or tries to board an APC; recognisable personalities per bot name (base builder, saboteur, tank hunter) as weights on existing decisions; rare, precise call-outs and visible answers to player commands (8.1-8.4 core mechanics are implemented and tracked above).

- Commander research pause/resume (measured): the research tick used to sit behind the "wait for
  unfinished buildings" and "check last emp_build" early returns, so it ran only once in a while
  (one start, then never again for minutes). It now runs before them. With the pool emptied during
  Structural Engineering the bot saw the pause (remaining time frozen), sent
  `emp_comm_research_resume` once money returned, finished item 60 and started 61.
  With the research multiplier at 1, an existing Crossroads match built both factories
  and each team bought three vehicles. Observe a destroyed radar and new research
  choices during later economy work.
- Commander research & vehicle tiers (5.1, 5.2): post-VF research path (`NextResearch()`,
  unit-tested: MG/ML turret L2 → Mechanical Engineering (27) → APC spawn (39) →
  Upgraded/Medium/Composite/Gas Turbine → L3/Heavy) and radar-loss reset are implemented.
  Post-VF items start once a factory is placed or the pool covers the factory and the whole item
  (Palmbay `20261125-161515`: idle research between the VF research and the finished factory
  271/150 s → 0/0 s).
  Live-verified without cheat research (`20261120-233436`, `emp_sv_research_complete 0`:
  `60 → 61 → 62 → 64 → 27 → 39 → 28` all started and completed cleanly). Dynamic vehicle
  part selection by research and budget (`bot_empires_vehicle_loadout.h`, unit-tested, live
  check `20261120-193737`: NF/BE Heavy Tanks with Composite Armor, Gas Turbine and Medium
  Chain Gun) is wired into purchase and pad refit. Open: confirm in a full normal-speed
  match.
- Commander CV survival & base defense (5.23): the commander pulls the CV back when an
  alive enemy vehicle closes within 2200 HU or under heavy fire, preferring a finished own
  repair station or open navmesh away from the threat (live test `20261121-002633`: NF CV
  retreated 1800 HU sideways from a BE heavy tank at `threat_dist=1610`). Built: a general
  forward barracks beside an on-foot teammate far from every own barracks (`20261121-114259`)
  and up to two MG and two ML base turrets after the repair pad (`20261121-121836`). The repair pad
  follows the placed factory, plus a forward pad near a finished forward barracks or factory
  (Crossroads `20261125-171804`: pad 188/167 s after the factory instead of 394/346 s). Open: walls.
- Infantry combat, classes & barracks spawn (3.25, 5.25, 5.24): weapon ranges in
  `bot_weapons.cpp` are tuned to infantry roles, `changeskill` and class loadout variants
  (including rifleman stickies and scout sniper/shotgun) are active for all four classes,
  and spawn selection breaks ties among non-flag spawns by 2D distance to the front/VF.
  Navmesh cover is implemented. Skirmish movement (`bot_empires_skirmish.cpp`): infantry side-steps
  away from the enemy's line of fire within an effective weapon band (max. 900 HU, advances when farther),
  backs off when too close, reloading, below 35 % HP or outnumbered, ducks into cover out of sight,
  free bots within 2000 HU join a teammate's fight (max. 2 helpers) and a throttled spot callout is sent
  (cvars `rcbot_empires_skirmish`, `_fight_odds`, `_fight_cover`, `_join_fight`, `_callouts`, all default 1).
  Two paired 10-bot Crossroads matches at 1x (all on vs. all off, `133220`/`133250`, `134952`/`135032`):
  no new stalls, no crashes, kills 28 vs. 24. Class roles (`_scout_flank`, `_scout_binoculars`,
  `_grenadier_rpg`, `_engineer_rear`) and a calm idle look (`_calm_look`) are built: scouts flank a teammate's
  enemy and spot far enemies with the binoculars (`m_VisibilityState` 0 -> 3 in a short test), grenadiers keep an
  RPG stand-off of 550-1300 HU to vehicles and at least 400 HU to soldiers, engineers stay behind the front
  teammate. Match pair on/off (`165502`/`165522`): kills 17/19, no crashes; only 9 infantry fights, so the roles
  rarely triggered. Grenadiers now fire the RPG at an enemy vehicle in sight within 300-2600 HU before any commander
  order (`_grenadier_rpg_vehicle_priority`); before, an order walked them into an APC without a shot. Forced 5 vs 5
  APC rush at 1x: 0 RPG shots at vehicles before, 14 and 32 shots with 13 and 30 hits after; 10-bot Crossroads
  match: 7 shots, 7 hits. The calm look is verified (level turns at most 30 degrees). Open:
  grenades against groups or cover (no frag grenade in the loadouts), effect with human players. Recovery of the previous objective,
  class spacing, Scout hide and Grenadier road mines remain open.
- Shared team economy: commander and bots should share one view of team resources, income
  and planned spending so money is used for a natural game flow. Static findings: vehicle
  purchases pay from the buyer's own wages first and only the remainder from the team pool,
  with no game-side reservation; wages come only from rank points (kill 5, vehicle kill 10,
  revive 5, repair 3 per 100 HP, squad bonus about +2 per 3 squad events), not over time;
  research costs cost-per-second × time. Plan: log wages/resources/cost per purchase, add a
  per-team state with a reserve for the commander's next build and remaining research, then
  let bots buy from the team pool only above that reserve, preferring the buyer with the most
  wages. Measure time to factory/first vehicle, saving stalls, research pauses and idle money
  with production values.
  Built: the commander publishes a reserve (next building, plus 240 while the
  factory research is missing) and keeps it while waiting for engineers; vehicle purchases that
  the buyer's wages do not cover only happen if the pool keeps that reserve
  (`vehicle skip reason=team-reserve`). A pad refit with the same loadout is free (the game
  charges only the difference to the vehicle's total cost; measured: pool unchanged, armor
  refilled), so it needs no reserve check. Wages are read from the player and
  the price is learned from the pool/wage difference (the game's `vehicle_purchase` event does not
  reach the plugin's hook). Measured: price 192–245 for a light tank, wages are spent first
  (15 → 0, pool −207); on crossroads early game the pool stays at ~3900–4900, so the reserve never
  blocked there; with the pool forced to 100 the bot waited and bought after money arrived.
  Buyer with the most wages first (built): a bot whose wages do not cover the price waits up to
  30 s (`vehicle skip reason=richer-buyer`) while a free teammate with at least 10 more wages that
  reached the purchase decision itself buys; measured in short buy runs (rich bot buys from wages
  120 → 0; a richer bot stuck in a commander stage no longer blocks the purchase).
  In a 25-minute match with both pools reduced at the start, 17 vehicles were driven
  and four research items started without pauses. The reserve blocked no purchases.
  Compare resource use with later research and more expensive vehicles.
  Wages on request (built): when a human writes something containing "wage" in chat, every bot of
  his team hands over its wages, through the server's give plugin if `sm_give` exists (`!give
  #<userid>`), otherwise directly. Detected through the game event `player_say` (`say` is a
  game-DLL command and never reaches the plugin's client-command hook). Tested with
  `rcbotd empires_test_wages <userid> <wages>` (a bot really says "wages"); the `!give` path and
  the human's HUD are untested.
- Engineer heal (built, seen in a match): an engineer out of combat heals a visible hurt teammate
  within 700 units with the kit; the hurt bot gives up its route and waits up to 8 s
  (`scripts/dev_heal.sh`). Pitfall: the navmesh follower rewrites the move target every server frame,
  so `stopMoving()` alone never holds a bot with an active route - release the route first.
- Engineer seismic grenades (done, 5.31.2): lobbed at enemy buildings, turrets, cameras/radars, walls and built destructible map models (`emp_eng_map_model`, skipping `GrenadierOnly`), standing up to 1550 HU and running (`run=1`) up to 2250 HU (`scripts/dev_seismic.sh`); verified against barracks (standing and 1989 HU running), cameras (1861 HU) and enemy refineries in 10-bot matches.
- Refinery fortification (5.9, built; `bot_empires_deployables.cpp`, cvar `rcbot_empires_engineer_deployables`):
  per own refinery one engineer builds a three-part wall facing the enemy CV (kit item 6; the game chains
  wall points, so it is one line of four clicks; engineer walls are free), then a camera behind it (item 4)
  and, with a second detection slot from rank, a radar (item 5), and builds every piece up (`scripts/dev_deploy.sh`). 10-bot crossroads match `20261124-131109`: walls at 3 refineries,
  8/9 pieces full, 1 radar. Pitfalls: `checkStuck()` locks the view on LOOK_WAYPOINT while the move target is
  valid; a player in a piece's line makes `CompleteWalls` reject it. Open: cameras on flanks/ladders, full repair of front buildings after an attack, walls may narrow own
  vehicle lanes at refineries.
  Turret upgrade (5.6) is done: an engineer with the upgrade skill raises its own finished
  turrets 1 -> 2 -> 3 with `emp_eng_upgrade` (only up to the map's turret restriction) and rebuilds them
  (`DEV_TURRET_UPGRADE=1 scripts/dev_turret.sh`); natural rank gain (`0 -> 30+`) and level `1 -> 2 -> 3` upgrades
  are confirmed in three full 21-/22-bot Crossroads matches (`20261124-202404`, `20261126-194313`, `20261126-203307`).
- Team: defend own refineries, react to base attacks, squad roles; squad passengers in
  vehicles (gunner seats), jeep raids on refineries, a turret line at the refinery.
- Keep the vehicle factory's build spot clear (done for carcasses and live enemies, 5.8a): engineers dismantle destroyed vehicle carcasses on the VF spot and in base (`scripts/run_wreck_clear_tests.sh`, verified 23 s dismantle) and grenadiers move to clear live enemy vehicles (`bay-enemy-clear`); only twice-abandoned live stuck own vehicles (3.17) remain open.
- Base layout on `emp_rainbowroad`: a forward barracks in front of the refinery (seen from the
  spawn, towards the front), later at least two repair pads there, and more vehicle factories
  before the first ramp from the spawn as the match goes on. First inspect route geometry and
  available space; ramp detection is not yet part of the planner.
- Engineer walls (04.12.): bots crouch-jump fresh pieces (55-58 HU), also several behind or inside each other, and go round higher ones and whole chains (`scripts/dev_wallwalk.sh` 8/8); tanks replan and brake for a new wall on their route (`rcbot_empires_vehicle_wall_ahead`, `scripts/dev_vehicle_obstacle.sh … emp_eng_walls` 10/10). Open: one of eight `dev_deploy.sh` runs leaves a piece unfinished because its neighbour covers the build ray; a human test.
- Scout stun / rifleman sticky on vehicles (04.12., `rcbot_empires_infantry_vehicle_grenades`): works in `scripts/dev_vehicle_grenade.sh`; match effect open. Field engineers are now limited to 40 % of a team (`rcbot_empires_engineer_max_share`), so more bots carry them.
- Requests from players to a bot commander (04.12., built, `rcbot_empires_build_requests`): all eight building words, `targets`, `orders`, `research`, `rec` and the lines of the SquadControl Plus request menu work with a test player (`scripts/dev_request.sh`, `AV_TURRET=1 scripts/dev_anti_vehicle.sh`). Open: a human test with the real plugin; its "squad lead" line is ignored.
- Infantry against vehicles (04.12., `bot_empires_anti_vehicle.cpp`): cover, engineer wall and ML turret work in `scripts/dev_anti_vehicle.sh`. In one 20-bot match only 2 of 8 walls got placed (engineer hit, revive, slope); he now starts only unhurt. Match effect open, so is a repeat of the mortar comparison.
- Human joins a bot-led squad (04.12., to verify): the human should become squad leader automatically. A handoff exists (`squad-lead-handoff reason=human`, needs `rcbot_bots_form_squads 1`) but is not confirmed with a real player; check that a pending handoff cannot block later ones.
- `as_escort` NF bots standing around (04.12.): fixed for bots without a reachable attack goal (`rcbot_empires_defend_fallback`). Open: the vehicle snapshot took living tanks for wrecks, so tank escorts and wreck clearing need a look in a vehicle match.
- Stuck vehicles (04.12., `rcbot_empires_vehicle_push_free`): one 20-bot match each, give-ups 7 -> 2, route stalls 36 -> 11, reverses unchanged (62 / 64). Needs a repeat and a human test. A commander turret can still stand in front of a repair pad entrance.
- Player feedback (04.12., implemented 05.12. — see items 15–16 above; live human playtest open): human tank repair (`engSelect 0` + non-ping-pong side rotation), engineer kit holstering (`rcbot_empires_engineer_holster_kit 1`), 18 % unseen hurt-cover reaction, distributed multi-forward-barracks spawning, horn boarding (`rcbot_empires_horn_boarding 1`), and squad-chat `revive` (`rcbot_empires_chat_revive 1`).
- Suggestions from a tester (04.12., implemented 04.12. — see README settings): `rcbot_empires_lmg 0`, `rcbot_empires_grenadier_mortar 1`, `rcbot_empires_ref_standoff 500`, `rcbot_empires_infantry_avoid_vehicles 1`, `rcbot_empires_engineer_vehicle_walls 1`, and `rcbot_empires_engineer_vehicle_turrets 1`.
- Infantry stuck at the NF commander vehicle (fixed 04.12.): after its first drive the bounds of the vehicle start 64 HU above the ground, and the detour planner compared only the height of the feet. `scripts/dev_cvwalk.sh`: NF 12/12 and BE 4/4 bots go round without a stall (before: all four stalled, one respawned). 20-bot Crossroads match: 1 stall at a commander vehicle instead of 27 in two of three earlier matches (the third had 1 as well). Open: bots the vehicle drives into.
- Tanks waiting fully repaired on the pad (fixed 04.–05.12.): ammo trips keep composite armor, armor max tracks active plates, and `v.lastDamageAt` now tracks the 10 s post-damage repair-pad cooldown (`CEmpTank::DoRepairs` `0x69a760`).
- Detours round forward barracks (fixed 07.12., AP 3): terrain-following `PlanDetourFast` with `entryHint` fallback and `target.z + 12` eliminated `planned=0` failures (`20261207-135350`: 0 failed across 153 barracks detour plans).
- Infantry against vehicles (user 15.11.): only Grenadiers target vehicle crews now (rifles did nothing).
  Rifleman sticky grenades at vehicles never left the hand (the throw step read the wrong health field) - fixed.
  Scouts walk up to a visible enemy vehicle (<= 1200) with the sticky stun grenade and throw from 250; in short 1x
  runs a driving tank outran the scout. Outside throw range, Scouts now drop chases above 150 HU/s. Verify stun and sticky hits at 1x.
- Maps (closed 2026-11-24): `emp_crossroads` base gates/ramps (`20261124-180923`, `20261124-181243`) and `as_escort` pillar tunnel (`20261124-181431`).
- Vehicle weapons and fire groups (done, 3.10f): the bot reads turret weapon IDs, modes, groups, magazine and reserve every 0.25 s; hitscan MG targets infantry up to 1200 HU, cannon/missiles target vehicles and buildings. With `rcbot_empires_vehicle_missiles` (1, default), tanks carry the Standard Missile Launcher in fire group 1 and switch between group 1 (vehicles/buildings) and group 2 (infantry) via `emp_change_vehicweap`. Mixed loadouts (`why=mg-mixed`, test cvar `rcbot_empires_vehicle_debug_mixed 1`) retreat to a repair pad for refit (`scripts/dev_mixed.sh`).
- Taking empty vehicles (measured): an empty own vehicle is eligible within 1500 of the
  team's CV or a building after 30 s without a driver or movement. The passenger-handle
  reader recognizes the game's DataTable array. The empty timer starts on observation and restarts after movement over 100 units. In the factory bay, a human teammate within 250 units has priority even after 30 s. Other fake clients do not reserve the vehicle. A human handover and taking the vehicle
  again after leaving the passenger seat still need a player check.
- Vehicle ammunition: step 1 done for light tank/AFV (empty cannon/missiles -> own pad, the refit refills every
   weapon; `scripts/dev_ammo.sh`, test command `rcbotd empires_vehicle_setammo <magazine> <reserve>`).
   Step 2 done: a team ammo crate (engineer crate or the team's map ammo crate) nearer than the finished
   pad is used instead; the tank stops within 850 and waits until the crate gives nothing for 8 s
   (`scripts/dev_crate.sh`, test command `rcbotd empires_vehicle_crate <distance>`; measured: empty
   cannon and MG back to 40/0 and 60/4 after 21-22 s). Step 3 done: without a nearer crate and with
   the pad over 2500 away (or none) the tank calls "I need ammo" (`emp_menu_command 29`) and waits
   while an engineer holds the call; the engineer walks over and places a supply crate (`engSelect 7`,
   `scripts/dev_ammocall.sh`; measured: crate on the first try, tank full again after 22 s). Each vehicle has its own call (up to four per team); an engineer takes
   the nearest call no other engineer holds (measured with two empty tanks: one engineer each; `DEV_AMMO_TANKS=2`). A call holds only while its
   driver sits alive in the vehicle. Engineers often get stuck on the way (`walk-stuck`). Next:
   other chassis and reliable simultaneous calls.
- Two simultaneous vehicle ammo calls can still fail. In Crossroads run
  `20261119-182605`, one engineer got stuck on the way and the other failed to
  place a crate after four attempts. One tank refilled at the pad. With an
  earlier call (`20261119-183356`), an engineer again failed to place a crate
  and one driver gave up after four reverses. The single-crate and pad checks passed.
- Infantry ammunition: verify and complete ammo requests, engineer crate placement and
  resupply for every class; an engineer can now respond to a human infantry caller. Actual ammunition gain and autonomous requests from ordinary infantry bots remain open.
- Full pad refit (5.10) is covered by the `dev_check` pad test; bot-bought loadouts never trigger
  it in matches (0 of 25), where the pad only repairs with the same loadout.

## 5. Coverage

- All 22 multiplayer maps in the test inventory have a navmesh. On `emp_mvalley`, the 65,621-area mesh loads and a vehicle route scan rejects the clipped dam crossing. Verify vehicle behavior in matches and infantry routing after engineers finish the ramps. Training maps remain open.
- District changed maps after NF ticket depletion. Sudden death and the remaining Conquest and escort round-end cases still need verification.
- Long run done (22.11., `20261122-131813`): 18 bots, 32 minutes at 1x on Crossroads, then `changelevel emp_coast`, 0 crashes. Quota bots (`min_bots`/`max_bots`) that join after a map change now get a class and spawn.
- Bot joins (26.11.): automatic filling waits for a human on a team (`rcbot_wait_for_human_team`; the live trigger with a human is not yet verified). Each bot now costs one start ticket instead of two and joins its team once (10-bot match `20261126-135448`: 10 joins, 195/196 tickets with 5 bots per team, before 190).
- Infantry opening (`rcbot_empires_vehicle_vf_grace`, default 90 s): no vehicle purchase in the first 90 s after a team's first finished factory in a map, ended early when a living enemy vehicle is known. Short tests: the purchase came only after the wait, and a known enemy vehicle ended it after 14 s. Match effect with normal economy is open.
- Squad flanks (`rcbot_empires_squad_flanks`, default `1`): uses a canonical base-to-base axis so both NF and BE share the same geographic sides (A = North/Left, B = South/Right, C = Center), splitting into 2 lanes from 3 free infantry & >= 2 bot squads and 3 lanes (A/B/C) from 6 free infantry & >= 3 bot squads, appending resource/enemy-building flank goals on 1-flag maps (`emp_coast`). Verified in unit tests and a 14-bot Coast short run (`20261128-160603`, with `DEV_ADD_BOT_GAP=2` for clean squad formation); reacting to pressure on one flank and human-match feedback remain open.
- Generated maps: the NF command vehicle entry failure was fixed in the map export by
  raising the NF vehicle origin. With a 90-unit height, both commanders entered and
  the run recorded zero path errors (`tg_nfcv1_20261116`). Revisit bot-side entry
  recovery if a correctly exported map still reproduces the failure.

## 6. Cleanup

- Completed in AP 7 and Audit stages 1–6 (07.12.): test-server startup warnings (`6.7`), removal of `bot_navmesh_poc*` (`6.8`), portable SendProp/DataMap replacement (`6.9`), active `PathFollower::Avoid()` (`6.10`), [docs/FAQ.md](FAQ.md) (`6.6`), obsolete one-shot proof fixture retirement + helper deduplication, `RCBotLocalYielding` recorder decoupling, `CBotEmpires` thematic sub-struct encapsulation, and the additive geometric commander placement fallback for `CanPlaceNative() == Unavailable` (Windows / patched Linux).
- Open cleanup:
  - Split huge functions (`getTasks`, `tickCommanderEconomy`) only when touching them (`6.3`).
  - Optional Windows/update porting of the remaining minor Linux-only offsets (revive skill/ragdoll origin, EngiBot team-ledger deduction, engineer rank skills, direct wages write without `sm_give`).

## Questions for experienced Empires players

Answers help where logs and the binary cannot decide:
- A sensible research order after Structural Engineering and Vehicle Factory (turret
  levels, chassis, armour, engine)? How much money should a commander keep in reserve?
- Commander priorities when buildings are lost; good turret lines at refineries.

Navigation diagnosis: compare spatial navmesh coverage and connected components with the matching map when a suitable external viewer is available; verify vehicle clearance and dynamic obstacles with in-game traces.
