# Features

Sources: [README.md](../README.md) (feature tables), [docs/OPEN_WORK.md](../docs/OPEN_WORK.md), file headers in
`utils/RCBot2_meta/bot_empires*.cpp`. Snapshot 2026-11-23.

Status legend:
- **Verified**: seen working in a real run (run IDs such as `20261123-122645` name the test run the numbers come from).
- **Built**: implemented and passing a scenario or unit test, but no natural occurrence in a 10-bot match yet.
- **Validation**: implemented and on by default, measured in 10-bot matches, but not yet observed with human players.
- **Open**: not implemented or known unreliable.

Numbers like `3.25` are stable item IDs used in commits, logs and [docs/OPEN_WORK.md](../docs/OPEN_WORK.md) (see [Roadmap](Roadmap.md)). Switches are listed on [Cvars](Cvars.md).

## Navigation (all roles)

| Feature | Status | Notes |
|---|---|---|
| Waypoint-free navmesh routing | Verified | Generated `.nav` per map; routes detour around buildings built during the match (`ApplyBuildingDetours`); goals inside solid building walls end at the nearest free cell outside. |
| Stuck recovery | Verified | Detects stalls (also flush building contacts), backs off, replans. A 15 s cooldown (`kFailureCooldown`) blocks the same goal+segment; vehicles get a soft infantry-only edge penalty (3.16) instead of a 60 s full block. `rcbot_empires_nav_keep_last_exit` (1) keeps the last open exit of the bot's current area blocked for only 60 s instead of the whole map, and bots embedded inside a vehicle/CV hull walk out or respawn cleanly (`vehicle-embedded-escape/-respawn`). |
| Move orders | Verified | Finish within the game's 100-unit tolerance; stop at the nearest reachable point for off-mesh targets (3.18). |
| Water | Verified | Surface for air, avoid deep water, swim to ladders ending in water, climb boat decks on `emp_palmbay`, jump back into water (5.15). |
| Doors and gates | Verified | Blocks closed `func_door*`, `prop_door*`, `func_movelinear` gates, `func_clip_vphysics`, and solid lock/gate `func_brush` barriers (`emp_dmz` tunnel locks) for both infantry and vehicles, immediately clearing door blocks when gates open; distinguishes `+use`-operable doors (`SF_DOOR_PUSE`) from unlocked touch-opened doors (`SF_DOOR_PTOUCH`, e.g. `emp_boohouse_b1` rotating doors) without false `+use` retries or behind-box seals; local hull-sensor prop/tree avoidance (`rcbot_empires_nav_prop_avoid 1`, `72 HU` lookahead); reserves door buttons only when a front-side line-of-sight stand is reachable within 72 HU, releases claims on death, disambiguates duplicate names by position (`emp_mvalley`), and skips timed auto-closing buttons (Crossroads 15 s gates); live built-state detection for `emp_eng_map_model` walls and `emp_eng_map_brush` ramps (`as_escort` 3/3 `20261124-181431`, Crossroads built ramp `20261124-180923`, gate drive `20261124-181243`, `emp_boohouse_b1` `20261225-171011`). |
| Map coverage | Built | 21 of 22 multiplayer maps have a navmesh and ran without a crash (5.11); see [Maps](Maps.md). |

## Commander (bot commander in the CV)

| Feature | Status | Notes |
|---|---|---|
| Auto-command | Verified | Takes the CV when no human commands; moves its RTS commander camera smoothly over the base and active build/combat spots instead of hovering at `(0, 0, 0)`; yields the seat when a human enters/uses it (confirmed in 11v11 human test). Stays in the CV until Radar/research is placed and only leaves for a refinery turret when no free field engineer exists (1 attempt per sortie, immune to distant spotted-enemy hijacks). |
| Base building | Verified | Refineries, barracks, vehicle factory (VF), armory, repair pad via `emp_build`; keeps clearance from the own CV (180 HU), other buildings (96 HU; 300 HU for factories), and surrounding props/trees; the pad comes right after the VF is placed, and a second (forward) pad beside a finished barracks or VF well ahead of every own pad. A damaged finished building does not block new placements; resource points nearer the enemy CV rank lower. Commander leaves the CV as an engineer to help build (`rcbot_empires_commander_engineer`). Policy in `bot_empires_commander_economy.h`. |
| Engineer dispatch | Verified | Free engineers go to unfinished/damaged buildings; stalled engineers try another side, then release the job. |
| VF placement | Verified | Reserves a clear spot near the CV with the exit facing the enemy, or drives to a remote site; exit lane checked (`factory-yaw`). On `emp_palmbay` NF finds no near spot and builds remotely. |
| CV survival (5.23) | Verified | Pulls the CV back from enemy vehicles within 2200 HU or under heavy fire; also drives the CV over base intruders (`rcbot_empires_commander_boomtank`). |
| Research (5.1, 5.2) | Verified | Radar, Structural Engineering, Vehicle Factory first, then randomized or configured tech doctrines (`rcbot_empires_research_doctrine -1`: Bio+Chem, Electrical+Rail/Homing, or Physics+Plasma/Fission); bots equip custom tank weapons, armor, and engines with weapon-specific ballistics instead of stock loadouts only; resumes paused research and resets after radar loss. |
| Expansion and defense | Built | Forward barracks near remote factories/the front (own half only), up to two MG and two ML base turrets (expanding up to six refineries and four MG/ML turrets when team resources exceed 1500). |
| Driving the CV | Verified | Drives to distant sites, slows to about 250 u/s in the last 800 units; gives up after 25 s without progress (`stall-escalate`). Retreat goals need a vehicle route without a long detour (Crossroads NF retreat arrived, run `20261124-183222`). |
| Team-director orders (5.4, 5.8, 5.28) | Validation | Free infantry split about 50/30/20 push/hold/defense via *attack location* orders; never overrides human orders; role locks (40 s), alert logic, flag avoidance. Shared flag attack seen (Coast `20261122-124709`); feel with humans open. |
| Shared team economy (5.5a) | Built | Commander publishes a reserve; vehicle purchases keep it; richest-wages buyer goes first; bots hand over wages when a teammate types `wages`. |
| Commander target call (5.30) | Built | A seated commander can redirect one attacking grenadier to an APC a teammate sees. |
| Strategic adaptation (5.5) | Verified | The commander weighs map income against distance when choosing a refinery site. Escort choices also account for the engineer’s walk. A controlled Arid run (`20261124-112144`) selected the higher-yield site. In a ten-bot Palmbay match at normal speed (`20261124-112020`), NF chose between two sites and placed the refinery. Palmbay run `20261121-170243` showed recovery after a refinery loss. |

## Engineers

| Feature | Status | Notes |
|---|---|---|
| Build and repair | Verified | Buildings and damaged vehicle armor using true multi-plate maxima (`m_iArmorInchesMax * m_iMaxArmorHealth`, fixing blown-off `0` and CV/Heavy multi-plate sides) with `engSelect 0` deselection, non-ping-ponging side rotation, and human tank speed tolerance up to 220 HU/s; holsters the engineer kit back to an owned firearm while walking or on combat sight/damage (`rcbot_empires_engineer_holster_kit 1`); aborts risky deconstruction or indoor barracks repair under heavy fire; consistent friendly and enemy vehicle carcass recycling (including EngiBots and ordered recycles). Stand-spot and revive LOS traces ignore `emp_building_vehicle_physbox` and `emp_resource_point`. `rcbot_empires_engineer_quota` (-1 auto), `rcbot_empires_allowed_classes`, and `rcbot_empires_min_*` control class composition. |
| Skill distribution | Verified | Repair and revive skills split across the team's engineers (`updateEmpiresEngineerSkills`). |
| Revive | Built | Individual `emp_revive` (route must end within 120 HU of the body; 6 s replan/release; wounded bot waits up to 3 s). Timing changes await match verification (3.4d). A "vacancy" Mass Revive path exists behind `rcbot_empires_vacancy_revive`. |
| Heal teammates (5.31.1) | Verified | Out of combat, heals a visible hurt teammate (<85 %, within 700 HU) with the kit; hurt bot waits up to 8 s. `dev_heal.sh`: 42 to 100 HP in about 5 s; natural heals in match `20261123-020726`. |
| Seismic grenades (5.31.2, 5.7) | Verified | Throws at enemy buildings up to 1550 HU standing / 2250 HU running (turrets, camera/radar, large buildings, walls, built `emp_eng_map_model`), ignoring `emp_resource_point`/restriction/physbox volumes on the throw trace; aborts after 5 throws without damage. Verified on barracks (`250 → 150 HP`) and refineries (`150 → 50 HP`). |
| Refinery turrets (1.5a, 3.5, 5.8d) | Built | Repair-role engineer places an MG turret on the refinery front side; with two turret slots (rank) a second one on the side away from the enemy. Occasional silent placement failures (rainbowroad, Palmbay). |
| Turret upgrade (5.6) | Verified | Rank 30+ engineers raise own turrets 1 to 3 (`DEV_TURRET_UPGRADE=1 scripts/dev_turret.sh`); natural rank 0 → 30+ gain and level 1 → 2 → 3 upgrades confirmed in 21-/22-bot Crossroads matches (`20261124-202404`, `20261126-194313`, `20261126-203307`). |
| Ammo crates (3.10b, 3.10c) | Built | Answers a vehicle "I need ammo" call and a human infantry ammo call by placing a supply crate (`engSelect 7`). Two simultaneous calls unreliable; autonomous infantry requests open. |
| EngiBots (7.1) | Built | Buyable base-engineer bots for human commanders (`/buildengibot`); only tested with the bot commander. See below. |
| Infantry against vehicles | Built | Cover, an engineer wall, an ML turret; grenadiers use the mortar on soldiers and rockets on vehicles. Scripted test and one 20-bot match; see README cvars. |
| Building requests | Built | Team-chat words (`ref`, `rax`, …) make a bot commander place that building near the player; `targets`, `orders`, `research`, `rec` and the SquadControl Plus request menu work too. Only tested with bots. See README. |
| Refinery walls, radar, cameras (5.9, 5.31.4) | Built | Three-part wall on the refinery side facing the enemy CV (kit item 6, one chained line of four clicks), then a camera behind it (item 4) and, with a second detection slot from rank, a radar (item 5), each built up to full health; walls are free for engineers; one refinery per engineer (`bot_empires_deployables.cpp`, `scripts/dev_deploy.sh`). |
| ML turret (5.31.3) | Open | Not implemented. |

### EngiBots

`/buildengibot` or `!buildengibot` in chat (or console `buildengibot`). Cost `rcbot_empires_engibot_cost` (100), limit
`rcbot_empires_engibot_limit` (2 per team). By default (`rcbot_empires_engibot_free_tickets 1`), EngiBots consume 0 net
team tickets (refunding `+1` ticket immediately on finite-ticket respawns, while staying dead at `0` tickets so a lost
round still ends). Server owners can also set `rcbot_empires_engibot_start_count` (`0..limit`, default `0`) to spawn free
EngiBots once per round/map per team with a non-EngiBot player (or immediately for both teams when
`rcbot_wait_for_human_team 0`). They build/repair unfinished or damaged buildings and friendly vehicles within
`rcbot_empires_engibot_leash` (2500 HU) of the CV, idle about 900 HU from the CV, build an MG turret on an *attack location*
order, build/repair a guarded building, and never capture, roam, drive, command or chase. They are ignored by bot quota and
`min_bots`/`max_bots`. Chat is intercepted in `Hook_ClientCommand` before SourceMod chat triggers; HintText/SayText formats match
`server_srv.so`. See `bot_empires_engibot.h`, `bot_empires_engibot.cpp`, `reverse-engineering/notes/plugin-callbacks.md`.

## Infantry (Scout, Rifleman, Grenadier, Engineer)

| Feature | Status | Notes |
|---|---|---|
| Four classes, loadouts, personal skills (5.25) | Verified | `changeskill` for all classes; loadout variants in `kEmpiresNormalLoadouts` (`bot_empires.cpp`), incl. rifleman sticky, scout sniper/shotgun. Scout hide and sniper positions, grenadier anti-tank positions and road mines open. |
| Flag capture | Verified | `bot_empires_objective.cpp`; 90 HU arrival radius with a capture-hold progress watchdog (nudges closer after 5 s with no progress, ends stalled holds after +6 s), bounded retries, combat-aware resume, start-anchor recovery. |
| Combat target and range | Verified | Engages at weapon range (pistol about 1000 up to snipers 4500); weapon ranges in `bot_weapons.cpp`. `rcbot_empires_combat_v2` (default 3) ensures hidden targets no longer block closer visible enemies, caches corner look traces for 0.2 s, adds bell-shaped settling aim error, and aims guided RPGs steadily without lead. |
| Turret avoidance | Verified | Retreats out of enemy turret firing range (danger circle; very expensive instead of forbidden since the DMZ fix). |
| Smart spawning / tactical respawn (5.28) | Verified / Built | Spawns near threatened buildings on base alert (distant refinery alerts no longer pull unassigned engineers away from the front), at the VF for drivers, or distributed across friendly APCs and multiple forward barracks. Kill-spawn proven for VF buyers; a redeployed defender not yet observed. |
| Anti-structure (3.23) | Verified | Grenadier RPG and mortar (mortar kill of a turret seen), scout sabotage (`IN_USE`, built `m_bFullyBuilt` buildings only with a 30 s timeout cooldown); rifleman sticky grenades are kept for vehicles and the enemy CV. |
| Anti-vehicle (3.22) | Built | Grenadier tracks APC hull HP; scouts approach slow vehicles with stun grenades (at most 150 HU/s) and throw faster ones within 250 HU; throw triggers logged in matches, while grenade consumption, sticky hits, and stun effect still need confirmation at 1x. |
| Target knowledge (3.20) | Built | Tank hunting/defense, commander target calls and grenadier mortar vs. APCs require a sightline of the bot or a living teammate (up to 3500 HU). |
| Guard and attack orders from a human commander (5.3) | Built | Infantry follow guarded units, engineers build/repair guarded buildings, and Guard on an empty friendly combat tank makes a bot accept vocally (`Roger that!`), drive it, and preserve its custom loadout (`rcbot_empires_guard_drive_empty_tank 1`). Hybrid human vehicle handover (`rcbot_empires_vehicle_human_handover 1`) yields unarmed 2nd-seat tanks after 5 s or any non-CV vehicle via chat (`drive`/`get out`/`swap`). |
| Squads, chat commands & powers (5.26) | Built | Pure-bot squads share team-director roles/objectives, regroup to their bot squad leader (`rcbot_empires_bot_squad_cohesion 1`), trigger authentic class squad powers (`rcbot_empires_bot_squad_powers 1`, 4-pt human reserve), and push alongside friendly tanks; bot leaders (including dead leaders and with `rcbot_bots_form_squads 0`) hand squad lead to real humans automatically or via `!sl`; squad-chat-only `revive` (`say_squad revive` / `say_team ;revive` via SquadControl Plus) triggers Engineer Mass Revive (4/6/8/10 points, temporary Engineer promotion + restore if the dead human is SL, 20 s hold), and `ammo` + human `emp_kick_commander` kick-vote majorities work via chat/command hooks. |
| Close-quarters movement `rcbot_empires_skirmish` (3.25) | Validation | Keeps an effective distance for the weapon (at most 900 HU, beyond that it advances), side-steps away from the enemy aim (ignoring step-over ammo crates and teammates within 44 HU of start), backs off when too close/reloading/hurt, short crouched bursts from 500 HU. Short tests: 36 fights, 82 steps, 0 escalations; duel new:old 13:12. |
| Fight odds `rcbot_empires_fight_odds` | Validation | Compares visible enemies with nearby teammates: outnumbered gives ground, ahead presses in. |
| Fight cover `rcbot_empires_fight_cover` | Validation | Reloading, badly hurt or outnumbered bots step out of sight to a close safe spot and return; keeps shooting (replaces the old "hurt hide schedule" in `hurt()`). Pinned no-step skirmishes and engineers on long open build walks (`> 450 HU`) still take brief navmesh cover under heavy fire. |
| Join fight `rcbot_empires_join_fight` | Validation | Free infantry within 2000 HU walks to a teammate's fight (max 2 helpers per fight; a fight report stays valid for 15 s). |
| Callouts `rcbot_empires_callouts` | Validation | Bots spot enemies they start fighting (groups or within 800 HU; once per team per minute, per bot every 3 min). |
| Classes in combat (`_scout_flank`, `_scout_binoculars`, `_grenadier_rpg`, `_grenadier_rpg_vehicle_priority`, `_engineer_rear`) | Verified | Scout flanks a teammate's enemy and spots far enemies with the binoculars (game marks the target spotted, `m_VisibilityState` 3); Grenadier RPG stand-off against vehicles (550-1300 HU) and at least 400 HU from soldiers; a grenadier with rockets breaks off any task, commander orders included, for an RPG shot at an enemy vehicle in sight within 300-2600 HU (10-bot Crossroads match: 7 shots, 7 hits); Engineer stays behind the front teammate. |
| Calm idle look `rcbot_empires_calm_look` | Verified | Standing bots look toward the last enemy or around their facing instead of random points around their head. |

The five infantry switches default to 1. Two paired 15-minute 10-bot Crossroads matches (all on vs. all off, run in parallel) showed
no new stalls and no crashes; kills 28 vs. 24. Each switch can be set to 0 on a live server without a rebuild.

## Vehicles

| Feature | Status | Notes |
|---|---|---|
| Purchase | Verified | At built or map-placed VFs; respects native `m_bTeamRestrictFactory` restrictions and `rcbot_empires_max_chassis_tier`; buyer must stand under the VF roof; adopts empty blocking vehicles after 5 s (`bay-occupied`) and retries abandoned field vehicles once after 10 s; a human teammate within 250 HU keeps priority (3.8 awaits a human check). When a human driver honks (`emp_activate_vehichorn`), nearby bots on foot board free passenger seats (squad first, then team within `1400 HU`) and disembark at combat, hotspots, front stops, or low hull (`rcbot_empires_horn_boarding 1`). |
| Tech-scaled loadouts (5.2) | Verified | `bot_empires_vehicle_loadout.h`: chassis/weapons/armor/engine by research and budget; keeps one APC at the front when APC spawn is researched, and raises the concurrent driver limit by +1/+2 when team resources exceed 1500/2500 (keeping at least three teammates on foot). |
| Driving | Verified | Three-point turns, detours around buildings, physboxes and solid props for all vehicle classes (5.x audit 22.11.), avoids drop-offs and too-deep water. Arc-length Menger curve speed (`rcbot_empires_vehicle_curve_speed`, 1), two-stage curve braking (`rcbot_empires_vehicle_path_precision`, 1), and tight-passage context steering (`rcbot_empires_vehicle_context_steer`, 1) are enabled by default; local maneuver selection (`rcbot_empires_vehicle_maneuvers`) stays parked (default 0). |
| Retreat and repair (3.12) | Verified | Returns to the repair pad when damaged, keeping commander and engineer-placed turrets out of pad/factory drive lanes, respecting the game's 10 s post-damage repair-pad cooldown (`CEmpTank::DoRepairs`), and escalating `no-path` pad entries to another entrance or pad; without a pad parks near the CV (needs a full vehicle route). |
| Roadkills | Verified | Runs over enemy infantry. |
| Vehicle combat (3.21) | Verified | Turret aims in hull frame; cannon leads targets; hitscan MG up to 1200 vs. infantry; shells buildings from 550-1500 HU; strongest armor side toward threats; fire-line and LOS traces include `CONTENTS_GRATE` so fences/grates are not shot through blindly, with zero-damage structure stall escalation. |
| Target priority (3.24) | Built | Defend base (CV threat first) then hunt tanks, support front, push buildings, CV. CV-threat override over APCs awaits a match. |
| Rearming (3.10b, 3.10d) | Built | Pad refit, nearer ammo crate, or engineer call; Light/AFV measured, Medium/Heavy pending. Mixed loadout on pad refits (`vehicle retreat reason=loadout`). |
| Spawn APCs (5.14a) | Verified (Palmbay) | Flank parking with vehicle access; no APC parked in front of its own VF without a support spot. |
| Lawliet mode (5.14b) | Built | Desperation APC rush on the enemy CV (crew 2 Scouts + Rifleman + Engineer). Forced Crossroads runs destroy the CV; natural trigger seen once (boarding timeout, fixed). Open: boarding under the natural trigger, real grenade resupply, scout re-throw after APC respawn. |
| Bill Nye mode (3.6b) | Built | One scout jeep rams enemy vehicles off the road on `emp_rainbowroad`; occasionally falls off itself. |
| Squad passengers (3.11) | Open | Squad bots should ride as gunners instead of leaving at `not-driver-seat`. |

## Team director and squads

The team director (`bot_empires_team_director.*`, 5.4/5.8/5.28) rebuilds one picture per team every about 1.5 s: own CV and buildings,
capture points, enemies near own buildings, tickets. It names push/hold/defense goals, raises base alerts (an alert lasts 40 s after its
last trigger), splits free infantry (no engineers, EngiBots, drivers or bots with a human order) about 50/30/20 (with `rcbot_empires_squad_flanks` 1 splitting bot squads into 2 lanes A/B from 3 free infantry / 2 squads and 3 lanes A/B/C from 6 free infantry / 3 squads along the canonical base-to-base axis) and lets the seated
commander issue *attack location* orders (`bot_empires_commander_orders.cpp`). Without reachable flags push goals are the nearest enemy
refinery/forward barracks. Sector-hold `DEFEND` never targets an unheld flag (preventing `point-lost` loops). Bots stalled at a building forbid that mesh link for 60 s. Match numbers: Palmbay `171039` to `174745`
push/defense swaps 11 to 8, longest barracks stall about 4 min to 68 s.

## Analysis recorder

Passive opt-in telemetry (JSONL events and snapshots plus `summary.json`) used for stuck share, kills, captures, engagements.
Commands and output: see [Build and test](Build-and-Test.md#recorder-and-run-evaluation).
