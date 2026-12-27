<div align="center">

# RCBot2 for Empires

**Autonomous bots for the Source mod [Empires][empires]** — blending FPS combat and RTS base-building with zero hand-made waypoints.

[![Platform](https://img.shields.io/badge/platform-Linux%20x86%20%7C%20Windows%20x86-blue)](#quick-start)
[![Engine](https://img.shields.io/badge/engine-Source%20SDK%202013%20%2F%20Metamod%3ASource-informational)](#quick-start)
[![Status](https://img.shields.io/badge/status-Work%20in%20Progress-yellow)](#features)
[![License](https://img.shields.io/badge/license-AGPL--3.0-green)](LICENSE)

[Quick Start](#quick-start) · [Updating](docs/UPDATING.md) · [Features](#features) · [SourceMod Plugin](#sourcemod-admin-plugin--votebots) · [EngiBots](#engibots-for-human-commanders) · [Settings](#settings) · [FAQ](docs/FAQ.md) · [Known Issues](#known-issues) · [Build](#build) · [Development](#development)

</div>

---

Built on [RCBot2][rcbot2-fork] for Source SDK 2013 (x86) and tested primarily on Linux dedicated servers (with portable SendProp/DataMap support on Windows — see [docs/WINDOWS.md](docs/WINDOWS.md)), these bots play full matches from start to finish: a bot commander builds the base and coordinates the team, engineers construct and repair, infantry push and capture flags, and drivers buy, maneuver, and fight in vehicles — all navigating via generated navmeshes.

Front support (pending match verification): spawn APCs look for dry flank parking with vehicle access and a short infantry route to a contested flag. Engineers can answer a human infantry ammo call. Under fire, infantry can take nearby navmesh cover and resume their objective. A seated bot commander can redirect one attacking grenadier to an enemy APC seen by a teammate.

> [!WARNING]
> **Work in progress.** The bots play complete matches, but still make mistakes. Check the [feature breakdown](#detailed-status-by-role), [FAQ](docs/FAQ.md), [known issues](#known-issues), and [open-work list](docs/OPEN_WORK.md) for current limits. The [project wiki](wiki/README.md) gives a page-by-page overview (features, cvars, commands, code map, build and test).

---

## Features

| Role | Highlights |
|---|---|
| **Navigation** | Waypoint-free navmesh routing that dynamically detours around match-built structures and recovers from stalls. |
| **Commander** | Takes the CV when vacant, builds the base & vehicle factory, assigns engineers, researches tech, and directs infantry squads. |
| **Engineers** | Build and repair structures & damaged vehicle armor, revive teammates, deploy refinery turrets, wall refineries off and put a radar/camera behind the wall, or serve as buyable **EngiBots**. |
| **Infantry** | All four classes with loadouts & skills; capture flags, pick tactical spawns, counter turrets, and attack buildings or vehicles. |
| **Vehicles** | Purchase upgraded chassis/weapons/armor as tech unlocks, drive with three-point turns, retreat to repair/rearm, and field mobile APC spawns. |

### Detailed Status by Role

> **Legend:** `✅` works in matches · `🟡` partial / not yet reliable · `⬜` planned

<details>
<summary><strong>🧭 Movement & Navigation</strong> — <code>6 ✅</code></summary>

<br>

| Status | Feature | Notes |
|:---:|---|---|
| ✅ | **Waypoint-free navigation** | Generated navmesh with binary-heap A\* (with slight 1.35× weighted guidance on huge >25k-area valley meshes), directed one-way ledge & static vehicle SCC reachability, topological pass-escalation short-circuiting, per-area `func_vehicleclip` proximity filtering, epoch-coupled unreachable / strict-bypass / partial-frontier caches, flat per-area vehicle caches with composite `AreasUnderBuildings` epoch caching (12-slot LRU across vehicle widths, zero per-call hash-set allocations, single-pass snapshot gate collection), deterministic per-bot infantry corridor & wide-portal lateral march spread (breaking up single-file lines on open roads while recentering 1-cell `< 40 HU` doorway strips between physical `31–68 HU` brush jambs with perpendicular doorway exit insets), and terrain-following dynamic detours around match-built structures (ending at the nearest walkable spot outside solid walls when a goal lies inside a structure) |
| ✅ | **Stuck recovery** | Detects stalls (including flush building contacts), backs off, and tries another route; avoids blocked links near buildings for 60 s and applies a soft 15 s infantry-only edge penalty for vehicles without blocking vehicle routing |
| ✅ | **Move orders** | Finishes within the game's 100-unit tolerance; stops at the nearest reachable point on the same level for off-mesh targets |
| ✅ | **Doors and gates** | Blocks closed `func_door*`, `prop_door*`, `func_movelinear` gates, `func_clip_vphysics` barriers (e.g. `emp_dmz_b1` `tunnel_vphysics_clip`), and thin placed `emp_eng_walls` (`> 18 HU`) across both infantry links and vehicle portal-crossing edges (including large `1000+ HU` navmesh areas) while rejecting partial dead-end routes into closed doors/walls; distinguishes `+use`-operable doors (`prop_door*`, `SF_DOOR_PUSE` without `SF_DOOR_IGNORE_USE`) from unlocked touch-opened doors (`SF_DOOR_PTOUCH`, e.g. `emp_boohouse_b1` `func_door_rotating` exits) and furniture `prop_physics*` props so bots walk cleanly through touch doors without false `+use` retries or 60 s behind-box base seals; suppresses team-gated flags (e.g. `emp_dmz_b1` player-capacity gates) with escalating `no-path` backoff and 2-vehicle confirmation, and immediately clears uncovered doorway blocks + bumps `BlockGeneration()` and `VehicleNavWorldEpoch()` as soon as a gate slides open or a lock brush/clip is removed so infantry and vehicles promptly switch through open doors; reserves door buttons only when a front-side line-of-sight stand is reachable within 72 HU, releases claims on death, disambiguates duplicate button names by position (`emp_mvalley`), and skips timed auto-closing buttons (e.g. Crossroads 15 s gates); verified all three `as_escort` doors (including the `func_movelinear` pillar tunnel). Live built-state detection for `emp_eng_map_model` walls and `emp_eng_map_brush` ramps/stairs (Crossroads built ramps detoured for vehicles and infantry, `emp_slaughtered` tower stairs accepted once built, unbuilt holograms ignored by obstacle and capture-ground traces, vehicle waypoint sightline check at gate center pillars) |
| ✅ | **Navmesh coverage** | All 22 multiplayer maps in the test inventory (plus custom infantry maps such as `emp_boohouse_b1`) have a generated navmesh. Walk-trigger `func_breakable` barriers (`health=0` broken by enabled `trigger_once`/`trigger_multiple` volumes, excluding button/secret breakables) are treated as passable during `p_nav_generate` (with 2-area `JumpConnector` climb stitching up to `JumpCrouchHeight`) and auto-bridged at map load on pre-existing `.nav` files; symmetric runtime crouch-jump rescue links (`40–64 HU`) reconnect both elevated pockets (such as the `emp_dmz_b1` north flag rock) and sunken courtyards/bases (such as the `emp_boohouse_b1` NF porch window, skipping 60 s box blocks on low `<= 66 HU` stepping props) and trigger full crouch-jumps on approach, while observed infantry stuck edges are only blocked after a budgeted local BFS detour proof (preventing self-entrapment in single-exit rooms/alleys) with an emergency Pass-2 A* fallback at high penalty if a proven detour closes later, synced to `CNavMesh::m_meshRevision` and `LevelInit()` (hard physical floor/ceiling blocks stay strictly forbidden). `emp_mvalley` loads its 65,621-area mesh; unbuilt `emp_eng_map_brush` bridges/ramps whose mesh areas lack solid ground underneath are blocked until built, and engineers autonomously build/repair objective map brushes (dam ramps, bridges, tower stairs/legs, map repair pads) and immediately unlock their navmesh links upon completion while leaving optional ground-supported base gate ramps (such as `emp_crossroads` gate ramps) untouched unless ordered. Maps without a `.nav` (such as training maps) load cleanly without crashing. District completed a map change after the NF ticket depletion test; sudden-death command loads cleanly (full round-end switch pending) |
| ✅ | **Water** | Surfaces for air and avoids deep water when a land route exists. Swims to ladders that end in water, climbs onto boat decks to capture (`emp_palmbay`), and jumps back into the water afterwards |

</details>

<details>
<summary><strong>🎖️ Commander</strong> — <code>11 ✅</code></summary>

<br>

| Status | Feature | Notes |
|:---:|---|---|
| ✅ | **Auto-command** | Takes the command vehicle when no human commands and moves its RTS commander camera smoothly over the base and active build/combat areas instead of hovering at `(0, 0, 0)` |
| ✅ | **Base building** | Places refineries, barracks, vehicle factory, armory, and repair pad (the pad right after the factory is placed), keeping clearance from the own CV (280 HU for turrets, 320 HU for buildings, plus a reserved ±650 × 170 HU CV drive-out corridor), other buildings (96 HU; 300 HU for factories), and surrounding props/trees; waits for a team field engineer before dropping distant refineries even while engineers are respawning; gets out as an engineer to help build. A damaged finished building no longer blocks new placements; resource points nearer the enemy CV rank lower |
| ✅ | **Engineer dispatch** | Sends engineers to unfinished or damaged buildings by priority tier (core: refinery, radar, vehicle factory, first barracks; front: forward barracks, repair pad, armory, damaged core; comfort: turrets, walls, cameras). A core or front order pulls an engineer off a lower-tier job and is retried every 20 s with a `stall-escalate` line. Nearby engineers measure support range from the building's collision box, so they can help at the edge of a large structure. Stalled engineers try another side, then release the job *(10-bot Crossroads match at 1×: longest unaccepted order 922 s → 32 s, longest core build without progress 385 s → 60 s)* |
| ✅ | **Vehicle factory placement** | Reserves a clear spot near the CV with the exit facing the enemy, or verifies a real vehicle route before driving to a remote plateau site (blacklisting unreachable sites instead of looping `no-path`) |
| ✅ | **CV survival** | Pulls back from nearby enemy vehicles or heavy fire |
| ✅ | **Research** | Radar, Structural Engineering, and Vehicle Factory first, then Mechanical Engineering, APC Spawn, Upgraded Chassis, and Medium Tank before level-2 turrets, followed by armor/engines, Heavy Tank, and level-3 turrets; resumes paused research and resets on radar loss |
| ✅ | **Expansion & defense** | Coupled per-lane opening buildout: secures home barracks (if missing), Refineries 1/2, and outer lane refineries first, then prioritizes at most one nearby forward barracks per refined active lane (`35–55%` advance axis, favoring proximity to that lane's refinery, with `1500 HU` enemy clearance, `forward-barracks-clearance` bypass checks `>= 380 HU`, and verified door exits via `bot_empires_building_exit.h`) **ahead of Radar** (saving `< 300 res` and holding briefly while a dispatched lane engineer walks to the spot, without deadlocking maps that have no lanes or open spot), then builds Radar, unlocked VF, Repair Pad, and first-vehicle rollout (`MATCH_FLOW` M2–M5 / R1–R5) before secondary builds. Also builds forward barracks beside remote factories, a forward repair pad, and up to two MG and two ML base turrets (expanding up to six refineries and four MG/ML turrets when team resources exceed 1500) |
| ✅ | **Human handover** | Yields the seat when a human enters or uses the CV *(confirmed in an 11v11 human test)* |
| ✅ | **Driving the CV** | Drives to distant build sites on cliff- and water-free plateau spots, slows to about 250 u/s in the last 800 units, holds edge handbrake when halted before a drop-off, and gives up after 25 s without progress to build from its current spot. A retreat from enemy vehicles only picks a spot the CV has a real vehicle route to (no long detour), so it no longer stalls against the Crossroads NF base edge *(build-site drives arrived in all checked runs since the slowdown; forced BE APC rush on Crossroads: NF CV retreated 1700 units and arrived in 6 s, where it stalled in 4 of 5 earlier retreats)* |
| ✅ | **Team-director orders** | Splits free infantry into push / hold / defense (~50 / 30 / 20) via *attack location* orders (holding sector orders for at least `12 s`, or `22 s` within `700 HU` of arrival, to prevent back-and-forth oscillation while still switching immediately on target loss or emergencies), mapping active pure-bot squads (keeping bot commanders out of bot squads) across spatially distinct map lanes (up to 4 real goals — resources, capture points, and enemy structures — with no synthetic empty-map rally or advance spots), persistent squad-to-lane hysteresis (`30 s`) with load-balanced 4th-squad placement, lateral goal separation (`>= 1600 HU`), nearest-first opening resource expansion per lane, own-lane flag holding once a lane clears, and smart objective-gated buildup (capped at `150 s`, `90 s` with one forward barracks, or disabled on maps without own-half objectives); autonomous `goal-roam` follows the team director's flank assignment immediately, scopes owned-flag passive defense (`<= 30%` share on single-flag maps) and lane-engineer roaming repair to the bot's own flank/locality, and resumes objectives briefly interrupted by `hurt-cover`/`revive`/`heal` (`20 s` memory); balances unassigned bots across the least-populated goals, keeps lane squads pushing their own lane unless an uncovered lane alert pulls them, and uses wider sector leashes for bot-director orders while keeping human/SL hold leashes tight (500 HU). Human orders take priority. A flag with assigned living attackers is avoided for 120 seconds after 180 seconds without a 128-unit advance or a new friendly entry into its capture zone. Losing a core building keeps the team stabilizing for 60 seconds even if the CV recovers sooner |
| ✅ | **Strategic adaptation** | Weighs refinery income against distance, accounts for the engineer’s walk when sending an escort, and replans construction when buildings are lost |

</details>

<details>
<summary><strong>🔧 Engineers</strong> — <code>6 ✅</code> · <code>4 🟡</code></summary>

<br>

| Status | Feature | Notes |
|:---:|---|---|
| ✅ | **Build and repair** | Constructs and repairs buildings and vehicles with the repair upgrade active from the first life (one engineer builds a vehicle factory in about 45 s instead of about 120 s) (targeting damaged armor sides with `engSelect 0` deselection, smart non-ping-ponging side rotation, and human tank speed tolerance up to 220 HU/s), proactively assists nearby unfinished friendly commander structures within `1000 HU` when free (capped at 3 builders on major structures / 2 on minor), keeps building at a shelter it already stands at instead of cancelling the job for a new one, holsters the engineer kit back to an owned firearm while walking or on combat sight/damage (`rcbot_empires_engineer_holster_kit 1`), aborts risky enemy-structure deconstruction or indoor barracks repair under heavy fire, and deconstructs destroyed vehicle carcasses blocking the vehicle factory bay or sitting in base to recover resources (while grenadiers move to clear live enemy vehicles parked in a friendly factory bay) |
| ✅ | **Revive** | Beyond immediate revive range, engineers require a route ending within 120 units of the body before claiming it. After six game seconds without progress they replan, then release the target after another six stalled seconds. Once in kit reach, revivers hold the engineer kit under `EmpiresActionOwner` and wait until weapon deploy/primary-attack readiness (`m_flNextPrimaryAttack`/`m_flNextAttack`) clears before firing `emp_revive`. Squad-revive and squad-leader checks still read fallen play-team members during transient dead/observer wait, never take squad leadership away from another or active human squad leader, strip leading Empires map-sector chat prefixes such as `(A4)` with same-tick forward debouncing, and bind commander kick-vote following to explicit commander seat epochs. Downed bots wait up to three game seconds for a nearby engineer who can search before that window closes (unless respawning for a class switch, which revivers also skip so the bot receives its new class kit). An active revive can delay normal respawn until ten game seconds after death. A short test confirmed the respawn hold followed by a successful revive |
| ✅ | **Skill distribution** | Repair and revive skills are split across the team's field engineers by live active slot-1 perks (a newly joining engineer activates Revive immediately in its first life instead of flipping an already-active Repair engineer mid-life) |
| ✅ | **Ammo resupply & human ammo calls** | Engineers answer human `emp_menu_command 29`/`14` and chat ammo calls by routing the nearest free friendly engineer on foot within `3600 HU` (with closer-engineer handoff, live-approach expiry refresh, and kit-selection `EmpiresActionOwner` protection), and proactively drop supply crates while passing nearby low-ammo teammates on foot (`<= 550 HU`, e.g. low primary reserve or low Grenadier RPG/mortar rockets) when out of combat/cover, outside existing friendly crates or built Armories (`<= 380 HU`), and guarded by a central per-team receiver/spot claim & cooldown registry preventing duplicate drops |
| ✅ | **Heal teammates** | Engineers out of combat heal a visible hurt teammate within 700 units with the kit (clears the deployable selection, keeps a revive charge with the Revive skill); a hurt bot waits up to 8 seconds for the engineer unless busy with commander duty, Lawliet, revive, building, or ammo crates. Seen in 10-bot matches (25 → 100 HP in 6 s; 37 → 100 HP in 3.5 s) |
| 🟡 | **Defend barracks from inside** | An engineer already inside damaged friendly barracks repairs them from inside and stays for one second after full health (aborting immediately to fight when a visible enemy enters the barracks or closes within `650 HU`). A hit during that second restarts the repair. Active repairs can aim steeply at close surfaces, including the floor below an indoor spawn |
| ✅ | **Turret upgrades** | Rank 30+ engineers upgrade their own turrets up to the map limit. Natural rank gain (`0 → 30+`) followed by level `1 → 2 → 3` upgrades was observed in three full 21-/22-bot Crossroads matches (alongside the scripted rank-up test) |
| 🟡 | **Refinery turrets** | Engineers check that the route ends within building range and at matching ground elevation (`<= 32/36 HU`, avoiding ledge placements) before claiming or placing a refinery turret stand; each refinery gets an MG turret first and an ML turret (kit item 2) second (on `emp_rainbowroad` up to 1 MG + 4 ML in a defensive line across the lane), with both MG and ML turrets upgraded 1 → 2 → 3 once rank 30+ allows it |
| 🟡 | **EngiBots** | Buyable engineer bots for human commanders — see [EngiBots](#engibots-for-human-commanders) |
| 🟡 | **Building requests** | Write `ref`, `rax`, `armory`, `vf`, `rep pad`, `rturrets`, `rwalls` or `rradar` in team chat and the bot commander places that building near you; `targets`, `orders`, `research` and `rec` ask for a target, an order, research or a recycle — see [Building requests](#building-requests-to-a-bot-commander). Tested with bots only |
| ✅ | **Walls, radar, cameras** | At each own refinery (nearest first, skipping far refineries when a closer free teammate engineer is available or the bot is already close to an active objective) an engineer builds a three-part wall on the side facing the enemy CV — keeping proper clearance from vehicle factories, barracks, and repair pads, holding the kit across short chained-endpoint steps (still switching to firearms on enemy sight/damage) with bounded chain-loss recovery — then places a camera behind it (and a radar too once its rank gives a second detection slot), routing via navmesh around finished wall pieces/turrets during build-up and filtering non-solid resource volumes from build-ray probes. Walls only at refineries (engineer walls cost no resources); points the game rejects are retried shorter, and the standing pieces are kept (`rcbot_empires_engineer_deployables`) |

</details>

<details>
<summary><strong>🪖 Infantry</strong> — <code>15 ✅ · 9 🟡</code></summary>

<br>

| Status | Feature | Notes |
|:---:|---|---|
| ✅ | **All four classes** | Scout, Rifleman, Grenadier, and Engineer with multiple loadouts and class skills |
| ✅ | **Combat** | Picks targets and engages at weapon range (pistols ~1000 up to snipers 4500), filtering invisible `emp_building_*physbox` and restriction/trigger volumes from optical sight traces so bots immediately spot and attack enemies inside friendly barracks and vehicle factories; navmesh cover under fire awaits match verification, and class spacing remains open |
| ✅ | **Skirmish movement** | Inside its class and weapon band (shotgun 110–380, SMG 180–650, rifle/HMG 300–1050, scoped sniper 550–1600 units; grenadiers at most 880, RPG against vehicles 550–1300) a bot side-steps away from the enemy's aim in short irregular bursts, holds a 2.5 s sight-loss grace during continuous free skirmishes, backs off when too close, reloading, badly hurt or outnumbered, presses in when its side is ahead, and breaks line of sight to a close safe spot to reload. Riflemen equipped with HE frag grenades can lob them at clustered enemy infantry or enemies ducking into cover (`340–880 HU`, with friendly-fire clearance and cooldown). Every step is snapped to the navmesh and hull-traced (ignoring step-over ammo crates and teammates pressed directly beside the bot so close-quarters strafing does not lock up); blocked steps escalate to standing, then to the old approach, and pinned skirmishes or engineers on a long open build walk still take brief navmesh cover under heavy fire (`rcbot_empires_skirmish`, `_fight_odds`, `_fight_cover`) |
| ✅ | **Joining fights & callouts** | Free infantry walks to a teammate's fight within 2000 units (max 2 helpers per fight), leading push bots can briefly wait for a squadmate on the same goal (`rcbot_empires_group_push`, `rcbot_empires_squad_cohesion`), and bots spot enemy groups, close enemies, or unspotted enemy vehicles (`rcbot_empires_join_fight`, `rcbot_empires_callouts`, `rcbot_empires_tactical_callouts`). Engineers also respond to human medic and repair voice calls (`emp_menu_command 30`/`31`/`32`) |
| ✅ | **Classes in combat & calm look** | Scouts circle to the other side of an enemy a teammate fights and spot far enemies (1000–4000 units) with the binoculars; Grenadiers fight infantry with sidearms up to 1450–1850 units (including full-auto BE machine pistol bursts) without withholding fire while mortar is on cooldown, keep 550–1300 units from an enemy vehicle with rockets, guide fired RPGs cleanly at 66 Hz for up to 6 s without look-layer overrides, and break off any task, commander orders included, for an RPG shot at an enemy vehicle in sight within 300–2600 units (only an enemy within 500 units interrupts the shot; the order resumes afterwards); Engineers stay behind the teammate closest to the enemy. A bot standing without a route looks toward the last enemy or calmly around its facing instead of at random points (`rcbot_empires_scout_flank`, `_scout_binoculars`, `_grenadier_rpg`, `_grenadier_rpg_vehicle_priority`, `_engineer_rear`, `_calm_look`) *(Forced APC rush, 5 vs 5, 1x: before 0 RPG shots at vehicles in two runs, after 14 and 32 shots with 13 and 30 hits. 10-bot Crossroads match: 7 RPG shots at vehicles, 7 hits, vs 0 in the previous match. Calm look: about 600 idle picks per run, level turns at most 30°)* |
| ✅ | **Flag capture** | Captures objectives on maps with capture points (arrives within 90 HU of the anchor, nudges closer after 5 s with no capture progress, ends stalled holds early instead of waiting 30 s outside the trigger, suppresses `scout-hide` crouching within `< 400 HU` of an uncaptured enemy/neutral flag, and keeps bots within `< 500 HU` of an uncaptured flag from being pulled away by distant refinery alerts unless the main base is under `BASE_SIEGE`) |
| ✅ | **Turret avoidance & counter-fire** | Multi-slot (up to 4) fair-intel enemy MG turret tracking with level-scaled range (`2000/3000/4000 HU`) and threat-map danger weight (`2.5/3.5/5.0`, covering both commander-built and map-placed `emp_building_*_mgturret` classes) plus multi-circle navmesh avoidance. Infantry react proactively to known Lv2/Lv3 MG turrets with immediate local LOS cover (`los-cover`) before falling back to exiting range, pausing bot-director sector orders cleanly without `owner_conflicts`; nearby Grenadiers engage Lv3 turrets first with beam-guided RPGs from outside range (and Lv2 with mortar/RPG fallback) while armed combat tanks prioritize and push known upgraded MG/ML turrets ahead of passive refineries |
| ✅ | **Smart spawning** | Spawns near threatened buildings on base alerts (keeping distant refinery alerts from pulling unassigned engineers away from the front), at the VF for drivers, or at a forward spawn matching the bot's own squad lane (deduplicating multi-point barracks spawn IDs and skipping foreign-flank barracks farther from the squad's goal than base) across friendly APCs and multiple forward barracks; exits blocked APCs |
| ✅ | **Anti-structure** | Grenadiers use RPG/mortar, scouts sabotage built enemy buildings only (`m_bFullyBuilt`, with a 30 s per-building cooldown after a timeout so unreachable targets never loop); rifleman sticky grenades are kept for vehicles and the enemy CV |
| ✅ | **Fewer idle guards** | Without an alert no free infantry bot stands guard at the CV or holds a building on the own side; all go forward, and a base alert (enemy seen or damage) still pulls defenders back at once. A bot holding a defend or sector spot walks to the next spot around it every 12 s instead of standing 30 s (`rcbot_empires_lean_defense`, `rcbot_empires_defend_patrol`) Two 15-minute Crossroads pairs at 1× recorded 1,154 vs 1,422 bot-seconds idle and 859 vs 2,860 with the settings on vs off. The second pair also recorded 48 vs 0 bot-seconds stuck |
| 🟡 | **Learns from losses** | Three deaths of a team on foot within 30 s and 700 units mark the spot as hot for 90 s; the next wave's routes avoid it (`rcbot_empires_hot_zones`) *(natural creation, extension, and expiry occurred across 33 multi-bot matches, up to 23–26 times in 21-bot matches; in-match route detouring is not separately logged, detouring verified in a 5-pair kill-zone A/B test: 41 vs 84 deaths)* |
| ✅ | **Self-preservation** | When two teammates are killed by the enemy within 8 s and 600 units of a bot, it falls back 300-450 units from the killer (preferably out of his sight) or backs off out of the fight for 5 s instead of walking on (`rcbot_empires_self_preservation`) *(scripted test: 316 units back; observed naturally in 21 multi-bot matches including 10-bot Palmbay and 21-/22-bot Crossroads/Rainbowroad runs, with hidden fallback spots, completed 5 s retreats, and in-combat `shaken` cover)* |
| ✅ | **Tank escort** | One free engineer per team walks with an own driven tank about 350 units behind it; the tank waits up to 15 s on its way to the front while its engineer is more than 1500 units behind, and holds still (up to 30 s) while that engineer repairs it (`rcbot_empires_tank_escort`) *(confirmed in full matches: 48 multi-bot runs with escort starts, 12 with escort repair calls, and `repair-hold` + hull/armor repair to `repair-done` in 22-bot Crossroads matches, e.g. 117 → 250 HP)* |
| 🟡 | **APC cover park** | On maps without a contested flag (e.g. `emp_crossroads`), the spawn APC parks out of sight 1000–2300 units before the nearest enemy building using an APC-sized parking footprint check (`ApcParkSpotFree`), tree/foliage cluster rejection (`IsVehicleParkSpotClutteredByTrees`, avoiding trunk snagging and blocked troop exits while still tucking beside flat walls/ridges), and turret-height LOS checks (`+64/+96` → `+64/+72`) instead of pushing into the base, clamping unspotted enemy main-base anchors back toward midfield and keeping park/staging spots out of the enemy main base unless friendly forces are actively besieging near the enemy CV (`rcbot_empires_apc_cover_park`; on cliff maps along its own route, `rcbot_empires_apc_route_stage`). The spawn APC never takes a push or enemy-CV goal and does not close in on a target like a tank; it leaves a park spot where it lost 15 % of hull and armor within 15 s, retreats proactively when alone near an enemy combat tank (`<= 2400 HU` visible / `<= 1700 HU` known with no friendly tanks or grenadier support nearby, holding the retreat until clear or reinforced even at 100 % HP; `rcbot_empires_apc_flee_alone`), and retreats to a repair pad below 60 % hull (`rcbot_empires_apc_retreat_hull`) |
| 🟡 | **Helps human tanks** | A free engineer bot repairs a damaged, standing own vehicle within 1200 units unasked when a human drives it or it is parked empty (`rcbot_empires_buddy_repair`) *(scripted test: empty damaged tank repaired to full; one natural start in a 10-bot 1x Crossroads match, outcome not logged)* |
| ✅ | **Seeks a medic** | A bot below 25 % health with no enemy in sight walks to the nearest team engineer on foot within 3000 units (skipping seated vehicle occupants and commanders in the CV) and waits there to be healed (`rcbot_empires_seek_medic`); a killed bot waiting to respawn does not start or finish a search *(scripted test: rifleman at 20 HP walked 1474 units, healed to 90 in 9.7 s; two 20-minute 10-bot 1x Crossroads matches: four natural heals from 12–21 HP to full, one search gave up with `stall-escalate who=seek-medic`)* |
| 🟡 | **Humans first & buddy reflexes** | Engineers heal hurt humans before bots (and leave a bot patient for a hurt human in reach), serve human ammo/medic/repair calls first, and a damaged human-driven vehicle nearby takes over a bot's repair call (`rcbot_empires_humans_first`). Bots also hold briefly when a human engineer heals them on foot or repairs their vehicle, and multi-seat vehicle drivers pause briefly for an approaching human passenger (`rcbot_empires_buddy_wait`) *(human-first heal/ammo/repair verified in scripted tests; live playtest with human players pending)* |
| 🟡 | **Soldiers build with E** | Riflemen, scouts and grenadiers build an own unfinished building or turret nearby with +use when no engineer is there, like players do (`rcbot_empires_use_build`). Helpers fan out to distinct stand spots around the structure and relocate if a teammate blocks the build ray; commander dispatch uses conservative live-progress estimates so forward barracks and factories still receive a dedicated engineer when needed |
| 🟡 | **Two engineers per squad** | Auto-class spawns apply `engineer_quota` and balanced class weights immediately from the first spawn; bot squads get up to two field engineers so a squad builds the refinery it takes, with a freshly spawned bot picked for it respawning as engineer at once (`rcbot_empires_squad_engineers`), at most 40 % of the team (`rcbot_empires_engineer_max_share`) |
| ✅ | **Tactical respawn** | General open-field `rcbot_empires_kill_spawn` remains disabled by default (`0`) for fair play; during an active main-base `BASE_SIEGE` (`rcbot_empires_base_defense_all 1`), at most 3 far Grenadiers/Engineers (`>= 3500 HU`, max 2 per class) strictly out of enemy sight (reverse LOS checked `<= 3500 HU`) and `>= 6 s` out of combat may emergency-respawn at the threatened main base |
| 🟡 | **Anti-vehicle** | Grenadiers track APC hull health when deciding whether to continue an RPG attack. RPG and sticky-grenade selection skips stale inventory handles after a weapon slot is reused. Riflemen sticky-grenade vehicles and the enemy CV only *(scripted test: two sticky projectiles stuck on the BE CV and went off after the 6 s fuse)*. Bots switch to owned weapons like a client (`weaponselect`); before, every weapon selection created a new weapon with one free grenade, so bots never ran out (`rcbot_empires_select_owned_weapon`); scouts (sticky stun) and riflemen (sticky) break off a bot order for an enemy vehicle when there is an opportunity, approaching with their primary firearm equipped, drawing the sticky/stun grenade only within `340 HU` (throwing at `<= 250/300 HU`), and holstering immediately afterwards or on abort (`rcbot_empires_infantry_vehicle_grenades`) |
| 🟡 | **Guard & attack orders** | Infantry follow guarded units and accept both commander RTS orders and human squadleader F-menu orders (`GiveSquadOrder`) with strict priority; Guard/Follow leashes differentiate by target type (~500 HU for buildings, tight 240 HU re-close / 140–210 HU offset formation for human infantry, 350–420 HU anti-run-over margin for vehicles); engineers restore guarded buildings, friendly vehicles, and the Command Vehicle (hull and armor sides, including EngiBots). Human commander Move, Guard, and Attack orders were confirmed in an 11v11 test (order abort, attack-target, and "Roger"/"Negative" replies remain open) |
| 🟡 | **Squads, mines, scout hide, personalities & squad doctrine** | Grenadiers lay anti-tank road mines along contested front lanes, flags, resource nodes and known enemy vehicle routes up to 8 live mines (`rcbot_empires_road_mines`; verified live in a 6-bot Crossroads run); scouts equip the Hide skill (`128`) and crouch still in cover (`rcbot_empires_scout_hide`); fixed bot names map deterministically to subtle personality weights (`frontliner`, `flanker`, `hunter`, `builder`; `rcbot_empires_personalities`); profile-free squad doctrine (`rcbot_empires_squad_doctrine`) assigns complementary `BREACHER`/`OVERWATCH` infantry roles, soft multi-engineer squad-support vs. lane-builder weighting (preserving single-engineer and Home-Bootstrap priority), and `VANGUARD_BRAWLER`/`STANDOFF_GUNNER` combat-tank staggering |
| ✅ | **Seismic grenades** | Engineers lob seismics at enemy buildings, turrets, cameras/radars, walls, and built destructible map obstacles (`emp_eng_map_model`, skipping `GrenadierOnly`), aiming in front of the vehicle collision box and ignoring non-solid resource/restriction volumes on the throw trace; they use a standing throw up to 1550 HU and a running throw (`run=1`) up to 2250 HU (past an MG turret's 2000-HU firing range), give up after five throws without damage, and reliably holster idle seismic/sticky grenades back to an owned firearm on completion, abort, preemption, or walk. Confirmed against barracks (`250 → 150 HP`), refineries (`150 → 50 HP`), long-range running throws (`1989 HU`, `250 → 230 HP`), and enemy cameras (`1861 HU`, `21 → 7 HP`), plus refinery damage in 10-bot Crossroads matches |

</details>

<details>
<summary><strong>🚜 Vehicles</strong> — <code>6 ✅</code> · <code>5 🟡</code></summary>

<br>

| Status | Feature | Notes |
|:---:|---|---|
| ✅ | **Purchasing** | Buys at built or map-placed vehicle factories; queues sequentially per team (`FactoryBaySlot` + lateral off-axis `vf-queue-wait` staging and post-spawn clear grace) so concurrent buyers wait outside the exit lane instead of colliding or falsely banning chassis; auto-detects commanderless vehicle arenas (`rcbot_empires_vehicle_arena_mode`, e.g. `emp_vehicletraining_2013`, letting every bot including engineers buy while keeping `as_escort`/`emp_escort` infantry-balanced); drives blocking empty vehicles out of the bay after observing an empty driver seat for five seconds. Movement over 100 units from the start of that interval restarts the timer. A nearby human teammate within 250 units keeps priority in the bay even after 30 seconds. Engine-reported bots from other plugins do not reserve the vehicle. The updated timer and human priority await a handover check |
| ✅ | **Tech-scaled loadouts** | Upgrades chassis, weapons, armor, and engines as research & budget allow within strict chassis weight limits (BE Heavy mounts dual large cannons + anti-infantry MG + missile; NF Heavy mounts large cannon + anti-infantry MG + dual large missiles, trimming armor plates symmetrically to stay under max weight); equips tanks with true anti-infantry secondary MGs (`.50 Cal MG` / `Medium Chain Gun` / `Standard MG`) instead of anti-armor MGs, delays the first Spawn APC until combat tanks are already fielded (blocking simultaneous double-APC buys), and scales up the concurrent driver cap by +1/+2 when team resources exceed 1500/2500 (keeping at least three teammates on foot) |
| ✅ | **Driving** | Follows the navmesh using a map-load per-area clearance distance-field (multi-source Dijkstra from cliffs, >30° slopes, >21° embankment shoulders, deep water, and static/dynamic props with soft tree-clearance halos), a universal geometric terrain-highway cost (all-direction slope/camber >4.9°, neighbor surface roughness, and two-tier 0..380 HU wide-corridor centering across all maps, plus an admissible 4-corner BSP `LUMP_OVERLAYS` road-quad tie-breaker on maps with road decals; `rcbot_empires_vehicle_highway_cost`, `rcbot_empires_vehicle_road_overlay_bonus`), and clearance-centered elastic corridor spine smoothing that removes 50-HU navmesh staircases while pinning narrow gates (`rcbot_empires_vehicle_corridor_smooth`). Tracks terrain-Z-projected Pure-Pursuit lookahead points along the route with speed-adaptive open-road steering slew damping, smooth replan handoffs, and situational right-hand passing for oncoming friendly vehicles (`rcbot_empires_vehicle_lane_pass`), carves open 50–85° bends with smooth speed-regulated rolling arcs instead of robotic full-stop pivots, and blends terrain-following curved turning-arc tentacles into forward Context Steering, K-Turns (steering toward raw route yaw while suspending `ctx-steer` and flipping away from cliff walls), and `Reverse-Retreat` rear-corner steering. Routes around buildings, building vehicle physboxes, and solid static / stationary `prop_dynamic` map obstacles (rocks, trees, barriers, roadblocks) for all vehicle classes, samples shifted parallel portal lanes when a direct start exit touches a building, hard-blocks narrow infantry cliff ramps and > 33° slopes when a wide vehicle road exists (with automatic fallback), and avoids drop-offs or water too deep for the chassis. Detects sustained full-throttle crawl stalls (~2.6 s at < 55 HU/s on aligned headings, skipping uphill climbs and turns) and slope-sliding neutral-turn stalls early, and escalates repeated stuck conditions to a bounded 1-/2-step curved local escape with open-trail breadcrumb backtracking (`bot_empires_vehicle_escape.h`). The vehicle's own factory bounds determine when steering resumes after departure; stuck recovery executes two-stage S-curve reverse alignment with stepped lateral offsets away from gate pillars, defers edge-blocking on early pillar contacts, and holds macro exit corridors steady against small distant enemy-CV lateral shifts. Regulates speed ahead of corners using smoothed arc-length Menger curvature (`rcbot_empires_vehicle_curve_speed`), scans ahead for genuine two-sided tight passages and lane-grazing obstacles (`rcbot_empires_vehicle_context_steer`), resolves head-on friendly encounters via a strict asymmetric total order (1 winner, 1 reverse-lateral yielder) while preserving column leader right-of-way, quarantines abandoned wedged vehicles against re-entry dominoes while penalizing choked gate areas so subsequent tanks reroute to free exits, and uses straight-line vehicle boost on clear open roads (`rcbot_empires_vehicle_cruise_boost`). Vehicle routes check active map vehicle clips and reject partial routes whose immediate continuation (<= 1400 HU) is blocked by a clip without falsely triggering on distant cross-map clips or freezing neutral turns / parallel street driving beside sidewalk clips |
| ✅ | **Retreat & repair** | Returns to the repair pad when damaged (commander placement extends search around VF/barracks when near-CV spots are tightly wedged, keeping commander and engineer-placed turrets out of pad/factory drive lanes, probing lateral hull + roof clearance across open pad ends to center entries and ramp tracking along the true unobstructed bay axis away from side consoles and crane overhangs, respecting the game's 10 s post-damage repair-pad cooldown while parked, filtering out friendly vehicles on pad-approach probes while queuing laterally beyond the 900 HU pad footprint via `pad-queue-wait` with enter/release hysteresis when another vehicle occupies the pad, retrying the pad from park after 12 s when no engineer claims, and hard-filtering unreachable pads for 60 s across a multi-slot per-vehicle cooldown table invalidated on displacement or obstacle removal/gate opening instead of retrying blocked entries). When a tight gate or corridor blocks an in-place turn during retreat, backs out along the retreat corridor (`Reverse-Retreat`) until turn clearance is restored while keeping forward turret cover, forbids `retreat-park` inside narrow gate throats, applies the retreat handbrake only when genuinely parked/arrived (never mid-route during Neutral-Turn pivots), distinguishes active repair from passive Composite/Regenerative armor trickle, and caps `retreat-park` with a hard wall-clock ceiling and anti-pingpong abort. A tank that moves less than 96 units from its last progress mark in eight seconds on the approach tries to free itself, even when rocking registers as speed. If repairs finish during a refit, it finishes sending the commands while it remains on the pad. Where the route ends at the navmesh edge in front of the pad ramp, it drives straight onto the pad instead of stopping there. Without a pad, checks for a full vehicle route to a parking spot near the friendly CV. If all eight spots fail, waits locally outside tight corridors and uses the retreat retry limit |
| ✅ | **Roadkills** | Runs over enemy infantry (immediately when lacking an anti-infantry MG inside the cannon self-splash dead-zone or out of cannon ammo, or after ineffective fire / below cannon pitch) |
| ✅ | **Vehicle combat** | Cannon leads moving targets; hitscan MG tracks visible infantry up to 1650 HU (and `dz <= 450 HU` on hills/slopes) ahead of stationary refineries/buildings with finish-target hysteresis across all fire groups (switching early into the MG group, falling back to cannon splash when lacking an anti-infantry MG, distinguishing active missile/cannon reload from out-of-ammo, and ignoring unmanned enemy vehicles across all seats unless blocking or ordered by a human commander); fires at visible enemy vehicles up to 5500 HU and shoots back when hit from up to 8000 HU while the driver keeps the route (`rcbot_empires_vehicle_long_range`; both sides returned fire in a scripted duel at 4290 HU, no far fight seen in 10-bot matches yet); shells buildings from 550–1500; angles strongest armor toward threats; fire line-of-sight traces ignore invisible restriction/trigger volumes (`emp_comm_restrict`, `emp_eng_restrict`, `emp_resource_point`). Armed tanks use clean 2+2 weapon groups: group 1 (anti-tank) maps cannon(s) to primary and missile(s) to secondary, while group 2 (all-round) maps cannon(s) to primary and MG to secondary (`rcbot_empires_vehicle_missiles`). All turret weapons are aimed from the cannon pivot, because the game converges them on the cannon axis (`rcbot_empires_vehicle_cannon_eye`; NF heavy MG in a hold test: 0 → 7 HP/s per fire second) |
| 🟡 | **Target priority** | Defend base (immediate CV threats first) → hunt spotted tanks → capture/support front flags (driving up to a bounded capturer quota into vehicle-reachable `emp_cap_point` triggers when friendly foot infantry cannot satisfy `playersRequired` — e.g. `emp_vehicletraining_2013` — while surplus tanks hold outer overwatch, unreachable bunkers/boats/towers fall back to `1200 HU` standoff, rotatable-turret tanks hold inside the brush while firing, and any non-retreating vehicle already inside an uncaptured/contested flag stays until capture completes; `rcbot_empires_vehicle_flag_capture`) → push enemy buildings → enemy CV *(CV-threat override over APCs awaits match verification)* |
| 🟡 | **Rearming** | Drives to an ammo crate or repair pad, or calls an engineer for ammo; Light/AFV, Medium, and Heavy tanks can retreat to refit and rearm. A heavy tank refilled its cannon from 0 to 40 rounds at a crate in a 10-bot Crossroads match. In a two-tank test, both heavy tanks called for ammo and one resupplied. A medium tank recovered cannon ammo after a pad refit in a separate 10-bot match. The retreat hit its timeout. Two callers refilling in the same run remains open |
| 🟡 | **Lawliet mode** | When a team falls clearly behind, a crewed APC (Scout, Rifleman, Engineer, plus a driver who stays in the APC and holds near the enemy CV) rushes the enemy CV: Scouts re-stun it about every 10 s, Riflemen throw sticky grenades, the Engineer drops an ammo crate next to it and the crew resupplies grenades there (`rcbot_empires_lawliet_driver_stays`) *(forced Crossroads run at 1×: crate 25 s after arrival, rifleman sticky 0 -> 1 at the crate; crew engineers are no longer pulled away by commander build jobs; auto trigger awaits match verification)* |
| 🟡 | **Ride-along, lane carpooling & horn boarding** | Free squadmates proactively board friendly multi-seat vehicles driven by their squad (and early jeeps on `emp_rainbowroad`), and any free teammate with a distant objective (`> 2000 HU`) boards passing aligned friendly multi-seat vehicles heading the same direction (`dot >= 0.70`, active driver pickup brake capped at `3 s` for lane carpoolers / `5 s` for squadmates, clean disembark on `near-goal`, `diverged`, combat, hotspots, or hull danger; `rcbot_empires_squad_ride_along`). When a human driver honks (`emp_activate_vehichorn`), nearby bots on foot board free passenger seats (squadmates first, then teammates within `1400 HU`, `rcbot_empires_horn_boarding`; scripted tests passed, live playtest pending) |
| 🟡 | **Bill Nye mode** | Scout jeeps ram enemy vehicles off the road on `emp_rainbowroad` *(occasionally falls off itself)* |

</details>

---

## Quick Start

1. **Install [Metamod:Source][mms]** (`1.11`, `1.12`, or `2.0`; if you run SourceMod, stay on `1.11` or `1.12`). On Linux, the prebuilt binary requires **glibc 2.36+** (Debian 12+ / Ubuntu 24.04+).
2. **Download and extract the plugin**: grab `rcbot2-empires-linux-x86.zip` (or `-windows-x86.zip`) from [Releases](../../releases) (`latest` tracks `main`) and extract it into `empires/` so the zip's `addons/` folder merges with `empires/addons/`. Nothing needs to be compiled — the zip already includes the binaries, configs, `addons/metamod/rcbot2.vdf`, and the precompiled SourceMod admin & `!votebots` plugin (`addons/sourcemod/plugins/rcbot2_empires.smx`, harmlessly ignored if you do not run SourceMod). *(Or [build from source](#build).)*
3. **Restart the server and verify it loaded**: run `meta list` in the server console and check that `RCBot2` is listed. If it does not load, check the server log and `empires/addons/rcbot2/rcbot2_loader.log`, and verify `empires/addons/metamod/rcbot2.vdf`:

   ```vdf
   "Metamod Plugin"
   {
   	"alias"		"rcbot2"
   	"file"		"addons/rcbot2/bin/RCBot2Meta"
   	"rcbot2path"	"addons/rcbot2/"
   }
   ```

4. **Generate navmeshes** (`empires/maps/<map>.nav`): if a map lacks one, load it and run:

   ```console
   sv_cheats 1; p_nav_generate
   ```

   Wait for generation to finish (up to a minute per map; the `.nav` file is saved automatically), then set `sv_cheats 0`.

5. **Add bots** from the server console:

   ```console
   rcbotd addbot [class] [team] [name]
   ```

   All arguments are optional (e.g. `rcbotd addbot 3 2` adds a Northern Faction Engineer, or `rcbotd addbot` uses defaults).

   - **Teams:** `2` = Northern Faction, `3` = Brenodi Empire
   - **Classes:** `0` = Scout, `1` = Rifleman, `2` = Grenadier, `3` = Engineer
   - **Auto-fill / Bot quota:** edit `addons/rcbot2/config/bot_quota.ini` (e.g. `Humans "12" => Bots "0"`) to automatically adjust bot count as players join. With `rcbot_wait_for_human_team 1` (default) automatic filling (quota and `min_bots`/`max_bots`) starts only once a human has joined a team, so bots do not spawn while the first player is still in the team menu; `rcbotd addbot` is never held back.

### Updating an existing server

Use the zero-dependency updater scripts attached to every [Release](../../releases) (also in `scripts/`) to update binaries and the SourceMod plugin without overwriting your server configs (`config.ini`, `bot_quota.ini`, `accessclients.ini`, `rcbot2.vdf`) or `maps/*.nav`:

- **Linux:** `curl -fsSLO https://github.com/jtg007/rcbot2-empires/releases/download/latest/update_rcbot2.sh && chmod +x update_rcbot2.sh && ./update_rcbot2.sh /path/to/empires`
- **Windows (PowerShell):** `Invoke-WebRequest -Uri https://github.com/jtg007/rcbot2-empires/releases/download/latest/update_rcbot2.ps1 -OutFile update_rcbot2.ps1; .\update_rcbot2.ps1 C:\path\to\empires`

Updates are SHA-256 verified, idempotent (safe for cron / `systemd` / Task Scheduler), auto-detect SourceMod, and save rollback backups (`--rollback` / `-Rollback`). See [docs/UPDATING.md](docs/UPDATING.md) for all options and automation examples.

> [!NOTE]
> - **Windows:** Core gameplay — including commander economy & research, resource points, vehicle armor/health, spawn-enabled checks, turret restrictions, and EngiBot ticket refunds — uses portable SendProps/DataMaps; the remaining Linux-only offset features fall back automatically ([docs/WINDOWS.md](docs/WINDOWS.md)).
> - **Metamod version:** Prebuilt releases are compiled against Metamod:Source 1.12 (API 16) and load on Metamod 1.11, 1.12, and 2.0.

---

## SourceMod Admin Plugin & `!votebots`

Servers running SourceMod (`1.11` or `1.12`) get [`rcbot2_empires.smx`](scripting/rcbot2_empires.sp) precompiled right inside the release zip (`addons/sourcemod/plugins/rcbot2_empires.smx`, with source in `addons/sourcemod/scripting/`). Just extract the release zip into `empires/` and restart — no compilation or extra setup needed. On first load it creates `cfg/sourcemod/rcbot2_empires.cfg`. Both `adminmenu.smx` and `rcbot2.ext` are optional (it integrates into `!admin` and reads exact EngiBot/`min_bots`/`max_bots` state when available, and falls back cleanly otherwise).

*(If you edit `scripting/rcbot2_empires.sp` yourself, recompile it with `spcomp rcbot2_empires.sp` using `scripting/include/rcbot2.inc`.)*

### Player commands
- `!votebots` / `/votebots` (alias `!vb`, console `sm_votebots [on|off|status]`): starts a native SourceMod Yes/No majority vote (`Yes > No`, completing immediately once all eligible humans vote, including solo) to enable bots during low pop (`humans <= sm_rcbot_votebots_max_humans`, default `12`) or to disable bots again (voting bots **off** is always allowed regardless of player count). All connected humans on NF/BE — including dead players in the respawn timer — are eligible (falling back to all connected humans if neither team has a human yet); bots never receive a vote menu.
- `!botstatus` (`sm_botstatus`): shows live human, normal bot, and EngiBot counts per team along with active fill/feature settings and `!votebots` status.

> [!TIP]
> **Common `!votebots` server overrides (`cfg/sourcemod/rcbot2_empires.cfg`):**
> - By default `sm_rcbot_votebots_enabled -1` (auto) follows your server config's `rcbot_bots_enabled`: when normal bots are disabled in `config.ini`/`server.cfg` (`rcbot_bots_enabled 0`), player `!votebots` is **off by default** (admins can still manage bots via `!botmenu` / `sm_bots`). Set `sm_rcbot_votebots_enabled 1` to allow low-pop `!votebots` even when bots start disabled, or `0` to disable player `!votebots` always.
> - `!votebots` always opens the native SourceMod vote menu by default (`sm_rcbot_votebots_solo_instant 0`) and finishes immediately once every eligible human votes (including a single player). Set `sm_rcbot_votebots_solo_instant 1` for the legacy instant solo toggle, or raise `sm_rcbot_votebots_min_humans` (default `1`) if you want a minimum human count before `!votebots` can start.
> - `sm_rcbot_votebots_ignore_spec` defaults to `1` so only humans on NF/BE (alive or respawning) vote, falling back to all connected humans if no human has joined NF/BE yet.

### Admin commands & menu
- `!botmenu` / `!rcbot` (`sm_botmenu`, also added as **RCBot2 Management** in `!admin`): interactive menu for adding bots by team/class, kicking normal bots or EngiBots, switching fill/quota presets, toggling features live, and managing `!votebots`.
- `sm_addbot [class] [team] [name]` · `sm_addbots <count> [team] [class]` (paced bulk add; raises `max_bots` automatically when needed so auto-fill keeps added bots)
- `sm_kickbot [nf|be]` · `sm_kickbots [all|nf|be|engibots|<count>]`
- `sm_bots <on|off|toggle|status>` · `sm_botfill <total|off>` · `sm_botquota <on|off|seconds>`
- `sm_botcmd`, `sm_botveh`, `sm_bottanks <auto|0..16>`, `sm_botminclass <scout|rifle|gren|engi> <0..16>`, `sm_botengi`, `sm_botdynclass` (`[on|off|toggle]`) · `sm_forcevotebots [on|off]`

<details>
<summary><strong>SourceMod plugin cvars (<code>cfg/sourcemod/rcbot2_empires.cfg</code>)</strong></summary>

<br>

| Cvar | Default | Description |
|---|---:|---|
| `sm_rcbot_votebots_enabled` | `-1` | Player `!votebots` mode (`-1` = auto: follows server config `rcbot_bots_enabled`, so OFF when bots are disabled in config; `0` = always off; `1` = always on) |
| `sm_rcbot_votebots_max_humans` | `12` | Max humans allowed to vote bots ON (`0` = no limit; voting bots OFF is always allowed) |
| `sm_rcbot_votebots_min_humans` | `1` | Minimum humans required to start `!votebots` |
| `sm_rcbot_votebots_percent` | `0.50` | Minimum fraction of cast Yes/No votes required to pass (`0.50` = simple majority `Yes > No`, up to `1.00`) |
| `sm_rcbot_votebots_duration` | `20` | Vote menu duration in seconds (ends immediately once all eligible humans vote) |
| `sm_rcbot_votebots_cooldown` | `120` | Cooldown in seconds after a passed vote |
| `sm_rcbot_votebots_fail_cooldown` | `45` | Short anti-spam cooldown in seconds after a rejected or cancelled vote |
| `sm_rcbot_votebots_delay` | `15` | Seconds after map start before `!votebots` is allowed |
| `sm_rcbot_votebots_fill` | `10` | Target total players (`max_bots`) when `!votebots` enables bots in min/max mode (`0` = keep RCBot2 config) |
| `sm_rcbot_votebots_use_quota` | `0` | `1` = voting bots ON activates `bot_quota.ini` (`rcbot_bot_quota_interval 10`) instead of `max_bots` fill |
| `sm_rcbot_votebots_solo_instant` | `0` | `0` = always show native SourceMod vote menu (completes immediately once all eligible humans vote, including solo); `1` = legacy instant solo toggle |
| `sm_rcbot_votebots_reset_empty` | `1` | `1` = restore the server's default `rcbot_bots_enabled` state once all humans disconnect |
| `sm_rcbot_votebots_reset_map` | `0` | `1` = restore the server's default `rcbot_bots_enabled` state on map change |
| `sm_rcbot_votebots_ignore_spec` | `1` | `1` = eligible voters are humans on NF/BE (alive or respawning), falling back to all connected humans if no human is on NF/BE yet |
| `sm_rcbot_autostop_humans` | `0` | Automatically disable normal bots (`rcbot_bots_enabled 0`) once at least this many humans are online (`0` = off) |
| `sm_rcbot_idle_standby` | `0` | Opt-in idle standby for 24/7 servers: parks active bots to `0` after `sm_rcbot_idle_standby_delay` seconds with 0 connected humans so `sv_hibernate_when_empty` sleeps natively on Linux & Windows, then idempotently restores the saved bot mode/quota when a human connects (`0` = off, `1` = on) |
| `sm_rcbot_idle_standby_delay` | `180` | Seconds with 0 connected human players (excluding bots, HLTV/SourceTV, Replay) before `sm_rcbot_idle_standby` parks bots to `0` (minimum `15`) |
| `sm_rcbot_chat_prefix` | `[RCBot2]` | Prefix for chat and command replies |

</details>

---

## Building Requests to a Bot Commander

With a bot in the command vehicle, one word in **team chat** (the whole message) asks for a building, a target, an order, research or a recycle:

| Word | What you get |
|---|---|
| `ref`, `refinery` | Refinery on the nearest free resource point (up to 4000 units away) |
| `rax`, `racks`, `barracks` | Barracks |
| `armory` | Armory |
| `vf` | Vehicle factory (once researched) |
| `rep pad`, `repair pad`, `repair station` | Repair pad |
| `rradar` | Radar, if the team has none |
| `rturrets` | MG turret; ML turret when enemy vehicles are known nearby or an own MG turret already stands there |
| `rwalls` | Three wall pieces in front of you, across the direction of the enemy |
| `targets`, `tar` | Attack marker on the nearest enemy building or vehicle your team has spotted |
| `orders` | Attack marker on the next goal of the team; your squad's players get it too when you lead the squad |
| `research` | Starts or resumes research, or says what is running |
| `rec` | Recycles the own wall, turret or building you look at (or the nearest within 350 units). Refineries and the last building of a kind are refused |

The building goes on the nearest valid spot around the place where you wrote the word (up to 1800 units) and still has to be built up by an engineer. The commander answers in team chat: placed, not enough resources, not researched, or no room. If it is out of its vehicle, it says so and returns first. One open request per player, then 8 seconds pause. The words are those of the SquadControl Plus server plugin, which may run at the same time; its request *menu* reaches the bot commander as well (except "Squad Lead"). Engineers finish requested buildings first (`rcbot_empires_build_request_priority`). Switch: `rcbot_empires_build_requests`.

---

## EngiBots for Human Commanders

Human commanders can buy dedicated base-building engineer bots in chat with `/buildengibot` or `!buildengibot` (or `buildengibot` in console).

- **Cost, tickets & round-start:** `rcbot_empires_engibot_cost` team resources (default `100`), up to `rcbot_empires_engibot_limit` per team (default `2`). By default (`rcbot_empires_engibot_free_tickets 1`), EngiBots consume **0 net team tickets** (immediately refunding `+1` ticket on finite-ticket respawns while staying dead at `0` tickets so a lost round still ends). Server owners can also set `rcbot_empires_engibot_start_count` (`0..rcbot_empires_engibot_limit`, default `0`) to spawn free EngiBots once per round/map for each team with a non-EngiBot player (or immediately for both teams when `rcbot_wait_for_human_team 0`). Status feedback appears on screen (e.g. `EngiBot ready (1/2)`, or why a purchase failed).
- **Names:** the two EngiBots of a team are called *Builder Bob* and *Fix It Felix*; with a higher limit further ones are numbered.
- **Base duty:** Builds and repairs unfinished/damaged buildings and friendly vehicles within 2500 units of the CV (including human-placed structures).
- **Idle behavior:** Waits ~900 units from the CV so building spots stay clear.
- **Orders:** *Attack location* builds an MG turret at the target; *Guard* on a building, friendly vehicle, or the Command Vehicle builds or repairs it.
- **Strict scope:** Never captures flags, roams, enters vehicles, takes command, or chases enemies. Automatically leaves on map change and is ignored by both `bot_quota` and `min_bots`/`max_bots`. Chat `/buildengibot` and `!buildengibot` are also handled before chat-trigger plugins can swallow them, with properly formatted Empires `HintText`/`SayText` replies.

> [!NOTE]
> EngiBots have so far only been tested with the bot commander (`scripts/dev_engibot.sh`), not yet with a human commander.

---

## Settings

> [!TIP]
> Bots will hand over their wages to any teammate who types `wages` in chat.

### Main Server Switches

These are the core switches you can set in `addons/rcbot2/config/config.ini`, `server.cfg`, or live from the server console:

| Cvar | Default | Description |
|---|---:|---|
| `rcbot_bots_enabled` | `1` | Enable/disable normal bots (`auto-fill`, `bot_quota.ini`, and `rcbotd addbot`). Setting `0` immediately kicks active normal bots without affecting EngiBots |
| `rcbot_empires_engibot` | `1` | Enable/disable buyable EngiBots (`/buildengibot`). Setting `0` immediately kicks active EngiBots; separate from `rcbot_bots_enabled` |
| `rcbot_empires_auto_commander` | `1` | Bot takes the command vehicle when no human commands (`0` = off) |
| `rcbot_empires_commander_vote` | `1` | During pre-round commander voting on CV maps (with `auto_commander 1`), one bot per team opts in and team bots vote for it unless any human applies or holds priority, spawning directly into the CV (`0` = walk-in fallback only) |
| `rcbot_empires_build_requests` | `1` | Bot commander builds what players of its team ask for in team chat (`0` = off) |
| `rcbot_empires_vehicles` | `1` | Bots buy, drive, and fight with vehicles (`0` = off) |
| `rcbot_bot_quota_interval` | `10` | Seconds between `bot_quota.ini` checks (`0` or lower disables the quota file and uses `min_bots`/`max_bots`; default `config.ini` sets `-1`) |
| `rcbot_wait_for_human_team` | `1` | Automatic bot filling waits until a human has joined a playing team (`rcbotd addbot` is not affected) |
| `rcbot_ignore_spectators` | `1` | Only count humans on a playing team toward bot quota/fill targets; always reserves 1–2 free server slots so bots + spectators never fill the server |
| `rcbot_empires_bot_name_tag` | `[AI]` | Tag in front of generated faction/custom bot names; empty = no tag (see [Bot names](#bot-names)) |
| `rcbot_empires_bot_names` | `""` | Optional comma-separated custom name list for normal bots (empty = built-in faction lists) |

### Common Gameplay Settings

| Cvar | Default | Description |
|---|---:|---|
| `rcbot_empires_allowed_classes` | `0,1,2,3` | Comma-separated allowed infantry classes for normal bots (`0`=Scout, `1`=Rifleman, `2`=Grenadier, `3`=Engineer) |
| `rcbot_empires_billnye` | `-1` | Bill Nye jeep ramming mode (`-1` NF on rainbowroad, `0` off, `2` NF, `3` BE) |
| `rcbot_empires_bot_squad_cohesion` | `1` | Pure-bot squads stick together with unified team-director role/objective and bounded follower regrouping (`520 HU`) |
| `rcbot_empires_bot_squad_powers` | `1` | Bot squad leaders autonomously trigger authentic class squad powers (Revive, Instant Heal, Armor, Charge, Damage, Recon) while keeping a 4-point reserve for human squadmates |
| `rcbot_empires_chat_revive` | `1` | Saying `revive` / `!revive` in **squad chat only** (SquadControl Plus `say_squad revive` or `say_team ;revive`; plain team/all chat is ignored) while dead prompts a living Engineer bot in your squad to fire Squad Revive (4/6/8/10 points for 1–4 dead squadmates), temporarily promoting the Engineer and restoring lead afterwards if the dead human is Squad Leader, or replying in squad chat with points still needed and retrying for up to 20 s |
| `rcbot_empires_debug_log` | `0` | `1` = verbose bot diagnostics in the server log, including `match-flow` status lines |
| `rcbot_empires_dynamic_classes` | `1` | Normal bots dynamically switch classes on their next death based on team needs (anti-armor Grenadiers against enemy vehicles, trimming excess Scouts/Engineers into Riflemen/Grenadiers, factoring in human teammates, respecting `rcbot_empires_allowed_classes` and `rcbot_empires_min_*`; `0` = off) |
| `rcbot_empires_guard_drive_empty_tank` | `1` | Ordering a bot to **Guard** an empty friendly combat tank makes it accept vocally (`Roger that!`), enter as driver, and preserve the commander's custom loadout |
| `rcbot_empires_horn_boarding` | `1` | When a human driver honks (`emp_activate_vehichorn`), nearby bots on foot (squadmates first, then teammates within `1400 HU`) board free passenger seats and disembark on combat, hotspots, front stops, or low vehicle hull (`0` = off) |
| `rcbot_empires_squad_ride_along` | `1` | Free squadmates proactively board friendly multi-seat vehicles driven by their squad (and early jeeps on `emp_rainbowroad`), and free teammates with distant objectives (`> 2000 HU`) carpool aboard aligned passing friendly multi-seat vehicles (`dot >= 0.70`, max `3 s` pickup brake vs. `5 s` for squadmates, disembarking at `near-goal`/`diverged`/combat/hotspots; `0` = off) |
| `rcbot_empires_max_chassis_tier` | `3` | Highest vehicle chassis tier bots may purchase (`0`=Jeep only, `1`=APC/Light/AFV, `2`=Medium, `3`=Heavy); respects native VF restrictions and falls back cleanly on chassis privilege blocks |
| `rcbot_empires_min_scouts` / `min_riflemen` / `min_grenadiers` / `min_engineers` | `0` | Minimum per-team bot floor for each infantry class (`0` = automatic) |
| `rcbot_empires_nav_prop_avoid` | `1` | Enable local hull-sensor prop/tree steering (`72 HU` lookahead) in the navmesh path follower |
| `rcbot_empires_research_doctrine` | `-1` | Commander research tech doctrine (`-1` random per match among `1..3`, `0` legacy, `1` Bio+Chem, `2` Electrical+Rail/Homing, `3` Physics+Plasma/Fission); bots build custom tank weapon/armor/engine loadouts matching unlocked tech |
| `rcbot_empires_rifle_crouch_fire` | `1` | Riflemen crouch to stabilize LMG (`>= 220 HU`) and mid/long-range rifle bursts (`>= 420 HU`) |
| `rcbot_empires_vehicle_human_handover` | `1` | Bot drivers leave their tank for a human passenger automatically after 5 s in unarmed 2nd-seat combat tanks, or immediately in any non-CV vehicle when the human types `drive`/`get out`/`swap` in chat |
| `rcbot_empires_vote_follow_humans` | `1` | Bots follow human `emp_kick_commander` kick-vote majorities (`>= 50%` of connected humans on the team) and hold off re-entering the CV for 90 s |
| `rcbot_empires_engibot_cost` | `100` | Team resources per EngiBot |
| `rcbot_empires_engibot_leash` | `2500` | EngiBot operating radius around the team CV |
| `rcbot_empires_engibot_limit` | `2` | Maximum EngiBots per team (`0`–`8`) |
| `rcbot_empires_engibot_max_humans` | `0` | Auto-disable `/buildengibot` and kick active EngiBots when at least this many human players are connected (`0` = no limit; respects `rcbot_ignore_spectators`) |
| `rcbot_empires_engibot_names` | `Builder Bob,Fix It Felix` | Comma-separated custom names for bought EngiBots (extra ones fall back to `EngiBot NF/BE <n>`) |
| `rcbot_empires_engibot_respawn_time` | `-1` | Custom respawn delay in seconds for EngiBots (`-1` = game default, `>= 0` = override respawn timer) |
| `rcbot_empires_engibot_build_rate` | `1.0` | Build and repair speed duty-cycle factor for EngiBots (`0.1`–`1.0`; `1.0` = full native engineer kit rate) |
| `rcbot_empires_engibot_free_tickets` | `1` | `1` = EngiBots consume 0 net team tickets (refunds `+1` ticket on finite-ticket respawns; stays dead at `0` tickets so a lost round still ends); `0` = normal ticket cost |
| `rcbot_empires_engibot_start_count` | `0` | Free EngiBots spawned once per round/map per team (`0`–`rcbot_empires_engibot_limit`) once a non-EngiBot player joins that team, or immediately for both teams when `rcbot_wait_for_human_team 0` (respects `rcbot_empires_engibot`, `max_humans`, `names`, `limit`) |
| `rcbot_empires_build_ref_walls` | `1` | `1` = allow automatic refinery wall building by engineers/commanders; `0` = disable all automatic refinery walls |
| `rcbot_empires_engineer_deployables` | `3` | Refinery fortification (bits): `1` camera/radar behind the wall, `2` three-part wall on the enemy side (walls also require `rcbot_empires_build_ref_walls 1`) |
| `rcbot_empires_engineer_help_human` | `2` | Engineer bots per team that autonomously build/repair near a human commander's CV |
| `rcbot_empires_engineer_quota` | `-1` | Field engineers per team (`-1` = auto, `N` = fixed, `0` = off) |
| `rcbot_empires_engineer_turrets` | `1` | Engineers build MG and ML turrets at friendly refineries |
| `rcbot_empires_fair_intel` | `1` | Fair team knowledge (use only enemies the team can spot/see/detect; `0` off, `1` both teams, `2` NF only, `3` BE only) |
| `rcbot_empires_humans_first` | `1` | Engineers prioritize humans for healing, ammo calls, and vehicle repairs |
| `rcbot_empires_lawliet` | `1` | Desperation APC rush on the enemy CV (`0` off, `1` auto when behind, `2` force NF, `3` force BE) |
| `rcbot_empires_vehicle_drivers` | `-1` | Max concurrent combat-vehicle drivers per team including living human drivers (`-1` = auto ~30% of total team players with a >= 50% infantry floor, +1/+2 wealth bonus at >= 1800/2800 res, and 1 priority Spawn-APC allowed within the infantry floor; `0` = no combat-vehicle drivers; `1..16` = fixed cap) |

### Bot names

By default, normal bots get a fixed name in Battlefield style for the whole match: a tag (`rcbot_empires_bot_name_tag`), an initial, and a plain surname from their faction's list (NF e.g. `[AI] M. Berg`, BE e.g. `[AI] J. Morales`). To use your own names instead, set `rcbot_empires_bot_names` to a comma-separated list (e.g. `rcbot_empires_bot_names "Alpha,Bravo,Charlie"`), or place numbered profile files in `addons/rcbot2/profiles/1.ini`, `2.ini`, …; names passed to `rcbotd addbot` also stay. Changing the list or the tag renames bots with generated names at once; `rcbotd rename <userid|name> <new name>` renames a single bot (also an EngiBot), and that name stays after death and team changes. Bought EngiBots use `rcbot_empires_engibot_names` (default `"Builder Bob,Fix It Felix"`).

### Advanced & Tuning Cvars

All remaining behavior, tuning, A/B, and diagnostic cvars are grouped alphabetically below (default values are tuned for normal matches):

<details>
<summary><strong>🎖️ Advanced: Commander &amp; Team Strategy</strong> (32 cvars)</summary>

<br>

| Cvar | Default | Description |
|---|---:|---|
| `rcbot_empires_base_defense_all` | `1` | Main-base `BASE_SIEGE` defense mode (`<= 3000 HU` around CV, main VF, base barracks, and radar, 18 s hysteresis): triggers on `>= 2` enemy vehicles, `>= 4` total enemies, `>= 1` enemy vehicle with a finished core building `< 60 %` HP, or critical CV core damage; pulls free infantry & respawning base engineers to defend, recalls combat tanks `<= 5000 HU` home, and allows fair emergency kill-spawn for up to 3 far Grenadiers/Engineers strictly out of enemy sight & `>= 6 s` out of combat; `0` = about a third defends |
| `rcbot_empires_base_defense_all_hull` | `0.6` | CV hull share below which the all-in base defense may start |
| `rcbot_empires_build_assign_eta` | `1` | Commander build orders: no further engineer is sent when a teammate already builds on site and the walk (1.3 × distance at 200 units/s) takes longer than the remaining build time at 2 HP/s per helper |
| `rcbot_empires_build_assign_near` | `2500` | Commander build orders: each job step above idle counts as this many units of extra walk, so an engineer beside the building drops a lower job instead of an idle one walking across the map (`0` = idle engineers always first) |
| `rcbot_empires_building_vehicle_gap` | `400` | Ground gap the commander keeps between two large own buildings so a vehicle lane stays open instead of a half gap (turrets keep 96; a fallback spot is still used when nothing fits); `0` = 96 as before |
| `rcbot_empires_buildup_phase` | `1` | With map lanes, keeps opening pushes on real own-half objectives (resources/flags within 55 % of the base axis) until every lane has an own refinery and two forward barracks stand (capped at 150 s, or 90 s once a forward barracks stands, and skipped automatically on maps with no own-half objectives instead of rallying on empty spots; `team-director buildup-done`); `0` = push across the map at once |
| `rcbot_empires_commander_boomtank` | `1` | Commander runs over base intruders (`0` off, `1` on except rainbowroad, `2` everywhere) |
| `rcbot_empires_commander_build_lift` | `1` | The commander's `emp_build` request is lifted above the ground (turrets 14, other buildings 10 units) so bot buildings stand where a human commander's do; at the ground they had ended up that far sunk in |
| `rcbot_empires_commander_build_under_fire` | `1` | Under known enemy vehicle attack in the base, hold comfort/forward builds (armory, pad, radar, forward barracks/pad) and place an anti-tank ML turret near the threat instead; rebuilding the last barracks remains allowed (`0` = legacy) |
| `rcbot_empires_commander_drive_from` | `1000` | Distance beyond which the commander drives the CV to build sites |
| `rcbot_empires_commander_engineer` | `1` | Bot commander spawns as an engineer and builds near the CV |
| `rcbot_empires_commander_far_core` | `1` | A commander who is the team's only engineer builds a core building (refinery, radar, factory, first barracks) just outside his zone himself (up to zone + 1500) after about 20 s without a free engineer, treats buildings beside his vehicle's current position as inside the zone, and no longer lets an unfinished building beyond that reach hold up the next placement |
| `rcbot_empires_commander_lane_build` | `1` | With squad lanes active, each lane's available engineer walks to the lane's free resource point nearest the own CV (`commander-econ lane-escort`, with engineer interrupt rotation, site backoff, and target coalescing so busy/interrupted engineers are not repeatedly spammed), and each lane gets exactly one forward barracks at 30-55 % of the base-to-base distance after the first two refineries, before radar and factory (`lane-barracks`); `0` = one escort from the base, forward barracks only after the factory |
| `rcbot_empires_commander_orders` | `1` | Bot commander issues team-director orders to free infantry |
| `rcbot_empires_commander_refinery_first` | `1` | While one of the first two refineries has no buildable site, the commander saves instead of building an armory or turrets and re-sends an engineer escort after 60 s instead of 120 s (`0` = legacy) |
| `rcbot_empires_commander_refinery_reserve` | `1` | During the first 5 minutes, while refinery 1 or 2 waits for a site, the commander keeps 100 per missing refinery back and builds nothing that would eat that money (radar, barracks, factory); `0` = legacy (the radar took the start money) |
| `rcbot_empires_commander_refinery_wait_engineer` | `1` | Do not drop a distant refinery solely because a non-engineer walks within 3800 units; escort a field engineer first and place the refinery once an own engineer is within 1800 units (`0` = legacy) |
| `rcbot_empires_cv_max_climb` | `22` | Commander CV routes do not climb into navmesh areas steeper than this many degrees (the CV stalls on steeper banks; Palmbay shore). `0` = no limit |
| `rcbot_empires_cv_no_path_stop` | `1` | A commander CV drive with no vehicle path ends (`stall-escalate who=cv stage=3 reason=no-path`) instead of driving straight at the goal |
| `rcbot_empires_cv_repair_threshold` | `0.5` | Unsolicited auto-repair of the Command Vehicle starts only when CV hull drops below this share (`0.5`) or any armor side drops below `0.25`, repairing with hysteresis up to `0.90` (or `1.0` when idle; an explicit commander Guard order on the CV always repairs immediately to `100%`) |
| `rcbot_empires_cv_retreat_local` | `1` | Keep commander CV survival retreats local (repair pads within 3000 units with a verified vehicle route instead of crossing the map to a forward pad), prefer shelter behind friendly turrets/buildings, and remember the last retreat direction for 60 s to avoid ping-ponging (`0` = legacy) |
| `rcbot_empires_escort_standoff` | `500` | The commander's engineer escort walks to a navmesh point this far from a distant resource point instead of its centre, so it does not block the refinery site (`0` = centre goal) |
| `rcbot_empires_factory_builders` | `2` | Engineers the commander sends to an unfinished vehicle factory at once; the nearest free or preemptable engineer goes first. `1` = one builder, chosen by job priority first |
| `rcbot_empires_factory_gap` | `300` | Ground gap in units the commander keeps between the vehicle factory and other own buildings, measured between the rotated footprints, both when placing the factory and when placing a building beside it; if no spot has that much room, the roomiest one is used. `0` = off |
| `rcbot_empires_front_field` | `1` | Commander heading to the front (pad/factory/turret yaw) from one vehicle distance field per team (reverse Dijkstra over the mesh, rebuilt every 60 s or when the enemy CV moved) instead of one route per candidate spot; `0` = route per spot |
| `rcbot_empires_lane_barracks_vf_first` | `1` | With the vehicle factory researched and none placed, the second lane barracks waits for the factory (the first still comes first); `0` = both before the factory |
| `rcbot_empires_lane_map` | `1` | Squad lanes come from the map's real lateral span orthogonal to the base axis (splitting North/Mid/South cleanly even on offset-CV maps such as `emp_dmz_b1` and `emp_slaughtered`), richest first, one lane per bot squad (2 or 3; none on a linear map); squads are spread round-robin and defend finished buildings in their lane when health drops below 50% (`0` = fixed A/B or A/B/C by squad count) |
| `rcbot_empires_lean_defense` | `2` | `2` = no standing base defender and no hold goal on the own side without an alert; `1` = standing defender only from 5 free infantry bots; `0` = from 3 |
| `rcbot_empires_spawn_lane` | `1` | With squad lanes active a bot spawns at the most forward spawn of its own lane (forward barracks, APC, flag group) before the generic APC/front rules; base alert, base defense and vehicle buyers keep their rules (`spawn-select lane`); `0` = front-nearest |
| `rcbot_empires_squad_flanks` | `1` | `1` = from 3 free infantry bots and 2 bot squads per team the director splits squads onto flanks left/right of the canonical base-to-base axis (same geographic sides for both teams, at least 1000 units off the axis), and from 6 free infantry / 3 bot squads into 3 lanes (Squad A left/north, B right/south, C center); bots without a squad or in a human-led squad spread as before; `0` = off |
| `rcbot_empires_squad_lane_split` | `1` | Bots fill a squad only up to the lane size (4-5 free bots: 2 squads, from 6: 3, 2-5 each) instead of up to 5, so every lane gets its own squad; `0` = fill one squad up to 5 |
| `rcbot_empires_threat_map` | `1` | Lean threat map per team (512-unit grid, rebuilt every 1.5 s from fair intel only: known infantry, tanks/APCs, living finished enemy MG turrets across commander-built and map-placed classes with Lv1/2/3 range `2000/3000/4000` and scaled danger weight `2.5/3.5/5.0`, hot zones, own building damage; needs `rcbot_empires_fair_intel`). On: hurt, fight, and turret cover prefer low-threat spots and, without a hidden spot, back off to a clearly lower threat; an engineer stalled against a known enemy vehicle gives the job up and the team holds that building for 30–120 s instead of sending the next engineer into the same spot |

</details>

<details>
<summary><strong>🔧 Advanced: Engineers &amp; Support</strong> (15 cvars)</summary>

<br>

| Cvar | Default | Description |
|---|---:|---|
| `rcbot_empires_buddy_repair` | `1` | A free engineer bot repairs a damaged, standing own vehicle within 1200 units when a human drives it or it is empty (hull < 90 % or an armor side < 85 %); `2` also bot-driven (test) |
| `rcbot_empires_buddy_wait` | `1` | Bots pause briefly while a human engineer heals them on foot (up to 6 s) or repairs their damaged vehicle (up to 8 s), and multi-seat drivers slow down up to 5 s for an approaching human passenger (`0` = off) |
| `rcbot_empires_class_switch_kill_spawn_only` | `1` | Restrict engineer-quota immediate self-respawn (`class-switch kill`) to bots right at a spawn/barracks (`< 12 s` & `< 400 HU`, or still on the spawn pad `< 120 HU` during freeze time); bots already out in the field switch cleanly on their next death (`0` = legacy) |
| `rcbot_empires_deploy_finished_refinery` | `1` | Engineer walls and cameras only at fully built refineries, so an engineer beside a fresh refinery builds it first (`0` = also unfinished ones) |
| `rcbot_empires_engineer_first_perk_now` | `1` | An engineer's slot-1 perk (repair or revive) is active from its first life, as if picked before spawning; the repair upgrade doubles build speed |
| `rcbot_empires_engineer_holster_kit` | `1` | Engineers holster the engineer kit/calculator back to an owned firearm while walking between tasks and immediately on spotting an enemy or taking fire (`0` = legacy) |
| `rcbot_empires_engineer_rear` | `1` | An engineer in a fight stays behind the teammate closest to the enemy (up to 1600 units) |
| `rcbot_empires_repair_weld_passing` | `1` | An engineer walking to the damaged side of a vehicle welds the nearest hull point whenever it is in kit reach (`0` = only from the side centre) |
| `rcbot_empires_seek_medic` | `0.25` | Health fraction below which a bot out of combat walks to the nearest team engineer and waits to be healed (`0` = off) |
| `rcbot_empires_squad_engineers` | `2` | Engineers wanted per bot squad (a squad of n bots wants min(2, (n + 1) / 2)); a squad short of engineers is filled first, also above the team quota. With `rcbot_empires_class_switch_kill_spawn_only 1` (default), immediate respawn (`class-switch kill`) happens only right after spawning at a spawn/barracks; bots out in the field switch on their next natural death. `0` = team quota only |
| `rcbot_empires_engineer_max_share` | `40` | Most field engineers per team in percent of its players (10 players: 4, 15: 6), never below the auto engineer quota. Short squads are only filled up to it; surplus engineers switch at their next death. Only with `rcbot_empires_engineer_quota -1`; `0` = no limit |
| `rcbot_empires_tank_escort` | `1` | One free engineer per team escorts an own driven tank (≤ 3000 units to start), repairs it when it stands damaged; the tank waits for it on the way to the front |
| `rcbot_empires_tank_escort_wait` | `0` | `1`: a tank with an escorting engineer stops while it is more than 1500 units ahead (up to 15 s, legacy). `0`: it drives on and holds only while being repaired |
| `rcbot_empires_use_build` | `1` | Soldiers (not engineers) build and repair an own unfinished commander building or turret within 1000 units with +use (E), as players can, when no own engineer is within 450 units; at most 3 per building, about 2.5 HP/s each (`use-build` log lines, `stall-escalate who=use-build`). `0` = off |
| `rcbot_empires_vacancy_revive` | `1` | Allow bots to run the death-vacancy Engineer Mass Revive transaction (promote/revive/restore) once per vacancy epoch |

</details>

<details>
<summary><strong>🚜 Advanced: Vehicles &amp; Navigation</strong> (59 cvars)</summary>

<br>

| Cvar | Default | Description |
|---|---:|---|
| `rcbot_empires_apc_cover_park` | `1` | Without a contested flag, the spawn APC parks out of sight of the nearest enemy building (else waits 2500 units before it) instead of pushing in; park and waiting spots keep 800 units from own buildings and 400 from other own vehicles |
| `rcbot_empires_apc_flee_alone` | `1` | A spawn APC without armor-damaging weapons retreats proactively when alone near an enemy combat tank (`<= 2400 HU` visible / `<= 1700 HU` known with no friendly tank within `2200 HU` and `< 2` friendly grenadiers within `1000 HU`, holding the retreat `6–18 s` until `> 3200 HU` safe or reinforced; `vehicle apc-flee-armor`), or when losing 10 % of hull and armor within 5 s without nearby support (`vehicle apc-flee`); `0` = hull threshold only |
| `rcbot_empires_apc_retreat_hull` | `0.6` | Hull share below which the spawn APC retreats to a repair pad (tanks retreat at ~52% total/hull HP + distance buffer or <25% on any shot armor side, backing out in reverse first) |
| `rcbot_empires_apc_route_stage` | `1` | Spawn APC without a hidden spot: when the straight line back from the enemy building misses the navmesh (cliff maps such as `emp_canyon`), it stages 2500–4500 units before the end of its own vehicle route instead of holding at the base (`2` = tests: route only) |
| `rcbot_empires_lawliet_driver_stays` | `1` | Lawliet: the APC driver stays seated near the enemy CV while the crew fights on foot |
| `rcbot_empires_nav_detour_fast` | `1` | On-demand building-detour grid shared per building for 15 s (`0` = old full-grid planner, `2` = both with `nav-detour-compare` log) |
| `rcbot_empires_nav_enemy_vehicle_block` | `1` | Infantry stuck against an enemy vehicle blocks the mesh links through its box for 60 s for every bot (own vehicles keep the soft 15 s edge penalty) |
| `rcbot_empires_nav_keep_last_exit` | `1` | Limits a block on the last exit to 60 s. A bot trapped by a temporary area block or stalled against an engineer wall checks for a clear step and replans the same order after moving. `0` uses legacy behavior |
| `rcbot_empires_nav_trap_respawn` | `1` | A bot on foot whose plans all fail from one spot for 15 s, also to points nearby, respawns (60 s cooldown; not while building, repairing or healing). `0` turns it off |
| `rcbot_empires_defend_fallback` | `1` | A bot outside the defender share guards the threatened own flag when no other goal is left. `0`: it may stand at the spawn |
| `rcbot_empires_nav_lip_escape` | `1` | A bot stuck on a building edge (feet blocked, hip height free) or inside a building box walks out along the box axis (checking foot and step height, ducking when airborne) or away from the hit face; after 5 consecutive immobile airborne stucks at the exact same spot, escalates to a clean self-respawn (`geometry-wedged-respawn`, 60 s cooldown). Bots embedded inside a vehicle/CV hull similarly walk out and respawn if still embedded (`vehicle-embedded-escape/-respawn`) |
| `rcbot_empires_nav_lip_jump` | `1` | Navmesh routes also jump when the next point is 4-18 units higher and a steep surface blocks just above step height (`0` = off) |
| `rcbot_empires_nav_occupied_cache` | `1` | Vehicle route planning caches per building which nav areas it blocks instead of tracing every area against every building on each plan (median 12 ms → 0.1 ms on Palmbay); `2` also runs the old scan and logs `vehicle-nav occupied-verify`, `0` = old scan |
| `rcbot_empires_nav_wall_detour` | `1` | Infantry and vehicle routes detour around all solid engineer walls (`emp_eng_walls`) taller than 64 HU (measured from the lower side) (finished or unfinished), exempting unfinished wall entities the planning engineer is building/repairing; wall chains and walls behind or inside each other count as one obstacle; lower ones (a freshly placed piece is 55–58 HU high) trigger a targeted crouch-jump, and walled-off enemy walls create breach targets for explosive/deconstruct roles (`0` = walk the mesh through them) |
| `rcbot_empires_vehicle_wall_ahead` | `1` | A driving vehicle checks 5 times per second for engineer walls (finished or not) across its route, replans at once, brakes when the wall is close, and steers around walls like around buildings. `0` = walls only count at the route plan every 4 s |
| `rcbot_empires_nav_wreck_detour` | `1` | Infantry and vehicle routes account for solid tank wrecks. Vehicle drive-line checks also see wrecks that appeared after the route was planned. `0` disables wreck avoidance |
| `rcbot_empires_pad_stall_escalate` | `1` | A vehicle stalled on the way to a repair pad tries the next pad entrance after 2 stalls and gives the retreat up after 4 (60 s retreat cooldown) |
| `rcbot_empires_passenger_bail` | `1` | A bot riding as passenger gets out at once when the vehicle is about to die (hull below 25 % or 15 % of it lost within 2 s), also a Lawliet crew and at speed (`vehicle passenger-bail`); `0` = only the slow/no-driver/10 s exits |
| `rcbot_empires_vehicle_long_range` | `1` | Long-range vehicle combat: a tank with nothing closer to shoot at fires at visible enemy vehicles up to 5500 units while its driver keeps the route, and a tank hit from up to 8000 units shoots back at the vehicle aiming at it (and drives at it when it has no other goal). `0` = engage only within 3500 units, `2` / `3` = NF / BE only (comparison tests) |
| `rcbot_empires_vehicle_aim_error` | `1.0` | Human-like bell-curve drift and movement aim error scale for vehicle MG and projectile lead against moving infantry and vehicles (`0` = exact aim; stationary buildings exempt) |
| `rcbot_empires_vehicle_arena_mode` | `-1` | Commanderless vehicle-arena purchasing mode (`-1` = auto-detect commanderless maps with VFs such as `emp_vehicletraining_2013` while keeping `as_escort`/`emp_escort` infantry-balanced; `0` = standard CV rules; `1` = force all bots including engineers to buy vehicles) |
| `rcbot_empires_vehicle_buy_weight` | `1.0` | Personality-weighted probability scale for non-engineer bots to buy combat tanks (`hunter` ~0.80, `frontliner` ~0.50, `flanker` ~0.25; scales down when funds are tight and ramps toward `1.0` above 2200 res; negative rolls cool down 45–60 s with `vehicle buy-roll result=skip_infantry`; bypassed for 1st Spawn-APC, first team vehicle, and test forcing; `0` = off) |
| `rcbot_empires_vehicle_cannon_eye` | `1` | Aim turret weapons from the cannon pivot (the game fires every turret weapon at the point the cannon axis hits), resolved once per tick and also used for target sight and the fight movement's fire line; `0` = old aim from hull origin + 90 |
| `rcbot_empires_vehicle_clutter_cost` | `2.5` | Hot zones: extra vehicle route cost per static prop (tree, rock) beyond the first near a nav area centre (at most 3); `0` = off |
| `rcbot_empires_vehicle_danger_cost` | `2.0` | Hot zones: soft extra vehicle route cost multiplier for nav areas near destroyed own vehicles (180 s decay) or known enemy turrets (fair intel), never blocking; `0` = off |
| `rcbot_empires_vehicle_context_steer` | `1` | Context steering at tight passages: scans ahead up to 1100 units along the route for genuine two-sided bottlenecks or lane-grazing obstacles (ignoring lone roadside props beside an open lane), caps lookahead before the passage, aligns onto its axis, brakes actively when arriving off-axis, and scores 16 directions against front-corner traces |
| `rcbot_empires_vehicle_corridor_smooth` | `1` | Clearance-centered elastic corridor spine smoothing in `BuildVehiclePath`: relaxes 50-HU navmesh grid staircases and nudges curves away from inner trees/walls while pinning endpoints, `precisePoints`, and narrow gates (`0` = raw portal polyline) |
| `rcbot_empires_vehicle_crate_reach` | `1` | On an ammo trip a crate whose vehicle route ends more than 850 units from it (or has none) is skipped for 90 s (up to four crates remembered, so two unreachable crates no longer alternate; `stall-escalate who=vehicle reason=crate-unreachable`) |
| `rcbot_empires_vehicle_control_v2` | `1` | VPhysics-aware lateral and longitudinal vehicle controller: path-intrinsic curvature feedforward, envelope yaw-rate damping, `SteeringRest` fast-center snap, 3D `+Y`-hull sidehill crab-angle and pitch-slope braking compensation, lightweight online yaw/brake adaptation, column time-gap following, and wheeled rolling-arc/K-turn arbitration (`0` = legacy) |
| `rcbot_empires_vehicle_flag_capture` | `1` | Vehicles drive onto vehicle-reachable `emp_cap_point` triggers when friendly infantry on foot cannot satisfy `playersRequired` (e.g. commanderless vehicle arenas such as `emp_vehicletraining_2013` or undefended open flags), bounded to a 1–3 vehicle capturer quota while extra tanks hold outer overwatch, caching unreachable infantry-only flags (bunkers, boats, towers) for 30 s, suppressing combat weave for rotatable-turret tanks while capturing, ranking capturers by distance (an APC counts as 3000 HU farther than a tank), defending an attacked own flag only within 12000 HU and with at most two vehicles, letting bots on foot in a vehicle arena take an open flag within 2500 HU before they walk to a distant factory, and holding position if already inside an uncaptured/contested flag (`0` = always hold 1200 HU outside) |
| `rcbot_empires_vehicle_cruise_boost` | `1` | Apply vehicle boost (`IN_SPEED`) on long, obstacle-free, aligned straights for chassis with boost/torqueboost (disabled near passages, curves, edges, combat, CV, or friendly vehicles ahead; `0` = off) |
| `rcbot_empires_vehicle_ctx_ground_slopes` | `1` | Context steering and its passage scan treat level-trace hits on drivable ground (normal z >= 0.7) as free, so a rising slope no longer reads as a wall |
| `rcbot_empires_vehicle_curve_speed` | `1` | Anticipatory curve speed along the route for all chassis using Douglas-Peucker smoothed arc-length Menger curvature (300 HU primary chord ignores small navmesh zigzags on straight roads while catching real corners and multi-segment gate bends; `0` = off) |
| `rcbot_empires_vehicle_deep_water` | `1` | Steering edge checks treat water deeper than the vehicle can ford as a drop (the game drowns a vehicle whose body centre is under water) |
| `rcbot_empires_vehicle_gap_cost` | `3` | Hot zones: extra vehicle route cost (times the segment length) for nav areas within half the vehicle width + 150 units of two different buildings, so vehicles avoid squeezing between buildings when another way exists; `0` = off |
| `rcbot_empires_vehicle_heavy_min_res` | `1350` | Minimum team resources before bots purchase Medium, Heavy, or Artillery chassis (adds automatic `+550` = `1900` buffer when a human is seated as own Commander; Light/AFV remains allowed below this threshold; bypassed during acute base defense; `0` = off) |
| `rcbot_empires_vehicle_highway_cost` | `1` | Map-agnostic geometric terrain-highway cost in `BuildVehiclePath` (all-direction slope/camber `> 4.9°`, neighbor surface roughness, and two-tier `0..380 HU` wide-corridor medial-axis centering across all maps; `0` = off) |
| `rcbot_empires_vehicle_edge_handbrake` | `1` | A vehicle that still rolls forward toward a drop while it wants to stop or back up (factory exit, back-turn) pulls the handbrake until slow; reverse throttle alone did not stop it on downhill factory exits (reverse is locked for a while after the factory spawn) |
| `rcbot_empires_vehicle_steep_ground` | `1` | Vehicle heading and rear checks treat world ground below the vehicle that is steeper than about 37 degrees as unsafe, so back-turns and edge holds do not back onto a slope that slides down to a cliff; rising steep ground still counts. `0` = any ground counts |
| `rcbot_empires_vehicle_hold_brake` | `1` | A vehicle holding at its stand (front, park, staging) brakes to 250 u/s on the last approach, stops actively and pulls the handbrake, instead of coasting past or rolling down a slope |
| `rcbot_empires_vehicle_keep_route` | `1` | When replanning finds no path to the same goal (e.g. after sliding off the route), keep driving the last route instead of heading straight at the goal |
| `rcbot_empires_vehicle_lane_pass` | `1` | Open-road speed-adaptive steering slew damping, smooth replan waypoint handoff, and situational right-hand passing when oncoming friendly vehicles approach along wide non-combat transit corridors (`0` = off) |
| `rcbot_empires_vehicle_mg_no_damage` | `1` | A vehicle MG that fires 1.2 s at a soldier without damage aims at the body on the ground (e.g. a soldier revived lying); after 3 s without damage it takes another target for 10 s |
| `rcbot_empires_vehicle_min_res` | `550` | Minimum team resources before bots purchase combat tanks (adds automatic `+350` = `900` buffer when a human is seated as own Commander; protected team reserve is respected; the 1st Spawn-APC stays allowed below this floor, and without a human Commander the team's very first vehicle needs only `330`; `0` = off) |
| `rcbot_empires_vehicle_missiles` | `1` | Tanks buy the Standard Missile Launcher (fire group 1 only; the NF light tank drops one rear armor plate for the weight limit); the driver selects group 1 against vehicles and buildings, group 2 against infantry |
| `rcbot_empires_vehicle_narrow_cost` | `1500` | Fixed navmesh route cost per area narrower than the vehicle, so short pillar gaps do not beat wide lanes |
| `rcbot_empires_vehicle_path_precision` | `1` | Two-stage coast/proportional curve braking (`50 HU/s` coast band on open roads, `18 HU/s` at tight passages/precise points), chassis-graded `brakeDecel` and heading-error speed cap, plus context-steer bias reset on reverse (`0` = off / legacy braking) |
| `rcbot_empires_vehicle_pitch_limit` | `1` | Hold fire and back off while the target is below the cannon's pitch limits (every chassis has its own minimum range, e.g. NF heavy about 570 units against infantry) |
| `rcbot_empires_vehicle_push_hold_escalate` | `1` | Push hold point before an enemy building uses the aim sight test; a vehicle at the hold without a target for 8 s tries another spot and after two drops leaves the building for 60 s (`0` = legacy) |
| `rcbot_empires_vehicle_route_stall` | `1` | A route drive without 150 units less remaining route or goal distance (or 20 degrees less heading error) in 10 s counts as stuck (reverse, block the edge, replan, escalate; `stall-escalate who=vehicle reason=route-no-progress`), also while the vehicle rocks or turns above the stuck speed; not in the own factory bay |
| `rcbot_empires_vehicle_push_free` | `1` | A stuck vehicle keeps full throttle for 3 s first, then reverses up to 200 units. Also detects a blocked turn on the spot and endless back-turns. `0`: 1.5 s reverse as before |
| `rcbot_empires_vehicle_road_overlay_bonus` | `0.16` | Admissible off-road tie-breaker penalty (`0.0..0.40`) on maps with verified horizontal BSP `LUMP_OVERLAYS` road/track decals (`>= 12` road nav areas; strictly subordinate to clearance & slope safety, zero effect on maps without road overlays; `0` = off) |
| `rcbot_empires_vehicle_runover` | `1` | An armed vehicle runs a soldier over when its MG did no damage in 2 s or he is below the gun, if the straight way (< 1500 units, level, ground ahead) is safe; at most 6 s, then it leaves him for 10 s |
| `rcbot_empires_vehicle_save_tier` | `1` | When Medium or Heavy tank is already researched and funds are moderately close, defer buying a Light/AFV briefly to field the higher tier (disabled during base alert or while Medium/Heavy are locked by `rcbot_empires_vehicle_heavy_min_res`; `0` = off) |
| `rcbot_empires_vehicle_slope_cost` | `1` | Vehicle routes: climbing into a nav area steeper than 20° costs 6× its length, steeper than 30° 20× (times this value); downhill free, nothing closed, so routes go around cover craters; `0` = off |
| `rcbot_empires_vehicle_slope_ground` | `1` | The heading check reads ground rising more than 80 units within its look-ahead as ground when a drivable surface (normal z >= 0.7, rise <= 0.7 x distance) is there, so an uphill route no longer counts as a drop and tanks stop rocking at the foot of a hill |
| `rcbot_empires_vehicle_spread_push` | `1` | Tanks pushing the same enemy building fan out across distinct angular firing lanes spaced at least 420 units apart (claiming spots via `ClaimWaitSpot`) and ease throttle when rolling close behind a friendly vehicle ahead (`0` = legacy) |
| `rcbot_empires_vehicle_spread_wait` | `1` | Each vehicle claims its front support, APC park or staging spot; other vehicles of the team skip spots within 500 units of a claim, so waiting vehicles no longer share one point and wedge into each other |
| `rcbot_empires_vehicle_turret_align` | `1` | Fire once the turret yaw is within 8° (MG on infantry) or 12° (cannon) of the target and the aim is older than 0.4 s, instead of a blind 1.2 s; after 2.5 s fire anyway with a `stall-escalate who=vehicle-aim` line. Chassis without a rotatable turret keep the 1.2 s delay. A fire-group switch holds fire in its tick and the 0.35 s after it; ammo counts span all groups, and a group with only missiles loaded leads at 2300 u/s without drop |
| `rcbot_empires_vehicle_vf_grace` | `90` | Infantry opening: seconds after a team's first finished vehicle factory in a map before its bots start a vehicle purchase; base building, research and infantry go on. Once per map (a rebuilt factory starts no new wait), automatically capped to the opening 360 s match window (late real-economy factories roll out vehicles immediately with `reason=late-match`) and disabled (`reason=map-exempt`) on all `rainbowroad` and `monochromeroad` map variants; a known living enemy vehicle or APC ends it at once; `0` = off. The vehicle test scripts set `0` |
| `rcbot_empires_vehicle_wall_clearance` | `1` | Vehicle route points keep half a width off walls running along the route, centre in narrow lanes, and add a straight approach point before them |
| `rcbot_empires_vehicle_weapon_target_filter` | `1` | Vehicles without armour-damaging ammo (MG-only APCs or tanks with empty cannons/missiles) do not target or push enemy vehicles/buildings, firing their MG at infantry or triggering resupply immediately instead (`0` = legacy) |

</details>

<details>
<summary><strong>🪖 Advanced: Infantry Combat &amp; Tactics</strong> (60 cvars)</summary>

<br>

| Cvar | Default | Description |
|---|---:|---|
| `rcbot_empires_callouts` | `1` | Spot a group or a close enemy for the team (once per team per minute, per bot every 3 minutes) |
| `rcbot_empires_calm_look` | `1` | A bot standing without a route looks toward the last enemy (20 s) or calmly around its facing, not at random points |
| `rcbot_empires_combat_polish` | `1` | Proactive tactical reload outside combat (< 60% clip after 2.5 s without an enemy), asymmetric fire-alignment gate so bots do not fire while turning away, and long-range automatic bursts (> 750 units) |
| `rcbot_empires_combat_v2` | `3` | Combat v2 wave 1: `0` = off (legacy), `1` = `target_keep` counts only while the current target is visible + 0.2 s corner look-trace cache, `2` = bell-shaped aim error with a small settling base error (scoped snipers nearly exact) + steady aim for the guided RPG (no lead), `3` = all (default) |
| `rcbot_empires_defend_patrol` | `1` | Defend/sector spot held 12 s, then the next spot around it (arrive within 100); 0 = 30 s hold, 250 radius |
| `rcbot_empires_enemy_max_dist` | `3000` | A bot on foot takes no enemy player farther away as its target (the current one is kept up to 1.2×); bots in vehicles are not limited. Stops bots on open maps from staring at enemies far across the map; 0 = off |
| `rcbot_empires_fight_cover` | `1` | Reloading, badly hurt or outnumbered: break line of sight to a close safe spot while still fighting |
| `rcbot_empires_fight_odds` | `1` | Weigh visible enemies against nearby teammates: give ground when outnumbered, press in when ahead |
| `rcbot_empires_footstep_speed` | `150` | A bot hears enemy footsteps (within `rcbot_listen_dist`, out of sight) above this speed and turns to them, also with teammates nearby; 0 = generic rule (`rcbot_footstep_speed` 250, never reached in Empires) |
| `rcbot_empires_goal_alert_respect_avoid` | `1` | A defender does not re-pick a base-alert building or an own threatened capture point it just failed to reach (60 s avoid window after `no-path`/`route-ended`/`timeout`); it takes another goal meanwhile and logs `stall-escalate who=goal-roam reason=base-alert-unreachable` once (`0` = legacy re-pick every think) |
| `rcbot_empires_grenadier_rpg` | `1` | A grenadier with rockets keeps 550–1300 units from an enemy vehicle and fires the RPG; at least 400 units from soldiers |
| `rcbot_empires_grenadier_rpg_vehicle_priority` | `1` | A grenadier with rockets breaks off any task (commander orders included) for an RPG shot at an enemy vehicle in sight within 300–2600 units |
| `rcbot_empires_human_tank_spot_priority` | `1` | Friendly Grenadiers on foot within ~3400 HU prioritize enemy vehicles spotted by human teammates (`emp_menu_command 19`/`16`/`18`) with RPG (clear projectile fire-line, blocking grates/walls) or safe mortar arc, while preserving close self-defense (`< 400 HU`) |
| `rcbot_empires_group_push` | `1` | Lets leading push infantry pause for a teammate on the same push goal (`0` = off) |
| `rcbot_empires_health_poll_hurt` | `1` | Empires sends no `player_hurt` event, so the bot compares its own health every think and treats a drop of at least 3 HP (not fall/world damage, not in a vehicle) as a hit; the current enemy counts as attacker only if seen in the last 1.5 s. Wakes up hurt cover, look-at-damage and the engineer damage interrupt (an unseen graze under 20 % keeps the engineer working; a build assignment is never interrupted). `0` = no hit reaction, as before |
| `rcbot_empires_hot_zones` | `1` | Hot zones: 3 deaths on foot within 30 s / 700 units make the spot hot for 90 s (renewed by each death there); routes pay to enter and per unit inside |
| `rcbot_empires_hurt_look` | `1` | A bot hit by a shooter it does not see turns toward the damage origin for 1–1.5 s; seeing an enemy ends the turn at once |
| `rcbot_empires_hurt_switch_far` | `1` | When hit from a damage origin much closer than the locked far enemy (≥ 1100 units), drop the far lock and turn toward the close shooter immediately |
| `rcbot_empires_join_fight` | `1` | Free infantry joins a teammate's fight within 2000 units (max 2 helpers) |
| `rcbot_empires_kill_spawn` | `0` | Deprecated/disabled by default (Wave 1 fair-play: living bots never vanish via kill-spawn); when set to `1`, allows tactical respawn closer to goal (≥ 3800 units closer, 6 s out of combat, tickets > 20 & > 25%, max once per 90 s) |
| `rcbot_empires_build_request_priority` | `1` | Engineers finish a building or wall that was placed on request first (nearest engineer, for 240 s) |
| `rcbot_empires_lmg` | `0` | `1` = every third rifleman carries the light machine gun; `0` = he gets the faction's rifle and keeps his sticky grenades |
| `rcbot_empires_grenadier_mortar` | `1` | Grenadiers fire the mortar at soldiers on foot (450-1800 HU, no teammate within 300 HU of the impact, two rockets kept) and keep the RPG for vehicles, turrets and buildings; the sidearm up close. `0` = RPG against everything |
| `rcbot_empires_ref_standoff` | `500` | Bots that guard or attack a resource point without a refinery stop this far from it, so the refinery can be placed; `0` = at the point |
| `rcbot_empires_infantry_avoid_vehicles` | `1` | A bot on foot that cannot hurt an enemy vehicle goes behind cover when the vehicle sees it within 900 HU, or aims at it within 1800 HU; not under a human order, at most four times in a row |
| `rcbot_empires_engineer_vehicle_walls` | `1` | An engineer puts one wall piece between himself and an enemy vehicle (350-1200 HU) that comes or aims at him, and takes it down when no enemy vehicle was near for 15 s |
| `rcbot_empires_engineer_vehicle_turrets` | `1` | An engineer near an own building puts up an ML turret against an enemy vehicle (700-2800 HU); with all slots used his farthest level 1 MG turret is recycled for it. Needs `rcbot_empires_engineer_turrets` |
| `rcbot_empires_armor_memory` | `90` | Seconds the dynamic class switch remembers the most enemy vehicles known at once when it decides how many grenadiers the team wants; `0` = only what is known now |
| `rcbot_empires_infantry_vehicle_grenades` | `1` | Scouts (sticky stun, ≤ 1200 HU) and riflemen (sticky, ≤ 900 HU) break off a bot order or goal for an enemy vehicle when there is an opportunity: inside throw range, or slow, not aiming at a lone bot, own health ≥ 50 %, no enemy infantry near, at most two teammates on it. Explicit human orders win. `0` = only without order or goal |
| `rcbot_empires_walk_face_route` | `1` | A bot on foot faces its walking direction when its view target stays more than 90° behind it without a current reason. Close fights and fall-backs keep the view on the enemy, a far or just lost enemy or a fresh hit only for 1.5 s. `walk-view`/`walk-backward` log lines (Linux) measure it |
| `rcbot_empires_move_look_own_sight` | `1` | A walking bot turns its view toward the last enemy only if it saw him itself; a teammate's report still sends it there but it keeps looking ahead |
| `rcbot_empires_nav_lookahead` | `1` | Walking navmesh infantry looks smoothly ahead along its route kept level on slopes, holds lost-LOS corners at chest height for 2.5 s, and bounds last-enemy extrapolation |
| `rcbot_empires_navmesh_hurt_cover` | `1` | With a navmesh, losing 35 % of max health within 2 s outside a skirmish takes a short navmesh cover (at most 6 s, then 9 s cooldown; spots sideways, diagonal or back, hidden from the shooter or the damage origin) instead of the old waypoint hide spot, and the bot keeps firing at a visible attacker unless reloading; a director push/hold/defense order pauses for the cover, build, revive, vehicle and commander work suppress it |
| `rcbot_empires_order_move_fire` | `1` | A bot on foot under a commander move order still aims and fires at a visible enemy while it keeps walking (`0` = the order suppresses weapon use) |
| `rcbot_empires_personalities` | `1` | Deterministic per-name personality weights (`frontliner`, `flanker`, `hunter`, `builder`) applied lightly to skirmish range, hurt-cover threshold, side-stepping, objective distance bias, and vehicle purchase cadence (`0` = off) |
| `rcbot_empires_squad_doctrine` | `1` | Dynamic profile-free squad doctrine: complementary infantry `BREACHER`/`OVERWATCH` skirmish & spacing roles, soft multi-engineer `SQUAD_MEDIC_PIONEER`/`LANE_BUILDER_PIONEER` weighting (with strict single-engineer, Home-Bootstrap R1–R5, and human-request guarantees), and combat-vehicle `VANGUARD_BRAWLER`/`STANDOFF_GUNNER` standoff/spread/retreat staggering (`0` = exact neutral 1.0 baseline) |
| `rcbot_empires_revive_getup` | `2` | A revived bot (revived lying) presses duck until it stands (`1` jump, `2` duck, `3` both; jump does not get it up) |
| `rcbot_empires_road_mines` | `1` | Grenadiers on foot lay anti-tank road mines along contested front lanes, flags, resource nodes, and known enemy vehicle routes up to 8 live mines (`0` = off) |
| `rcbot_empires_rpg_guide` | `1` | After an RPG shot the bot keeps primary fire held, the RPG selected and the view on the target until impact (distance / 2000 + 0.4 s, at most 2.5 s): the guided rocket only steers while fire is held (`rpg-guide start/end`); `0` = tap fire |
| `rcbot_empires_scout_binoculars` | `1` | A scout spots an unspotted enemy 1000–4000 units away with the binoculars (per bot every 45 s, per team every 20 s) |
| `rcbot_empires_scout_flank` | `1` | A scout circles to the other side of an enemy a teammate fights (up to 1200 units) |
| `rcbot_empires_scout_hide` | `1` | Scouts equip the Hide skill (`128`) and crouch still in cover without close enemies so Empires stealth activates (`0` = off) |
| `rcbot_empires_select_owned_weapon` | `1` | Switch to owned weapons by `weaponselect`; `0` = old `SetActiveWeapon`, which creates a new weapon with free ammo on every call |
| `rcbot_empires_self_preservation` | `1` | Two teammates killed by the enemy within 8 s / 600 units of a bot: it falls back from the killer or backs off out of the fight for 5 s (20 s cooldown) |
| `rcbot_empires_follow_human_squadleader` | `1` | Squad bots follow a live human squadleader with target-typed offset spacing (240 HU re-close / 140–210 HU offset formation on foot without blocking, 350–420 HU margin when in a non-CV vehicle; excluded when seated in CV, dead, or under a direct order), fighting/building nearby and regrouping after respawn; bot leaders hand squad lead to humans, and pure-bot squads promote a Bot-Engineer to lead (`0` = off) |
| `rcbot_empires_human_order_strict` | `1` | Explicit human commander RTS orders and human squadleader F-menu orders (Move, Guard, Attack, Attack-Target, Cancel) strictly override TeamDirector, auto-building, crate/camera/turret detours, `skirmish_pause_order` and `grenadier_rpg_vehicle_priority`; Move marches directly while firing on the move and anchors 25–30 s on arrival, Guard uses target-typed leashes (~500 HU for buildings, 240 HU re-close / 140–210 HU offset formation for human infantry, 350–420 HU for vehicles), and Attack focuses until destroyed without riflemen/scouts shooting bullets at structures (`0` = legacy) |
| `rcbot_empires_skirmish` | `1` | Side-step and keep an effective distance in a fight instead of running at the enemy (`2` NF only, `3` BE only, for comparisons) |
| `rcbot_empires_skirmish_contact_cover` | `1` | On initial skirmish contact outside close quarters, step into nearby navmesh cover immediately with a ~12 s per-episode cooldown (`0` = cover only when retreating/reloading/hurt) |
| `rcbot_empires_skirmish_continuity` | `1` | A fight ends on distance only after the enemy stayed 2.5 s beyond the leave distance (+250 HU hysteresis), and a new enemy switches the target seamlessly without restarting the fight (`skirmish switch`); `0` = legacy restart |
| `rcbot_empires_skirmish_engage_dist` | `1800` | A visible enemy soldier can start an infantry fight and interrupt an eligible move order up to this distance. The bot then closes to its usual weapon range. `0` uses the weapon band to start fights |
| `rcbot_empires_skirmish_min_dist` | `0` | Minimum close-range standoff distance in HU (`0` = default class/weapon bands from `ComputeSkirmishBand`; `> 0` raises the floor for non-shotgun weapons without blocking active build/flag/revive work) |
| `rcbot_empires_skirmish_pause_order` | `1` | Infantry walking under a move order pauses its route to skirmish when a visible enemy enters its engagement band and resumes the order afterwards (engineers only when hurt or enemy < 800 HU; 22 s no-progress cap; `0` = keep walking) |
| `rcbot_empires_skirmish_squad_alert` | `1` | Ordered infantry without a visible enemy turns its view toward a teammate's fresh fight contact within 1500 units so nearby squadmates react together |
| `rcbot_empires_smart_idle_look` | `1` | Standing infantry scans open sightlines instead of staring into walls (< 140 units), adds subtle idle drift, and lifts noise look to chest height |
| `rcbot_empires_smooth_look` | `1` | Decoupled critically-damped pitch/yaw spring-damper turning and content-based look priorities for infantry (fixes shared pitch/yaw momentum wobble) |
| `rcbot_empires_sniper_aim` | `1` | A bot with a scoped rifle scopes in from about 700 units, waits for the bolt-cycle (`m_flNextSecondaryAttack`) before re-scoping after a shot, crouches, lets its aim settle 0.6–1.1 s on a new target and fires at most every 1.7–2.2 s; the aim itself is unchanged |
| `rcbot_empires_sprint` | `1` | `1`: bots on foot move at full Empires `sv_maxspeed` (368 -> 215 HU/s walk, 320 HU/s sprint) and sprint on long walks (> 1200 HU), human-follow catch-up (> 450 HU), and Scout stun approach without an enemy in view (start at 60 stamina, stop at 25; immediate release before firing/reloading/ducking); `2` also logs stamina and sprint state every 2 s; `0` = never sprint |
| `rcbot_empires_sprint_min_dist` | `1200` | Remaining distance to the goal above which a walking bot sprints |
| `rcbot_empires_squad_cohesion` | `1` | With group push enabled and at least 900 units left to go, waits up to 12 s for a squadmate 700–3000 units behind on the same goal. Wait ends at 500 units or on contact, with a 12 s cooldown after regrouping or timing out. `0` restores the 4.5 s wait for any trailing teammate near the goal |
| `rcbot_empires_tactical_callouts` | `1` | Throttled team callouts for unspotted enemy armor and bot medic requests, plus engineer response to human medic (`emp_menu_command 31`) and vehicle repair (`30`/`32`) voice calls (`0` = off) |
| `rcbot_empires_target_keep` | `600` | Units a newly seen enemy must be closer than the current target before the bot switches (no flicking between enemies firing in bursts) |
| `rcbot_empires_target_switch_reaction` | `1` | A target switch during a fight waits 0.05–0.15 s instead of the first-sight reaction of 0.20–0.55 s |

</details>

<details>
<summary><strong>🛠️ Advanced: Diagnostics, Performance, Offsets &amp; Test-Only</strong> (15 cvars)</summary>

<br>

| Cvar | Default | Description |
|---|---:|---|
| `rcbot_empires_commander_first` | `-1` | Test only: building type the auto commander builds first (0 refinery, 1 barracks, 2 radar, 3 armory, 4 repair, 5 vehicle factory); `-1` = normal order |
| `rcbot_empires_force_offsets` | `0` | Force fixed-offset reads on unknown Linux `server_srv.so` builds (Linux only: `1` = enable on a matching Linux server; guarded by `#ifdef __linux__` and safely ignored with a warning on Windows; see [docs/WINDOWS.md](docs/WINDOWS.md)) |
| `rcbot_empires_placement_force_fallback` | `0` | Test only: force the geometric building placement fallback instead of native Linux placement hooks (`0` = native on Linux / automatic fallback when `CanPlaceNative()` is `Unavailable`, `1` = always exercise geometric fallback) |
| `rcbot_empires_frame_heavy_budget_us` | `2500` | Per-server-tick token-bucket CPU budget (microseconds) for heavy background A\* routes, two-sided `FactoryRoute`, APC staging, flow-field builds, and commander placement scans; excess requests defer cleanly by one tick (+15 ms) while short local combat/evasion paths (<= 600 HU) and aiming run immediately (`0` = unlimited) |
| `rcbot_empires_frame_profile` | `1` | Times think and player move of every bot plus per-subsystem exclusive microsecond counters (`cpu-profile` / `cpu-profile-sub` every 10 s and on level reset/shutdown; subsystems include `us_weapons`, `us_tasks`, `us_schedule`, `us_mod_think`); frames >= 15 ms also log `bot-frame` with the three most expensive bots and the subsystem split of the slowest one (`top_sub=`, `top_other=`); foot path searches >= 20 ms log `nav-path-slow` with their phases (`0` = off) |
| `rcbot_empires_nav_unreachable_cache` | `5` | Seconds a failed foot path search remembers the nav areas it reached; a later search starting inside that set for a goal outside it fails at once instead of walking the whole mesh again (Palmbay one-way drops: 35-80 ms per failed search, up to 9 in one think; `nav-unreachable remember`); `0` = off |
| `rcbot_empires_nav_detour_share_inside` | `1` | Building detours that start inside the building box (bots spawning in a barracks) share the cached cell grid with plans from the same height (ceiling rounded to 4 units) instead of planning alone each time (15-30 ms per plan); `0` = own grid per plan |
| `rcbot_empires_factory_stand_retry` | `0.5` | Seconds before a vehicle buyer in the factory bay repeats a failed stand-spot scan (about 25 ms each; it ran every frame while the bay was occupied); `0` = every frame |
| `rcbot_empires_factory_site_steps` | `1` | The commander's near-base factory/repair-pad ground scans and remote factory-site ground scan run in radial steps of `rcbot_empires_frame_heavy_budget_us` per server frame (eliminating 100–150 ms single-tick placement freezes on large maps); `0` = in one go |
| `rcbot_empires_legacy_stuck_hop` | `0` | `1`: the generic RCBot stuck check taps jump and duck when a bot barely moves (legacy; made working engineers bob up and down) |
| `rcbot_empires_nav_wall_wreck_cache` | `1` | Incremental nav-area obstacle cache for engineer walls, tank wrecks, and buildings keyed by `(entIndex, serial, quantizedBounds, solidFlags, halfWidth)` with a 256-HU nav-area spatial grid and O(1) active-wall exemption filtering (`0` = legacy scan) |
| `rcbot_empires_ray_lookahead_cache` | `1` | Caches valid vehicle repair hull aim points (~0.45 s within 12 HU / 5°) and 1100-HU vehicle passage/lookahead rays (~0.20 s within 45 HU / 8°) while keeping immediate close-collision rays live every tick (`0` = off) |
| `rcbot_empires_test_human_hold` | `0` | Test only: the bot marked by `rcbot_empires_test_human_userid` holds still in its vehicle and makes no calls, like a parked player |
| `rcbot_empires_test_human_userid` | `0` | Test only: the bot with this userid counts as a human for `humans_first` and `buddy_repair` |
| `rcbot_empires_world_snapshot_cache` | `1` | Central per-tick `EmpiresWorldSnapshot` (entities, buildings, walls, vehicles, wrecks, players, staggered slow props/clips), O(1) immutable SendProp/DataMap offset cache, and once-per-update bot PVS caching (`0` = legacy scans) |

</details>

---

## Known Issues

- Empty resource-node push goals now rotate after 45 s clear without enemy contacts or an own engineer nearby, engineers keep nearby objectives/defer far camera trips to closer free engineers, and newly joining field engineers activate Revive in their first life *(verified in short tests; 10-bot/11v11 match effect pending)*.
- In a 10-bot Canyon match, one engineer repeatedly jumped against a resource node while approaching a refinery site. Another struggled to leave through its own refinery walls. Two engineers also tried to place an MG turret on the same spot after radar construction interrupted the first engineer.
- In a 15v15 Canyon match, five NF vehicles became stuck in the crater south of the factory. A BE engineer spent the final seven minutes beside a friendly wall as route requests from that spot repeatedly failed.
- **Draftpick / Empstats count bots as players:** team balance, "numbers not balanced" checks and `!mvp` in these separate SourceMod plugins use all clients in a team and do not skip fake clients, so this has to be fixed there. Until then, put `rcbot_bots_enabled 0` into `cfg/sourcemod/draftpick/draft_begin.cfg` and `rcbot_bots_enabled 1` into `draft_end.cfg` to keep bots out of the draft itself *(untested)*.
- **Infantry stuck spots:** Bots can get stuck inside barracks or vehicles; some `emp_rainbowroad` routes fail.
- **Generated terrain:** On `tg_look4`, an engineer's camera and wall temporarily blocked several navmesh links near the BE starting refinery, delaying an engineer's route to the factory.
- On Crossroads, vehicles have timed out both on the way to the southwest repair-pad entrance and after switching to the final approach.
- Tanks defending a friendly asset and grenadiers mortaring an enemy APC now require a driver/grenadier or teammate sightline *(pending match verification)*.
- **Vehicle jam at Crossroads BE gates:** with many vehicles (22-bot match) BE vehicles can still queue at `be_gate1`; lane entry is improved (`scripts/dev_gate.sh`), the match effect is unmeasured. A single BE heavy still enters `be_gate1` 45–55° skewed from the north-west and scrapes the wall; earlier stuck detection raised give-ups and was not kept.
- **`emp_dmz_b1` economy with few bots:** with 5 bots per team the only engineer used to become commander and leave distant refineries unbuilt; `rcbot_empires_engineer_quota` now promotes a field engineer at its next death (verified in short test plus 10-bot Coast/Palmbay 1x matches; DMZ 10-bot 1x recheck still open).
- **Commander vehicle drowning on `emp_palmbay`:** On the drive to a remote factory site the NF commander vehicle can slide down a slope into the sea near `(12000 6800)` and drown (2 of 4 earlier 1× matches; slope-aware context steering and climb limits are in place and a 12-minute 10-bot 1× run had 0 `cv-lost`).
- **Vehicle stuck spots:** Near repair pads, inside the BE base, at a wall near `(3800 5000)`, and in the palm cluster for NF tanks on `emp_palmbay`.
- **`emp_palmbay`:** Bots capture the boat flags by swimming to a boat ladder and climbing it; in a 10-bot 1x match they climbed onto the deck and started a capture, and no ladder blockage lasted over 20 s, with no APCs lost in water. In 6 single-bot runs one bot stayed at the hull beside the ladder. NF finds no factory spot near its CV and builds remotely; NF commander entry can stall at spawn. Vehicles no longer chain reverse turns while still rolling backwards (the NF CV used to back off a cliff that way); the NF CV once wedged its nose under a static structure beside its refinery and could not back out.
- **`emp_coast`:** Refineries (`Res_Point_1/3`) now build to completion (the work-spot trace filter ignores non-solid `emp_resource_point` placement volumes as well as vehicle-only building proxies), and vehicles now use map-load NavMesh clearance distance-fields, curved turning-arc tentacles, Pure-Pursuit lookahead, throttle-crawl stall detection, and bounded local curved escape with open-trail backtracking (live playtest verification pending); the center bunker upper-floor/ladder area `(725 1798 824)` can still stall infantry occasionally.
- **`emp_rainbowroad`:** Refinery turret placement is intermittent, and the Bill Nye jeep occasionally drives off edges.
- **Blocked vehicle exits:** A bot boxed in on all sides stays seated and retries exiting every ~15 s.
- **Platform coverage:** Core bot gameplay (navigation, combat, captures, commander seat handover, SendProp/DataMap economy/research/refineries/vehicle armor, and non-refinery commander base building via the additive geometric placement fallback when `CanPlaceNative()` returns `Unavailable`) works on both 32-bit Linux and Windows dedicated servers, though full multi-match testing has been on Linux; remaining Linux-only fixed-offset features stay off on Windows — see [docs/WINDOWS.md](docs/WINDOWS.md) and [docs/FAQ.md](docs/FAQ.md).

---

## Build

**Requirements:** Git, Python 3 with [AMBuild][], GCC with 32-bit support, plus Source SDK 2013, Metamod:Source, SourceMod, and the HL2SDK manifests (e.g. in a sibling `../rcbot2-deps` checkout).

```sh
SDK_ROOT="../rcbot2-deps/alliedmodders" \
MANIFEST_DIR="../rcbot2-deps/hl2sdk-manifests" \
scripts/build_empires.sh
```

The script prints the resulting `.so` path.

- **Metamod compatibility:** The `alliedmodders/metamod-source` submodule is pinned to `1.12-dev` (API 16) so builds load on Metamod 1.11, 1.12, and 2.0. Avoid Metamod 2.0 (`master`) headers when building for 1.11/1.12 servers, or loading fails with `Plugin requires newer Metamod version (17 > 16)`.
- **CI:** GitHub Actions builds Linux and Windows on every push ([Actions](../../actions/workflows/build.yml)).

---

## Development

Copy `scripts/dev.local.example` to `scripts/dev.local` and point `EMPIRES_TEST_SERVER` at an isolated test server with the addon installed. For contributor and agent workflows, see [AGENTS.md](AGENTS.md), [docs/OPEN_WORK.md](docs/OPEN_WORK.md) and the [wiki](wiki/README.md).

> [!IMPORTANT]
> Tank shells and mortars only work at `DEV_TIMESCALE=1` — with fast-forward enabled they detonate at the muzzle.

<details>
<summary><strong>Test & benchmark scripts</strong> (<code>scripts/</code>)</summary>

<br>

| Script | Purpose |
|---|---|
| `scripts/dev_build.sh` | Incremental cached build |
| `scripts/dev.sh <map> <bots> <minutes>` | Build, deploy, run match, and summarize. A nonempty `DEV_ROSTER` sets the bot count for the run and its health check. Bots get their generated faction names (see [Bot names](#bot-names)); `DEV_BOT_NAMES=fixed` numbers them per team instead (`NF_01`, `NF_02`, …). `DEV_SERVER_CFG="cmd;cmd"` runs the server with the test `server.cfg` minus `testing.cfg` plus these commands as its config, so economy cvars already apply when the map creates the start resources (`dev_team_match.sh` with `DEV_REAL_ECON=1` and `dev_econ.sh` use it). A server exit while the recorder finishes counts as a failed run. Crash checks ignore Linux minidumps from Steam WebHelper or a Source server launched on a different port. Run options (`DEV_UNTIL`, `DEV_EXPECT`, `DEV_FAIL`, `DEV_TIMESCALE`, `DEV_ROSTER`, `DEV_PRE`, `DEV_CMDS`, `DEV_PORT`) |
| `scripts/dev_check.sh` | Parallel regression suite (~1 min): offline unit tests, commander chain, long move, repair pad (repair and refit command sent on the same vehicle), turret, revive (`DEV_SKIP_UNIT_TESTS=1` skips the unit tests). Stops before building or starting servers if its temporary log directory cannot be created. |
| `scripts/dev_quality.sh` | Automated bot quality & bug-hunting suite backed by `scripts/dev_quality_audit.py`: `--audit RUN_DIR` checks a saved run (combat encounters `< 600 HU` without death, sniper scope, `no-armour-weapon`, CV retreat distance, refinery escort distance, field class-switch suicides, vehicle clumping, goal-roam/reload loops, stuck/idle shares, action-owner conflicts & command clobbers, `stall-escalate` breakdown, `MATCH_FLOW.md`, CPU spikes ≥ 15 ms); `--compare BASE NEW` diffs two runs; `fast` runs `dev_check` + two-tank gate + refinery escort + 2v2 skirmish; `match [map] [min]` runs a 10-bot 1× real-economy match + audit (`TEAM_BOTS=30` for 15 vs 15); `full [min]` runs `fast` plus 10-bot real-economy matches across Crossroads, Palmbay, and Canyon into a single report. |
| `scripts/dev_quick.sh [map] [min]` | Short targeted run with few bots and instant purchase (`QUICK_*`, `QUICK_FAIR=1`) |
| `scripts/dev_team_match.sh [map] [min]` | 10-bot match at 1× with team-director metrics (`DEV_REAL_ECON=1` forces production economy rules instead of the test server's fast economy). A failed match returns a failure status even when its log is available. Use `scripts/dev_team_match.sh --summarize RUN_DIR` to read the same metrics from a saved run and display its recorder table if available. Both end with the match-flow check against `MATCH_FLOW.md` (milestones and standing rules per team, measurement only). |
| `scripts/dev_econ.sh`, `dev_buy.sh` | Economy to first driven vehicle / purchase-only check |
| `scripts/dev_threat_ab.sh [map] [min] [pairs]` | A/B for `rcbot_empires_threat_map`: 10-bot matches at 1× under real economy rules, map off/on alternating (default emp_crossroads, 18 min, 1 pair), then one table: map cost (µs per update), hurt cover (start, retreat, none, died in cover), engineer stalls at enemy vehicles, kills, STUCK, idle, MATCH_FLOW. `--summarize RUN_DIR…` reads saved runs |
| `scripts/dev_vf_drive.sh`, `dev_turn.sh`, `dev_vehicle_obstacle.sh`, `dev_drive_bench.sh` | Factory exit & driving, steering/braking, obstacle handling, and parallel 1× A/B full-map driving benchmark (`--summarize`) |
| `scripts/dev_orders.sh`, `dev_cmdorders.sh` | UI-style orders / bot commander's own orders |
| `scripts/dev_vehicle_grenade.sh [map]` | Scout sticky stun and rifleman sticky on a parked enemy tank (1x, about 2 min) |
| `scripts/dev_wallwalk.sh [walls] [spacing] [lift] [yaw_step] [map] [nf\|be]` | A bot on foot crosses unfinished engineer walls: single, behind or inside each other, higher ones (`lift`), or a chain side by side (negative spacing); `wall-walk passed over=1` = jumped, `over=0` = went round (1x, about 30 s) |
| `scripts/dev_cvwalk.sh [nf\|be]` | The bot Commander drives its vehicle once, then four bots on foot walk straight at it from each side and have to go round; wanted: 4x `commander-move result=COMPLETE`, no `hit=emp_*_commander` (1x, about 1 min) |
| `scripts/dev_anti_vehicle.sh [map]` | Enemy tank against soldiers without a weapon for it: cover, engineer wall and its removal; `AV_TURRET=1`: ML turret in place of an MG turret, and `targets` (1x, about 2 min) |
| `scripts/dev_request.sh [map] [timescale]` | A bot counted as human asks the NF bot commander for all eight buildings in team chat, then bots are renamed; `targets`, `orders`, `research`, `rec <class>` and `menu <n>` (SquadControl request menu) via `REQUEST_WORDS`; `REQUEST_WORDS="rax;vf"` for single words, `REQUEST_REAL_ECON=1` for the refusals (1x, about 4 min) |
| `scripts/dev_engibot.sh`, `dev_turret.sh`, `dev_revive.sh`, `dev_heal.sh`, `dev_seismic.sh` | EngiBots, turrets (`DEV_TURRET_UPGRADE=1`), revive, teammate healing, seismic throws at a barracks |
| `scripts/dev_deploy.sh [map] [timescale]` | Three-part refinery wall, then a camera behind it (`DEPLOY_MODE=1` camera/radar only, `2` walls only; `DEPLOY_RANK=1` ranks the engineer up: two turrets, camera and radar) |
| `scripts/dev_gate.sh [east\|west] [runs] ["B cvars"]` | Two BE vehicles drive through a Crossroads BE base exit at once, 4×, ~1.5 min per batch; A/B with cvars for every second run; `GATE_VEHICLES=1` drives a single vehicle (skewed gate entry of the BE heavy) |
| `scripts/dev_lawliet.sh [map] [min]` | Forced NF Lawliet rush on the BE CV at 1× (`LAWLIET_ROSTER`, `LAWLIET_REAL_VF=1`) |
| `scripts/dev_repaircall.sh [map] [timescale]` | Humans first for repair: a bot marked as human holds still in its damaged tank, a bot tank calls for repair; the human tank is repaired first |
| `scripts/dev_navgen.sh <map>` | Generate a map's navmesh on the test server with all available CPUs eligible by default (set `RCBOT_CPUS` to restrict affinity). Each sample shares its vertical clearance trace across four corners. Area merges use indexed incoming ground links and report elapsed time and candidate counts. |
| `scripts/update_rcbot2.sh`, `update_rcbot2.ps1` | Zero-dependency dedicated-server updaters for Linux (`bash`) and Windows (PowerShell 5.1+/7+) with SHA-256 verification, owner-config preservation (`*.default`), SourceMod auto-detection, `--check`/`--rollback`, and automation hooks (also attached to GitHub Releases; see [docs/UPDATING.md](docs/UPDATING.md)) |
| `scripts/run_updater_tests.sh` | Offline self-test suite for `update_rcbot2.sh` and static parity checks for `update_rcbot2.ps1` (pass `--live` to also probe live GitHub `--check`; included in `run_unit_tests.sh`) |
| `scripts/run_unit_tests.sh` | All 82 offline unit tests in parallel (~5 s, needs only a C++17 compiler and python3; also run by CI) |
| `scripts/run_*_tests.sh` | Unit tests for individual headers |

</details>

<details>
<summary><strong>Navmesh tools, diagnostic commands & test cvars</strong></summary>

<br>

**Navmesh tools (`tools/`, Python 3 + Pillow, reads `.nav`/`.bsp` only):**
- `tools/nav_overview.py <map>.nav --bsp <map>.bsp --output out.png` — top-down navmesh render; supports `--crop x0,y0,x1,y1`, `--terrain` (slopes), `--props` (static props), `--vehicle-width 284` (narrow bottlenecks), and `--log server.log [--userid N]` (stuck marks & driven track).
- `tools/check_nav.py` — verifies that spawns, buildings, and resource points sit on the main mesh component.

**Diagnostic console commands (`rcbotd …`):**
- `empires_nav_scan x y z x2 y2 z2 [vehicle-width]` — route and hull checks between two points. Supply a width in map units to check vehicle routing and whether an active vehicle clip blocks the direct segment. Requires at least one bot on the server to load the mesh.
- `empires_test_commander_move bot <userid> x y z` — send a move order to a single bot.
- `empires_test_kill_zone <x> <y> <z> <radius> [team]` — kill every bot (of that team) on foot that walks into the circle, to test hot zones; radius 0 disarms.
- `empires_test_near_death <bot_userid> [deaths=2] [threat_dist=800]` — record teammate deaths beside a bot, killed from ahead of its facing, to test self-preservation.
- `empires_test_exit_block <userid> [passenger]` — box in a vehicle to test blocked exits.
- `empires_test_bring <bot_userid> <target_userid> [dist]` — put a bot beside another player or its vehicle (nearest navmesh point).
- `empires_vehicle_obstacle [ahead] [lateral] [speed] [model]` — place a prop on a driver's route.

**Internals, test-only & experimental cvars:**
- `rcbot_empires_vehicle_debug_team 2|3` (restrict vehicle purchases to one team).
- `rcbot_empires_nav_detour_fast` (default `1`, listed above): building detour planning evaluates grid cells only when the search reaches them, shares them per building for 15 s across all bots, looks for the start cell only near the entry and stops A* at the first clear exit (same exit rule as before). Rainbowroad, 22 bots, 8 minutes: plans over 50 ms 96 → 0, longest 115 → 27 ms, planning time 22.2 → 2.2 s. `0` = old full-grid planner, `2` = plan both and log `nav-detour-compare`.
- `rcbot_empires_vehicle_wall_clearance` / `rcbot_empires_vehicle_narrow_cost` (defaults `1` / `1500`, listed above): route points keep half a width off walls running along the route (angled ahead walls do not count), centre in narrow lanes, and add a straight approach point (within 90 HU, 8 s fallback).
- `rcbot_empires_vehicle_context_steer` / `rcbot_empires_vehicle_curve_speed` (defaults `1`, listed above): arc-length Menger curvature speed regulation for all chassis plus lookahead passage detection (up to 1100 units, including static props and gate pillars) and active approach braking. Crossroads 1× Lawliet APC: 5 → 0 stuck reversals, NF gate 113.0 → 30.3 s, BE base 155.4 → 72.7 s; east gate two-vehicle test: 6/6 passes, 6 reversals, 0 give-ups (down from 51 → 28 → 9/6). Logs `vehicle ctx-steer` and `vehicle tight`.
- `rcbot_empires_vehicle_maneuvers`, `rcbot_empires_vehicle_turn_test` (experimental driving, default `0`; measurements in [docs/OPEN_WORK.md](docs/OPEN_WORK.md)).
- `rcbot_analysis_start` records bot telemetry ([EMPIRES_ANALYSIS_RECORDER.md](EMPIRES_ANALYSIS_RECORDER.md)).
- Game-server internals: [reverse-engineering/](reverse-engineering/).

</details>

---

## License & Credits

Licensed under [AGPL-3.0](LICENSE), like RCBot2: if you run a modified version on a server, its source code must be available to players. `rcbot/logging.{h,cpp}` is released separately under the [BSD Zero Clause License](https://spdx.org/licenses/0BSD.html).

Based on [RCBot2][rcbot2] by **Cheeseh** and its [fork by APGRoboCop][rcbot2-fork].

Special thanks to **Neoony** for helpful Empires performance/caching pointers and navigation/multiplayer edge-case observations that inspired several independent clean-room improvements.

<details>
<summary>RCBot2 upstream contributors</summary>

- Founder — Cheeseh
- Bot base code — Botman's HPB Template
- Linux Conversion and Waypointing — [APG]RoboCop[CL]
- TF2 support and enhancements — Ducky1231/Pongo
- SourceMod and AMBuild support — nosoop
- Synergy, TF2, MvM, CSS and AMBuild support — Anonymous Player/caxanga334
- TF2 Classified support — Technochips
- TF2 additional gamemodes support — RussiaTails
- Linux Black Mesa and SDK2013 mathlib fix — Sappho
- Dystopia support — Soft As Hell
- DoDS and main config support fixes — DNA.styx
- Major waypointer for TF2 — LK777, RussiaTails, Witch, Francis, RevilleAJ, Waffle033
- Major waypointer for DoDS — INsane, Gamelarg05, genmac
- Miniz compression — Rich Geldreich and Tenacious Software LLC

</details>

[empires]: https://empiresmod.com/
[rcbot2]: http://rcbot.bots-united.com/
[rcbot2-fork]: https://github.com/APGRoboCop/rcbot2
[mms]: https://www.sourcemm.net/
[AMBuild]: https://wiki.alliedmods.net/AMBuild
