# Cvars

Sources: `utils/RCBot2_meta/bot_cvars.cpp` (authoritative code definitions/defaults), `utils/RCBot2_meta/bot_empires_vehicle.cpp`, `bot_navmesh_api.cpp`, `bot_empires.cpp`, `scripting/rcbot2_empires.sp` (15 `sm_rcbot_*` cvars), and [README.md](../README.md#settings) (**Single Source of Truth** for player-facing and tuning cvar tables). Refresh check: `rg '^ConVar rcbot_empires_' utils/RCBot2_meta/`.

**Single Source of Truth:** For up-to-date server admin and tuning tables (including all 15 SourceMod `sm_rcbot_*` cvars and recently added `rcbot_empires_*` tuning cvars), see [README.md](../README.md#settings). In code, **228** `rcbot_empires_*` cvars currently exist (`196` in `bot_cvars.cpp`, `28` in `bot_empires_vehicle.cpp`, `3` in `bot_navmesh_api.cpp`, `1` in `bot_empires.cpp`). This wiki page focuses on mapping cvars to their reading source files plus test/development switches; if a default here ever differs from `README.md` or C++, the C++ source wins. Set cvars on the server console, in `server.cfg`, or with `DEV_PRE="cvar value;..."` in the dev harness.

## Bot names

| Cvar | Default | Meaning | Read in |
|---|---:|---|---|
| `rcbot_empires_bot_name_tag` | [AI] | Tag in front of generated names (`[AI] M. Berg`, initial + surname from the faction's list); empty = no tag. A change renames bots with generated names at once. | `bot.cpp` |
| `rcbot_empires_bot_names` | "" | Optional comma-separated custom name list for normal bots (prefixed with `rcbot_empires_bot_name_tag`); empty = built-in faction lists. A change renames bots with generated names at once. | `bot.cpp` |

## Commander

| Cvar | Default | Meaning | Read in |
|---|---:|---|---|
| `rcbot_empires_auto_commander` | 1 | One bot per team takes the Commander seat, builds the base and assigns engineers; yields the seat to a human who sits in or uses the CV. | `bot_empires_commander_economy.cpp`, `bot_empires.h` |
| `rcbot_empires_commander_vote` | 1 | During pre-round commander voting on CV maps (requires `rcbot_empires_auto_commander 1`), one bot per team opts in (`emp_commander_vote_add_in`) and team bots vote for it unless any human applies (`DT_PlayerResource::m_bWantsCommand`) or holds priority; drops out immediately if a human applies later. Elected bots spawn straight into CV seat 1; falls back to the normal walk-in path if voting is off or expired. | `bot_empires_commander_economy.cpp`, `bot_empires_commander_vote.h` |
| `rcbot_empires_build_requests` | 1 | Bot commander builds what a player of its team asks for with one word in team chat, near the player, and answers in team chat. | `bot_empires_build_request.cpp` |
| `rcbot_empires_commander_engineer` | 1 | The auto-commander seat goes to the team's first Engineer bot (Repair role); it leaves the CV to finish nearby buildings when no other engineer is close and idle. | `bot_empires_commander_economy.cpp` |
| `rcbot_empires_apc_retreat_hull` | 0.6 | Hull share below which the spawn APC retreats to a repair pad (tanks 0.4); it also leaves a park spot where it lost 15 % of hull and armor within 15 s. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_commander_orders` | 1 | Seated bot commander orders its free attackers (attack location) per team-director role. | `bot_empires_commander_orders.cpp` |
| `rcbot_empires_commander_drive_from` | 1000 | Distance beyond which the commander drives the CV towards a building before leaving it to build. | `bot_empires_commander_economy.cpp` |
| `rcbot_empires_commander_boomtank` | 1 | Commander drives the CV over enemy infantry inside the base zone: 0 off, 1 on except rainbowroad maps, 2 everywhere. | `bot_empires_commander_economy.cpp` |
| `rcbot_empires_commander_build_lift` | 1 | Lift the commander's `emp_build` request above the ground (turrets 14, other buildings 10 units) so bot buildings stand where a human commander's do. | `bot_empires_commander_economy.cpp` |
| `rcbot_empires_commander_far_core` | 1 | A commander who is the team's only engineer builds a core building just outside its zone (up to zone + 1500) after ~20 s without a free engineer. | `bot_empires_commander_economy.cpp` |
| `rcbot_empires_escort_standoff` | 500 | The commander's escort sends the engineer to a navmesh point this far beside a distant resource point instead of its centre, so he does not block the refinery site (friends must stand >= 250 HU away). | `bot_empires_commander_economy.cpp` |
| `rcbot_empires_factory_builders` | 2 | Engineers the commander dispatches to an unfinished vehicle factory at once (nearest free/preemptable first). | `bot_empires_commander_economy.cpp` |
| `rcbot_empires_factory_gap` | 300 | Ground gap in units kept between the vehicle factory and other own buildings (rotated footprints); 0 = off. | `bot_empires_commander_economy.cpp` |
| `rcbot_empires_cv_max_climb` | 22 | Commander CV routes avoid navmesh areas steeper than this many degrees (0 = no limit). | `bot_empires_commander_economy.cpp`, `bot_navmesh_api.cpp` |
| `rcbot_empires_cv_no_path_stop` | 1 | A commander CV drive with no vehicle path ends (`stall-escalate who=cv stage=3 reason=no-path`) instead of driving straight at the goal. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_research_doctrine` | -1 | Commander research doctrine (`-1` random per match among `1..3`, `0` legacy, `1` Bio+Chem, `2` Electrical+Rail/Homing, `3` Physics+Plasma/Fission); bots build custom tank loadouts matching unlocked tech. | `bot_empires_commander_economy.cpp/.h`, `bot_empires_vehicle_loadout.h` |
| `rcbot_empires_vote_follow_humans` | 1 | Bots follow human `emp_kick_commander` kick-vote majorities (`>= 50%` of connected humans on the team) and hold off re-entering the CV for 90 s. | `bot_empires.cpp`, `bot_empires_commander_economy.cpp`, `bot_plugin_meta.cpp` |
| `rcbot_empires_commander_first` | -1 | Test: building type built first (0 refinery, 1 barracks, 2 radar, 3 armory, 4 repair, 5 vehicle factory), -1 = normal order. | `bot_empires_commander_economy.cpp/.h` |

## Engineers and EngiBots

| Cvar | Default | Meaning | Read in |
|---|---:|---|---|
| `rcbot_empires_engineer_quota` | -1 | Field engineers per team (seated commander not counted): -1 = auto `max(1, (players + 2) / 4)`, raised by `rcbot_empires_squad_engineers`; N = fixed, 0 = off. Below quota, one bot is picked for engineer; the switch is sent at its death and stays pending while it lives (`class-switch`). | `bot_empires_team_director.cpp` |
| `rcbot_empires_dynamic_classes` | 1 | Normal bots dynamically switch classes on their next death based on team needs (anti-armor Grenadiers against enemy vehicles, trimming excess Scouts/Engineers into Riflemen/Grenadiers, factoring in human teammates; 0 = off). | `bot_empires_team_director.cpp` |
| `rcbot_empires_squad_engineers` | 2 | Engineers per bot squad (a squad of n bots wants `min(2, (n + 1) / 2)`), filled first; a bot picked for it within 20 s of its spawn or 1200 units of an own spawn respawns at once as engineer (`class-switch kill`). 0 = team quota only. | `bot_empires_team_director.cpp` |
| `rcbot_empires_engineer_max_share` | 40 | Most field engineers per team in percent of its players (10: 4, 15: 6), never below the auto quota; surplus engineers switch at their next death (`class-switch dynamic … reason=engineer-cap`). Only with `rcbot_empires_engineer_quota -1`; 0 = no limit. | `bot_empires_team_director.cpp` |
| `rcbot_empires_use_build` | 1 | Soldiers build/repair an own unfinished building or turret within 1000 units with +use when no own engineer is within 450 units, at most 3 per building (`use-build`). | `bot_empires_use_build.cpp` |
| `rcbot_empires_engineer_first_perk_now` | 1 | An engineer's slot-1 perk (repair/revive) is active from its first life, as if picked before spawning. | `bot_empires.cpp` |
| `rcbot_empires_engineer_holster_kit` | 1 | Engineers holster the engineer kit/calculator back to an owned firearm while walking between tasks and immediately on spotting an enemy or taking fire (`0` = off). | `bot_empires.cpp`, `bot_empires_engineer.cpp`, `bot_empires_skirmish_logic.h` |
| `rcbot_empires_vehicle_vf_grace` | 90 | Seconds after a team's first finished vehicle factory in a map before its bots start a vehicle purchase (infantry opening; base building, research and infantry go on). Once per map, automatically disabled (`reason=map-exempt`) on all `rainbowroad` and `monochromeroad` map variants; a known living enemy vehicle or APC ends it at once; 0 = off. Vehicle test scripts run with 0. | `bot_empires_team_director.h/.cpp`, `bot_empires_vehicle.cpp` |
| `rcbot_empires_tank_escort` | 1 | One free engineer per team follows an own driven tank within 3000 HU about 350 HU behind it and repairs it when it stands damaged. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_engineer_turrets` | 1 | Repair-role engineers build MG and ML turrets on the front side of own refineries. | `bot_empires_turret_build.cpp`, `bot_empires_commander_economy.cpp` |
| `rcbot_empires_engineer_deployables` | 3 | Bits: 1 camera (plus radar with a second detection slot) behind the refinery wall, 2 three-part wall on the refinery's enemy side. | `bot_empires_deployables.cpp` |
| `rcbot_empires_engineer_help_human` | 2 | With a human commander, up to this many engineer bots per team build/repair unfinished or damaged buildings near the CV on their own (0 = only on the commander's guard order). | `bot_empires_engibot.cpp`, `bot_commands.cpp`, `bot_empires.h` |
| `rcbot_empires_engibot` | 1 | Commanders can buy base engineer bots with `/buildengibot`; setting `0` kicks active EngiBots (separate from `rcbot_bots_enabled`). | `bot_empires_engibot.cpp` |
| `rcbot_empires_engibot_cost` | 100 | Team resources per EngiBot. | `bot_empires_engibot.cpp` |
| `rcbot_empires_engibot_limit` | 2 | Maximum EngiBots per team (0-8). | `bot_empires_engibot.cpp` |
| `rcbot_empires_engibot_leash` | 2500 | EngiBots work only within this distance of their team CV (else their first spawn). | `bot_empires_engibot.cpp` |
| `rcbot_empires_engibot_max_humans` | 0 | Auto-disable `/buildengibot` and kick active EngiBots when at least this many human players are connected (0 = no limit; respects `rcbot_ignore_spectators`). | `bot_empires_engibot.cpp` |
| `rcbot_empires_engibot_names` | Builder Bob,Fix It Felix | Comma-separated custom names for bought EngiBots (extra ones fall back to `EngiBot NF/BE <n>`). | `bot_empires_engibot.cpp` |
| `rcbot_empires_engibot_respawn_time` | -1 | Custom respawn delay in seconds for EngiBots (`-1` = game default, `>= 0` = override respawn timer). | `bot_empires_engibot.cpp` |
| `rcbot_empires_engibot_build_rate` | 1.0 | Build and repair speed duty-cycle factor for EngiBots (`0.1` to `1.0`; `1.0` = full native kit rate). | `bot_empires_engibot.cpp`, `bot_empires_engineer.cpp`, `bot_empires_vehicle.cpp` |
| `rcbot_empires_engibot_free_tickets` | 1 | `1` = EngiBots consume 0 net team tickets (immediately refunds `+1` ticket on finite-ticket respawns; stays dead at `0` tickets so a lost round still ends); `0` = normal ticket cost. | `bot_empires_engibot.h`, `bot_empires_engibot.cpp`, `bot_events.cpp`, `bot_plugin_meta.cpp` |
| `rcbot_empires_engibot_start_count` | 0 | Free EngiBots spawned once per round/map per team (`0`–`rcbot_empires_engibot_limit`) once a non-EngiBot player joins that team, or immediately for both teams when `rcbot_wait_for_human_team 0` (respects `rcbot_empires_engibot`, `max_humans`, `names`, `limit`). | `bot_empires_engibot.h`, `bot_empires_engibot.cpp` |
| `rcbot_empires_cv_repair_threshold` | 0.5 | Unsolicited auto-repair of the Command Vehicle starts below this hull share (or armor side `< 0.25`), repairing with hysteresis up to `0.90` (`1.0` when idle or on explicit Guard order). | `bot_empires_vehicle.cpp`, `bot_empires_engibot.cpp` |
| `rcbot_empires_human_order_strict` | 1 | Explicit orders from a human Commander or human Squadleader (`CEmpPlayer+0x152d`) strictly override TeamDirector, auto-building, and side tasks, with target-typed Guard leashes (`0` = legacy). | `bot_empires.cpp`, `bot_empires_commander_orders.cpp`, `bot_empires_team_director.cpp` |
| `rcbot_empires_follow_human_squadleader` | 1 | Squad bots follow a live human squadleader with tight target-typed offsets (infantry 140–210 HU / re-close > 240 HU; vehicles 350–420 HU) and hand squad lead to humans (`0` = off). | `bot_empires.cpp`, `bot_empires_squad_runtime.cpp` |
| `rcbot_empires_allowed_classes` | 0,1,2,3 | Comma-separated allowed infantry classes for normal bots (`0`=Scout, `1`=Rifleman, `2`=Grenadier, `3`=Engineer). | `bot_empires.cpp`, `bot_empires_team_director.cpp/.h` |
| `rcbot_empires_min_scouts` | 0 | Minimum Scouts per team (`0` = automatic). | `bot_empires_team_director.cpp/.h` |
| `rcbot_empires_min_riflemen` | 0 | Minimum Riflemen per team (`0` = automatic). | `bot_empires_team_director.cpp/.h` |
| `rcbot_empires_min_grenadiers` | 0 | Minimum Grenadiers per team (`0` = automatic). | `bot_empires_team_director.cpp/.h` |
| `rcbot_empires_min_engineers` | 0 | Minimum Engineers per team (`0` = automatic). | `bot_empires_team_director.cpp/.h` |
| `rcbot_empires_chat_revive` | 1 | Saying `revive`/`!revive` in **squad chat only** (SquadControl Plus `say_squad` or `say_team ;...`) while dead prompts a living Engineer bot in the squad to fire Squad Revive (4/6/8/10 points for 1–4 dead squadmates; temporarily promotes the Engineer and restores lead if the dead human is SL; reports points still needed in squad chat and retries up to 20 s). | `bot_empires.cpp`, `bot_empires_vacancy_revive.h`, `bot_plugin_meta.cpp` |
| `rcbot_empires_bot_squad_cohesion` | 1 | Pure-bot squads stick together on unified team-director role/objective and regroup within `520 HU` of their bot squad leader. | `bot_empires.cpp`, `bot_empires_team_director.cpp`, `bot_empires_objective.cpp` |
| `rcbot_empires_bot_squad_powers` | 1 | Bot squad leaders autonomously trigger class squad powers (Revive, Instant Heal, Armor, Charge, Damage, Recon) while keeping a 4-point reserve for human squadmates. | `bot_empires.cpp` |
| `rcbot_empires_guard_drive_empty_tank` | 1 | Ordering a bot to Guard an empty friendly combat tank makes it reply vocally (`Roger that!`), enter as driver, and preserve the custom loadout. | `bot_empires_vehicle.cpp`, `bot_empires.cpp` |
| `rcbot_empires_horn_boarding` | 1 | When a human driver honks (`emp_activate_vehichorn`), nearby bots on foot board free passenger seats (squad first, then team within `1400 HU`) and disembark at combat, hotspots, front stops, or low vehicle hull. | `bot_empires_vehicle.cpp`, `bot_empires_human_feel.h`, `bot_plugin_meta.cpp` |
| `rcbot_empires_vehicle_human_handover` | 1 | Bot drivers leave their tank for a human passenger automatically after 5 s in unarmed 2nd-seat combat tanks, or immediately in any non-CV vehicle via chat (`drive`/`get out`/`swap`). | `bot_empires_vehicle.cpp`, `bot_empires.cpp`, `bot_empires_human_feel.h` |
| `rcbot_empires_max_chassis_tier` | 3 | Highest vehicle chassis tier bots may purchase (`0`=Jeep only, `1`=APC/Light/AFV, `2`=Medium, `3`=Heavy); respects native VF restrictions and falls back on chassis privilege blocks. | `bot_empires_vehicle.cpp`, `bot_empires_vehicle_loadout.h` |
| `rcbot_empires_rifle_crouch_fire` | 1 | Riflemen crouch to stabilize LMG (`>= 220 HU`) and stationary mid/long-range rifle bursts (`>= 420 HU`). | `bot_empires_skirmish.cpp`, `bot_empires_skirmish_logic.h` |
| `rcbot_empires_nav_prop_avoid` | 1 | Enable local hull-sensor prop/tree avoidance (`72 HU` lookahead) in the navmesh path follower. | `bot_navmesh_follower.cpp` |
| `rcbot_empires_vehicle_clutter_cost` | 2.5 | Vehicle nav-area cost multiplier around clustered static props/trees (raised from `1.0`). | `bot_navmesh_api.cpp` |
| `rcbot_empires_vacancy_revive` | 1 | Bots may run the death-vacancy Engineer Mass Revive transaction (promote/revive/restore) once per vacancy epoch. | `bot_empires.cpp` |

## Infantry combat

Added 2026-11-23 in `bot_empires_skirmish.cpp` (item 3.25). Measured in two paired 15-minute 10-bot `emp_crossroads` matches
(all on vs. all off): no new stalls, no crashes, kills 28 vs. 24.

| Cvar | Default | Meaning | Read in |
|---|---:|---|---|
| `rcbot_empires_health_poll_hurt` | 1 | Empires sends no `player_hurt`; the bot compares its health each think and reacts to a drop of at least 3 HP (not world/fall damage, not in a vehicle). The attacker is the current enemy if seen in the last 1.5 s. | `bot_empires.cpp` |
| `rcbot_empires_navmesh_hurt_cover` | 1 | With a navmesh, damage outside a skirmish takes a short navmesh cover (at most 6 s) instead of the legacy hide spot, and the bot keeps firing at a visible attacker unless reloading. | `bot_empires.cpp` |
| `rcbot_empires_threat_map` | 1 | Threat map per team (512-unit grid, every 1.5 s, fair intel only: known infantry, tanks/APCs, finished MG turrets, hot zones, own building damage). Hurt and fight cover prefer low-threat spots or back off to clearly lower threat; an engineer stalled at a known enemy vehicle gives the job up and the team holds that building 30-120 s. | `bot_empires_threat_map.h`, `bot_empires_team_director.cpp`, `bot_empires.cpp` |
| `rcbot_empires_smooth_look` | 1 | Infantry turns with a decoupled, critically damped pitch/yaw spring and content-based look priorities. | `bot_empires_look.cpp`, `bot_empires_look_logic.h` |
| `rcbot_empires_nav_lookahead` | 1 | Walking infantry looks ahead along its navmesh route (level on slopes, full pitch on ladders), holds a lost corner at chest height for 2.5 s, bounds last-enemy extrapolation. | `bot_empires_look.cpp` |
| `rcbot_empires_smart_idle_look` | 1 | Standing infantry looks along open sightlines (rays under 140 units rejected) with slight drift. | `bot_empires_look.cpp` |
| `rcbot_empires_combat_polish` | 1 | Tactical reload below 60 % clip after 2.5 s without an enemy, fire only when the aim is aligned (looser when the enemy faces the bot, 0.35 s fallback), bursts beyond 750 units. | `bot_empires_look.cpp`, `bot_empires_look_logic.h` |
| `rcbot_empires_combat_v2` | 3 | Combat v2 wave 1: 0 = off (legacy), 1 = `target_keep` counts only while current target is visible + 0.2 s corner look-trace cache, 2 = bell-shaped settling aim error + steady aim for guided RPG (no lead), 3 = all (default). | `bot_empires.cpp`, `bot_empires_look.cpp` |
| `rcbot_empires_seek_medic` | 0.25 | Health fraction below which a bot out of combat walks to the nearest team engineer within 3000 HU and waits to be healed (0 = off). | `bot_empires_heal.cpp`, `bot_empires.cpp` |
| `rcbot_empires_select_owned_weapon` | 1 | Switch to owned weapons via `weaponselect`; 0 = legacy `SetActiveWeapon` (which spawned a new weapon with free ammo). | `bot_empires.cpp` |
| `rcbot_empires_skirmish` | 1 | Infantry in a fight keeps an effective distance for its weapon, side-steps away from the enemy aim and backs off when too close, reloading or hurt, instead of running straight at the enemy. `2` = NF only, `3` = BE only (for A/B comparisons). | `bot_empires_skirmish.cpp` |
| `rcbot_empires_skirmish_min_dist` | 0 | Minimum infantry skirmish standoff floor in HU (`0` = weapon/class defaults; `> 0` raises non-shotgun floor). | `bot_empires_skirmish.cpp` |
| `rcbot_empires_fight_odds` | 1 | Compares visible enemies with teammates nearby: outnumbered it gives ground, ahead it presses in. | `bot_empires_skirmish.cpp` |
| `rcbot_empires_fight_cover` | 1 | Reloading, badly hurt or outnumbered infantry steps out of sight to a close safe spot and comes back; also suppresses the generic hurt-hide schedule while a skirmish is active. | `bot_empires_skirmish.cpp`, `bot_empires.cpp` |
| `rcbot_empires_join_fight` | 1 | Free infantry walks to a teammate's fight within 2000 units (max 2 helpers per fight). | `bot_empires_skirmish.cpp` |
| `rcbot_empires_callouts` | 1 | Infantry calls out (spots) enemies it starts fighting (only a group of enemies or one within 800 units; once per team per minute, per bot every 3 minutes). | `bot_empires_skirmish.cpp` |
| `rcbot_empires_scout_flank` | 1 | A scout whose teammate fights the same enemy circles to the other side of that enemy (up to 1200 units). | `bot_empires_skirmish.cpp` |
| `rcbot_empires_scout_binoculars` | 1 | A scout that sees an unspotted enemy 1000-4000 units away stops and spots him with the binoculars (per bot every 45 s, per team every 20 s). | `bot_empires_skirmish.cpp` |
| `rcbot_empires_grenadier_rpg` | 1 | A grenadier with rockets keeps 550-1300 units from an enemy vehicle and fires the RPG; keeps at least 400 units from soldiers (splash). | `bot_empires_skirmish.cpp` |
| `rcbot_empires_grenadier_rpg_vehicle_priority` | 1 | A grenadier with rockets breaks off any task (commander orders included) for an RPG shot at an enemy vehicle in sight within 300-2600 units; only a close enemy on foot (< 400 units) interrupts the shot. 0 = orders first, any visible enemy interrupts. | `bot_empires_objective.cpp` |
| `rcbot_empires_human_tank_spot_priority` | 1 | Friendly Grenadiers on foot within ~3400 HU prioritize enemy vehicles spotted by human teammates (`emp_menu_command 19`/`16`/`18`, 20 s TTL, validated by entity serial + alive state) with RPG (clear projectile fire-line) or safe mortar arc, while keeping close-range self-defense (< 400 HU). | `bot_empires_objective.cpp`, `bot_empires_tank_spot.h` |
| `rcbot_empires_engineer_rear` | 1 | An engineer in a fight stays behind the teammate closest to the enemy (up to 1600 units). | `bot_empires_skirmish.cpp` |
| `rcbot_empires_calm_look` | 1 | A bot standing without a route looks toward the last enemy it saw (20 s) or calmly around its facing (+-30 degrees, every 3-5 s) instead of at random points. | `bot_empires_skirmish.cpp` |
| `rcbot_empires_build_request_priority` | 1 | Engineers finish a building or wall that was placed on request first (nearest engineer, for 240 s) | `bot_empires_commander_economy.cpp` |
| `rcbot_empires_lmg` | 0 | `1` = every third rifleman carries the light machine gun; `0` = he gets the faction's rifle and keeps his sticky grenades | `bot_empires.cpp` |
| `rcbot_empires_grenadier_mortar` | 1 | Grenadiers fire the mortar at soldiers on foot (450-1800 HU, no teammate within 300 HU of the impact, two rockets kept) and keep the RPG for vehicles, turrets and buildings; the sidearm up close. `0` = RPG against everything | `bot_empires_anti_vehicle.cpp` |
| `rcbot_empires_ref_standoff` | 500 | Bots that guard or attack a resource point without a refinery stop this far from it, so the refinery can be placed; `0` = at the point | `bot_empires_objective.cpp` |
| `rcbot_empires_infantry_avoid_vehicles` | 1 | A bot on foot that cannot hurt an enemy vehicle goes behind cover when the vehicle sees it within 900 HU, or aims at it within 1800 HU; not under a human order, at most four times in a row | `bot_empires_anti_vehicle.cpp` |
| `rcbot_empires_engineer_vehicle_walls` | 1 | An engineer puts one wall piece between himself and an enemy vehicle (350-1200 HU) that comes or aims at him, and takes it down when no enemy vehicle was near for 15 s | `bot_empires_anti_vehicle.cpp` |
| `rcbot_empires_engineer_vehicle_turrets` | 1 | An engineer near an own building puts up an ML turret against an enemy vehicle (700-2800 HU); with all slots used his farthest level 1 MG turret is recycled for it. Needs `rcbot_empires_engineer_turrets` | `bot_empires_anti_vehicle.cpp` |
| `rcbot_empires_armor_memory` | 90 | Seconds the dynamic class switch remembers the most enemy vehicles known at once when it decides how many grenadiers the team wants; `0` = only what is known now | `bot_empires_team_director.cpp` |
| `rcbot_empires_infantry_vehicle_grenades` | 1 | Scouts (sticky stun, ≤ 1200 HU) and riflemen (sticky, ≤ 900 HU) break off a bot order or goal for an enemy vehicle when there is an opportunity: inside throw range, or slow, not aiming at a lone bot, own health ≥ 50 %, no enemy infantry near, at most two teammates on it. Explicit human orders win. `0` = only without order or goal | `bot_empires_objective.cpp` |
| `rcbot_empires_walk_face_route` | 1 | A walking bot faces its route instead of a stale target behind it. | `bot_empires_look.cpp` |
| `rcbot_empires_move_look_own_sight` | 1 | A walking bot turns its view toward the last enemy only if it saw him itself; teammate reports still send it there. | `bot_empires_skirmish.cpp` |
| `rcbot_empires_target_keep` | 600 | Units a newly seen enemy must be closer than the current target before the bot switches. | `bot_empires.cpp` |
| `rcbot_empires_enemy_max_dist` | 3000 | A bot on foot takes no enemy player farther away as its target (current one kept up to 1.2×); vehicles not limited; 0 = off. | `bot_empires.cpp` |
| `rcbot_empires_footstep_speed` | 150 | A bot hears enemy footsteps above this speed (within `rcbot_listen_dist`, out of sight) and turns to them; 0 = generic rule. | `bot_empires.cpp` |
| `rcbot_empires_target_switch_reaction` | 1 | A target switch during a fight waits 0.05-0.15 s instead of the first-sight reaction of 0.20-0.55 s. | `bot_empires.cpp` |
| `rcbot_empires_hurt_look` | 1 | A bot hit by an unseen shooter turns toward the damage origin for 1-1.5 s. | `bot_empires.cpp` |
| `rcbot_empires_revive_getup` | 2 | A revived bot presses duck until it stands up (1 jump, 2 duck, 3 both; jump does not work). | `bot_empires.cpp` |
| `rcbot_empires_sniper_aim` | 1 | Scoped rifles: scope in from about 700 units, crouch, settle 0.6-1.1 s, fire every 1.7-2.2 s; aim unchanged. | `bot_empires.cpp` |

## Team behaviour and vehicles

| Cvar | Default | Meaning | Read in |
|---|---:|---|---|
| `rcbot_empires_fair_intel` | 1 | Fair team knowledge: director, commander, infantry goals, tank/APC goals and the Lawliet rush use only enemies the team could know (spotting, own radar/camera, teammate sight, bot sight reports; memory 10/20/180 s for infantry/vehicles/buildings) plus the enemy start base. `0` off (full entity list), `1` both teams, `2` NF, `3` BE. Crossroads A/B (15 min, 1x): stuck counts and vehicle give-ups on par with `0` after the factory-lane and push-hold fixes. | `bot_empires_team_director.cpp` and consumers |
| `rcbot_empires_apc_cover_park` | 1 | Without a contested flag the spawn APC parks out of sight 1000-2300 HU before the nearest enemy building (1000-1800 HU at flags; else waits 2500 HU before it); park and waiting spots keep 800 HU from own buildings and 400 HU from other own vehicles. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_spread_wait` | 1 | Each vehicle claims its front support, APC park or staging spot so other team vehicles skip spots within 500 HU. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_missiles` | 1 | Tanks buy the Standard Missile Launcher (fire group 1); the driver selects group 1 against vehicles and buildings and group 2 otherwise. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_cannon_eye` | 1 | Turret weapons aim from the cannon pivot; 0 = hull origin + 90. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_turret_align` | 1 | Fire once the turret yaw is within 8° (MG on infantry) or 12° (cannon) and the aim is older than 0.4 s, else after 2.5 s; fixed-turret chassis keep 1.2 s. 0 = always 1.2 s. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_pitch_limit` | 1 | Hold fire while the game clamps the cannon pitch (target below the minimum range) and back off. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_keep_route` | 1 | When replanning finds no path to the same goal, keep driving the last route instead of straight at the goal. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_ctx_ground_slopes` | 1 | Context steering and its passage scan treat level-trace hits on drivable ground (normal z >= 0.7) as free. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_slope_ground` | 1 | The heading check accepts ground rising more than 80 HU within its look-ahead when a drivable surface (normal z >= 0.7, rise <= 0.7 x distance) is there; 0 = an uphill route reads as a drop. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_route_stall` | 1 | Route drive without 150 HU less remaining route or goal distance (or 20° less heading error) in 10 s enters the stuck escalation (`reason=route-no-progress`); pauses during a planned stop at the destination; factory bays use their own stuck checks. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_push_free` | 1 | Stuck vehicle: full throttle 3 s, then reverse up to 200 HU; detects blocked pivots (`reason=pivot-blocked`) and back-turn loops (`reason=back-turn-loop`). 0 = 1.5 s reverse. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_edge_handbrake` | 1 | Rolling forward toward a drop while stopping or backing up (factory exit, back-turn): handbrake until slow. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_steep_ground` | 1 | Heading/rear checks: steep ground (over about 37 degrees) below the vehicle is unsafe; uphill faces still count. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_hold_brake` | 1 | Holding at a stand: brake to 250 u/s on the approach, stop actively, handbrake below 120 u/s. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_crate_reach` | 1 | Ammo trip skips a crate whose vehicle route ends more than 850 HU from it (`reason=crate-unreachable`). | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_deep_water` | 1 | Steering edge checks treat water deeper than the vehicle can ford as a drop. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_curve_speed` | 1 | Anticipatory curve speed along the route for all chassis using Douglas-Peucker smoothed arc-length Menger curvature (`300 HU` primary chord ignores small navmesh zigzags on straight roads; `0` = off). | `bot_empires_vehicle.cpp`, `bot_empires_vehicle_context_steer.h` |
| `rcbot_empires_vehicle_highway_cost` | 1 | Map-agnostic geometric terrain-highway cost in `BuildVehiclePath` (all-direction slope/camber `> 4.9°`, neighbor surface roughness, and two-tier `0..380 HU` wide-corridor medial-axis centering; `0` = off). | `bot_navmesh_api.cpp`, `bot_empires_vehicle_highway.h` |
| `rcbot_empires_vehicle_road_overlay_bonus` | 0.16 | Admissible off-road tie-breaker penalty (`0.0..0.40`) on maps with verified horizontal BSP `LUMP_OVERLAYS` road/track decals (`>= 12` road nav areas; strictly subordinate to clearance & slope safety; `0` = off). | `bot_navmesh_api.cpp`, `bot_empires_vehicle_highway.h` |
| `rcbot_empires_vehicle_corridor_smooth` | 1 | Clearance-centered elastic corridor spine smoothing in `BuildVehiclePath` relaxing 50-HU navmesh staircases while pinning endpoints, `precisePoints`, and narrow gates (`0` = raw polyline). | `bot_navmesh_api.cpp`, `bot_empires_vehicle_highway.h` |
| `rcbot_empires_vehicle_lane_pass` | 1 | Open-road speed-adaptive steering slew damping, smooth replan waypoint handoff, and situational right-hand passing for oncoming friendly vehicles on wide non-combat transit corridors (`0` = off). | `bot_empires_vehicle_drive.cpp`, `bot_empires_vehicle_highway.h` |
| `rcbot_empires_vehicle_cruise_boost` | 1 | Apply vehicle boost (`IN_SPEED`) on long, obstacle-free, aligned straights for chassis with boost/torqueboost (`0` = off). | `bot_empires_vehicle.cpp`, `bot_empires_vehicle_context_steer.h` |
| `rcbot_empires_vehicle_path_precision` | 1 | Two-stage coast/proportional curve braking (`50 HU/s` coast band on open roads, `18 HU/s` at tight passages/precise points), chassis-graded `brakeDecel` and heading-error speed cap, plus context-steer bias reset on reverse (`0` = legacy braking). | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_aim_error` | 1.0 | Human-like bell-curve drift and movement aim error scale for vehicle MG and projectile lead against moving infantry and vehicles (`0` = exact; stationary buildings exempt). | `bot_empires_vehicle.cpp`, `bot_empires_vehicle_aim.h` |
| `rcbot_empires_vehicle_save_tier` | 1 | Briefly save for researched Medium/Heavy tanks instead of buying Light/AFV when close to affording them (disabled during base alert or while heavy tier is locked by `rcbot_empires_vehicle_heavy_min_res`; `0` = off). | `bot_empires_vehicle.cpp`, `bot_empires_vehicle_loadout.h` |
| `rcbot_empires_vehicle_buy_weight` | 1.0 | Personality-weighted probability scale for non-engineer bots to buy combat tanks (`hunter` ~0.80, `frontliner` ~0.50, `flanker` ~0.25; scales with team pool toward `1.0` above 2200 res; `45–60 s` `skip_infantry` cooldown on negative roll; bypassed for 1st Spawn-APC, first team vehicle, and test forcing; `0` = off). | `bot_empires_vehicle.cpp`, `bot_empires_human_feel.h` |
| `rcbot_empires_vehicle_min_res` | 550 | Minimum team resources before bots buy combat tanks (`+350 = 900` with human commander; respects protected reserve; 1st Spawn-APC stays allowed below this floor; `0` = off). | `bot_empires_vehicle.cpp`, `bot_empires_vehicle_loadout.h` |
| `rcbot_empires_vehicle_heavy_min_res` | 1350 | Minimum team resources before bots buy Medium/Heavy/Artillery chassis (`+550 = 1900` with human commander; Light/AFV stays allowed below; bypassed during base alert; `0` = off). | `bot_empires_vehicle.cpp`, `bot_empires_vehicle_loadout.h` |
| `rcbot_empires_pad_stall_escalate` | 1 | A vehicle stalled on the way to a repair pad tries the next pad entrance after 2 stalls and gives the retreat up after 4 (60 s cooldown). | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicles` | 1 | Bots buy vehicles at their team's VF (or anywhere with `emp_sv_debug_build_vehicles 1`), drive, fight and run over enemies. | `bot_empires_vehicle.cpp`, `bot_empires_lawliet.cpp` |
| `rcbot_empires_vehicle_drivers` | -1 | Maximum concurrent combat-vehicle drivers per team including living human drivers (CV and Bill Nye not counted); `-1` = ~30% of total team players with `>= 50%` infantry floor (`+1/+2` wealth bonus at `>= 1800/2800` res; 1st Spawn-APC allowed on top within infantry floor). | `bot_empires_vehicle.cpp`, `bot_empires_team_economy.h` |
| `rcbot_empires_nav_detour_fast` | 1 | Building detours: grid cells evaluated on demand and shared per building for 15 s, start cell searched near the entry only, A* stops at the first clear exit; 0 = old planner, 2 = both with a `nav-detour-compare` log line. | `bot_navmesh_api.cpp` |
| `rcbot_empires_nav_lip_escape` | 1 | Bot stuck on a building lip or inside a building/vehicle box walks out along the box axis (or respawns after repeated immobile stucks: `geometry-wedged-respawn` / `vehicle-embedded-respawn`). | `bot_empires.cpp`, `bot_navmesh_api.cpp` |
| `rcbot_empires_nav_wall_detour` | 1 | Infantry and vehicle routes detour around solid engineer walls (`emp_eng_walls`) taller than 64 HU (measured from the lower side) (finished or unfinished), exempting unfinished walls the planning engineer is building/repairing; wall chains and walls behind or inside each other count as one obstacle; lower ones (a freshly placed piece is 55–58 HU high) trigger crouch-jump (`0` = off). | `bot_navmesh_api.cpp`, `bot_empires.cpp` |
| `rcbot_empires_vehicle_wall_ahead` | 1 | Driving vehicles check 5×/s for engineer walls across their route, replan at once and brake for close ones (`vehicle wall-ahead`); 0 = only at the route plan every 4 s. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_nav_keep_last_exit` | 1 | Stuck on world geometry blocks the hit link for the whole map, except the last open exit of the bot's current area (60 s only, avoiding a trap); 0 = legacy. | `bot_navmesh_api.cpp` |
| `rcbot_empires_nav_trap_respawn` | 1 | Every plan from one spot fails for 15 s, also to points 250-500 HU away: respawn (60 s cooldown); 0 = off. | `bot_navmesh_provider.cpp` |
| `rcbot_empires_defend_fallback` | 1 | Bot outside the defender share guards the threatened own flag when no other goal is left; 0 = off. | `bot_empires_objective.cpp` |
| `rcbot_empires_nav_enemy_vehicle_block` | 1 | Infantry stuck against an enemy vehicle blocks the mesh links through its box for 60 s for every bot (own vehicles keep the soft 15 s penalty). | `bot_navmesh_api.cpp` |
| `rcbot_empires_vehicle_wall_clearance` | 1 | Vehicle route points keep half a width off walls running along the route, are centred in lanes barely wider than the vehicle and get a straight approach point (axis over one vehicle width) before such a lane; the driver reaches these within 90 HU (8 s fallback). | `bot_navmesh_api.cpp`, `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_context_steer` | 1 | At tight passages (free width under vehicle width + 400) the driver follows the passage axis as a line, slows until lined up, and scores 16 directions against front-corner traces; elsewhere unchanged. | `bot_empires_vehicle.cpp`, `bot_empires_vehicle_context_steer.h` |
| `rcbot_empires_vehicle_narrow_cost` | 1500 | Fixed route cost per navmesh area too narrow for the vehicle, so short pillar gaps are not cheaper than the wide lane. | `bot_navmesh_api.cpp` |
| `rcbot_empires_billnye` | -1 | Bill Nye mode: one Scout takes a jeep, rams enemy vehicles off the map, stuns them when stuck, runs over infantry. -1 = NF on maps named `*rainbowroad*`, 0 off, 2 NF, 3 BE. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_lawliet` | 1 | Lawliet mode (desperation APC rush on the enemy CV): 0 off, 1 auto when behind in research and map control (or tickets), 2 force NF, 3 force BE. | `bot_empires_lawliet.cpp/.h` |
| `rcbot_empires_lawliet_driver_stays` | 1 | Lawliet: the APC driver stays seated near the enemy CV while the crew fights on foot. | `bot_empires_lawliet.cpp` |
| `rcbot_empires_lean_defense` | 2 | 2: without an alert (calm PUSH phase) no standing defender at all and no hold goal on the own side (front share < 0.35); alerts and STABILIZE as before. 1: the team director keeps a standing defender at the base (no alert) only from 5 free infantry bots (floor 20 %; minima from 8/12 team bots stay). 0 = round 20 %, so 3 free bots become push/hold/defense. | `bot_empires_team_director.h` |
| `rcbot_empires_squad_flanks` | 1 | 1: splits bot squads onto flanks along the canonical base-to-base axis (same geographic sides for both teams, >= 1000 HU off axis): 2 lanes (A/B) from 3 free infantry & >= 2 bot squads, 3 lanes (A/B/C) from 6 free infantry & >= 3 bot squads; bots without a squad or in a human-led squad spread as before; 0 = off. | `bot_empires_team_director.h/.cpp` |
| `rcbot_empires_defend_patrol` | 1 | A bot holding a defend or sector spot moves on to another spot around it after 12 s instead of standing 30 s, and must walk to within 100 of the spot (0 = 30 s hold, 250 arrive radius). | `bot_empires_objective.cpp` |
| `rcbot_empires_hot_zones` | 1 | Three deaths of a team on foot within 30 s and 700 HU make the spot hot for 90 s (renewed by each death there); that team's routes pay 1500 to enter and 3x per unit inside. | `bot_empires_team_director.cpp`, `bot_navmesh_api.cpp` |
| `rcbot_empires_self_preservation` | 1 | Two teammates killed by the enemy within 8 s and 600 HU of a bot make it fall back 300-450 HU from the killer (preferably out of sight) or back off out of the fight for 5 s; 20 s cooldown. | `bot_empires_skirmish.cpp` |
| `rcbot_empires_buddy_repair` | 1 | A free engineer bot repairs a damaged, standing own vehicle within 1200 HU unasked when a human drives it or it is parked empty (hull below 90 % or an armor side below 85 %); 2 also includes bot-driven vehicles (test). | `bot_empires_vehicle.cpp` |
| `rcbot_empires_humans_first` | 1 | Engineers heal hurt humans before bots (a bot patient is left for a hurt human in reach), serve human ammo calls first; a bot's repair call does not take over the request of a human-driven vehicle, and a damaged human-driven vehicle nearby replaces a bot call. | `bot_empires_heal.cpp`, `bot_empires_ammo_crate.cpp`, `bot_empires_vehicle.cpp` |
| `rcbot_empires_test_human_userid` | 0 | Test only: the bot with this userid counts as a human for `rcbot_empires_humans_first` and `rcbot_empires_buddy_repair`. | `bot_empires_heal.cpp` |
| `rcbot_empires_test_human_hold` | 0 | Test only: the marked test-human bot holds still in its vehicle and makes no calls, like a parked player. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_kill_spawn` | 0 | Deprecated/disabled by default (Wave 1 fair-play: living bots never vanish via kill-spawn); when set to `1`, allows tactical respawn closer to goal (≥ 3800 HU closer, no combat for 6 s, tickets > 20 and > 25 %, 90 s per bot). | `bot_empires_team_director.cpp` |
| `rcbot_empires_vehicle_mg_no_damage` | 1 | A vehicle MG without damage for 1.2 s aims at the body on the ground; after 3 s it takes another target for 10 s. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_runover` | 1 | An armed vehicle runs a soldier over after 2 s of MG fire without damage (or below the gun) when the straight way is safe; at most 6 s. | `bot_empires_vehicle.cpp` |

## Diagnostics and platform

| Cvar | Default | Meaning | Read in |
|---|---:|---|---|
| `rcbot_empires_debug_log` | 0 | Print the bots' diagnostic `[RCBOT2]` lines to the server console. Off by default for readable logs; the dev harness turns it on. | `bot_empires_vehicle.cpp` (log helper) |
| `rcbot_empires_force_offsets` | 0 | Use the fixed game-object offsets even when `server_srv.so` is not a known build (Linux only; guarded by `#ifdef __linux__` and safely ignored with a warning on Windows). | `bot_empires_binary.cpp/.h` |
| `rcbot_empires_placement_force_fallback` | 0 | Test only: force the geometric building placement fallback instead of native Linux placement hooks (`0` = native on Linux / automatic fallback when unavailable, `1` = always exercise geometric fallback). | `bot_empires_native_placement.cpp`, `bot_empires_placement_fallback.cpp` |

## Test-only and experimental (vehicles)

| Cvar | Default | Meaning | Read in |
|---|---:|---|---|
| `rcbot_empires_vehicle_debug_team` | 0 | Tests only: 2 or 3 = only that team's bots buy or adopt vehicles. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_debug_buy` | 0 | Tests only: with `emp_sv_debug_build_vehicles 1` buy in place even when a VF exists. | `bot_empires_vehicle.cpp`, `bot_empires_lawliet.cpp` |
| `rcbot_empires_vehicle_debug_mixed` | 0 | Tests only: bought tanks get the MG on the cannon's fire button (mixed loadout, item 3.10d). | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_hold` | 0 | Test only: bought vehicles wait in place (firing at targets) until set to 0, for a fair start. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_turn_test` | 0 | Debug purchases only: 1 normal turn, 2 handbrake pulse, 3 coast straight, 4 brake straight (`scripts/dev_turn.sh`). | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_shell_trace` | 0 | Diagnosis: log where cannon shells/missiles end while a driver has a target (`vehicle shell-end`). | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_maneuvers` | 0 | Experimental local maneuver selection for NF Light and BE AFV. Parked: obstacle passed in 1.6-1.9 s but BE open-road median 244 to 153 HU/s. | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_maneuver_budget` | 2 | Local maneuver evaluations per server tick across all vehicles. | `bot_empires_vehicle.cpp` |

## Related cvars (not `rcbot_empires_*`)

| Cvar | Default | Meaning |
|---|---:|---|
| `rcbot_bots_enabled` | 1 | Master switch for normal bots (`auto-fill`, `bot_quota.ini`, `rcbotd addbot`); setting `0` kicks active normal bots without affecting EngiBots. |
| `rcbot_bot_quota_interval` | 10 | Seconds between bot-quota checks; 0 or lower disables the quota (`config/bot_quota.ini` maps human count to bot count). `min_bots` / `max_bots` (config.ini) clamp the target; EngiBots do not count. |
| `rcbot_wait_for_human_team` | 1 | Automatic bot filling (quota and `min_bots`/`max_bots`) waits until a human is on a playing team (team ≥ 2); manual `rcbotd addbot` is not affected. `0` = fill as soon as the server counts players. |
| `rcbot_bot_squads_percent` | 50 | Percentage of time bots form squads with other bots (set in `config.ini`: `rcbot_bots_form_squads 1`). |
| `eta_nav_learning`, `eta_recovery_active`, `eta_local_yielding` | 0 | Experimental kill switches: learned navigation edge costs, bot-local active recovery for captures, deterministic WAIT-only ally yielding. Passive telemetry stays on. |
| `rcbot_analysis_*` | - | Console commands (not cvars): recorder start/stop/mark/status, see [Console commands](Console-Commands.md). |
| `emp_sv_research_complete` | 1 in test `server.cfg` | Game cvar. Test server `server.cfg` sets 1 (all research done); `dev_econ.sh`, `dev_threat_ab.sh` and `DEV_REAL_ECON=1 dev_team_match.sh` set 0 for natural research. |
| `emp_sv_resource_multiplier_be/nf`, `emp_sv_refinery_multiplier`, `emp_sv_research_multiplier`, `emp_sv_debug_build_vehicles` | - | Game cvars for economy values; production values: `1`, `1`, `1`, `1`, `0`. The test server defaults to resource x10, research complete, debug purchase. |
| `host_timescale` | 1 | Set by `DEV_TIMESCALE`; mortars and tank shells only work at 1 (see [Known facts](Known-Facts-and-Pitfalls.md)). |

Inherited RCBot2 cvars (many others in `bot_cvars.cpp`, e.g. `rcbot_speed_boost`, `rcbot_ffa`, `rcbot_notarget`) come from the
upstream bot framework and are mostly irrelevant to Empires.

## Added 28.–29.11.

Not yet sorted into the sections above; text from the cvar help.

| Cvar | Default | Meaning | Read in |
|---|---:|---|---|
| `rcbot_empires_buddy_wait` | 1 | TODO 8.3: bots hold briefly when a human engineer heals them on foot or repairs their damaged vehicle, and multi-seat vehicle drivers pause briefly for a nearby human approaching to board (0 = off) | `bot_empires_heal.cpp`, `bot_empires_vehicle.cpp` |
| `rcbot_empires_build_assign_near` | 2500 | commander build orders: each job step above idle counts as this many HU of extra walk, so an engineer beside the building drops a lower job instead of an idle one walking across the map (0 = idle engineers always first, legacy) | `bot_empires_commander_economy.cpp` |
| `rcbot_empires_class_switch_kill_spawn_only` | 1 | TODO 16: engineer-quota class switches only suicide right after spawning at a spawn/barracks (not out in the field 55-75 s later); field bots switch on next natural death (0 = legacy) | `bot_empires_team_director.cpp` |
| `rcbot_empires_commander_build_under_fire` | 1 | TODO 20: under known enemy vehicle attack in the base, hold comfort/forward builds and place an anti-tank ML turret near the threat instead (0 = legacy) | `bot_empires_commander_economy.cpp` |
| `rcbot_empires_commander_refinery_first` | 1 | while one of the first two refineries has no buildable site, the commander saves instead of building armory or turrets and re-sends an engineer escort to a resource point after 60 s instead of 120 s (0 = legacy) | `bot_empires_commander_economy.cpp` |
| `rcbot_empires_commander_refinery_wait_engineer` | 1 | TODO 2: do not drop a distant refinery solely because a non-engineer walks within 3800 HU; escort an engineer and place once an own engineer is within 1800 HU (0 = legacy) | `bot_empires_commander_economy.cpp`, `bot_empires_deployables.cpp`, `bot_empires_turret_build.cpp` |
| `rcbot_empires_cv_retreat_local` | 1 | TODO 22: keep commander CV survival retreats local (<= 3000 HU pad with valid route), prefer shelter behind own turrets/buildings, and remember the last retreat direction to avoid map-wide ping-pong (0 = legacy) | `bot_empires_commander_economy.cpp` |
| `rcbot_empires_deploy_finished_refinery` | 1 | engineer walls and cameras only at fully built refineries, so an engineer beside a fresh refinery builds it first (0 = also unfinished ones, legacy) | `bot_empires_deployables.cpp` |
| `rcbot_empires_goal_alert_respect_avoid` | 1 | a defender does not re-pick a base-alert building or own threatened capture point it just failed to reach (no-path/route-ended/timeout avoid window, 60 s); it takes another goal meanwhile (stall-escalate who=goal-roam reason=base-alert-unreachable, 0 = legacy re-pick every 0.1 s) | `bot_empires_objective.cpp` |
| `rcbot_empires_group_push` | 1 | INFANTRY_PLAN step 1: a leading push infantry bot 900-2200 HU before its push goal pauses up to 4.5 s for a trailing push teammate on the same goal to close in (0 = off) | `bot_empires_objective.cpp` |
| `rcbot_empires_hurt_switch_far` | 1 | TODO 18: when hit from a damage origin much closer than the locked far enemy (>= 1100 HU), drop the far lock and turn toward the close shooter | `bot_empires.cpp` |
| `rcbot_empires_legacy_stuck_hop` | 0 | 1: the generic RCBot stuck check taps jump + duck when a bot with a move target barely moves (legacy; it fired on engineers standing still at work, bots bobbed up and down). The navmesh follower keeps its own unstick handling | `bot_empires.cpp` |
| `rcbot_empires_nav_lip_jump` | 1 | navmesh routes also jump when the next point is 4-18 higher and a steep surface blocks just above step height (a lip the step-up does not take); replaces the generic stuck hop for this case (0 = off) | `bot_navmesh_provider.cpp` |
| `rcbot_empires_nav_occupied_cache` | 1 | TODO 17: vehicle route planning caches per building which nav areas it blocks instead of tracing every area against every building on each plan (was up to 33 ms); 2 = also run the legacy scan and log vehicle-nav occupied-verify, 0 = legacy scan only | `bot_navmesh_api.cpp` |
| `rcbot_empires_order_move_fire` | 1 | a bot on foot under a commander move order still aims and fires at a visible enemy while it keeps walking (0 = the order suppresses all weapon use, legacy) | `bot_empires.cpp` |
| `rcbot_empires_personalities` | 1 | TODO 8.5: deterministic bot personalities derived from the fixed bot name (frontliner, flanker, hunter, builder) applying light weights to existing combat, vehicle, and objective decisions (0 = off) | `bot_empires.cpp`, `bot_empires_objective.cpp`, `bot_empires_skirmish.cpp` |
| `rcbot_empires_squad_doctrine` | 1 | Etappe C3: dynamic profile-free squad doctrine (infantry Breacher/Overwatch roles, multi-engineer Squad-Medic vs Lane-Builder weighting with single-engineer and Home-Bootstrap protection, and combat-vehicle Vanguard/Standoff staggering; 0 = exact neutral baseline) | `bot_empires_squad_doctrine.h`, `bot_empires.cpp`, `bot_empires_skirmish.cpp`, `bot_empires_commander_economy.cpp`, `bot_empires_vehicle_{combat,drive,repair}.cpp` |
| `rcbot_empires_repair_weld_passing` | 1 | an engineer walking to the damaged side of a vehicle welds the nearest hull point whenever it is in kit reach, also when side armor is readable (0 = only from the side centre, legacy) | `bot_empires_vehicle.cpp` |
| `rcbot_empires_road_mines` | 1 | TODO 5.31/5.25: grenadiers on foot drop anti-tank road mines along contested front lanes, flags, resource nodes and known enemy vehicle routes, up to 8 live mines (0 = off) | `bot_empires_objective.cpp` |
| `rcbot_empires_scout_hide` | 1 | TODO 5.31/5.25: scouts equip the Hide skill (128) and crouch still in cover or while scouting without close enemies so Empires stealth activates (0 = off) | `bot_empires.cpp` |
| `rcbot_empires_skirmish_contact_cover` | 1 | TODO 18: on initial skirmish contact, step into nearby navmesh cover immediately when exposed instead of waiting to take 35% damage | `bot_empires_skirmish.cpp` |
| `rcbot_empires_skirmish_pause_order` | 1 | TODO 18: infantry under a move order pauses its route to skirmish/cover when a visible enemy is in its engagement band and resumes the order afterwards (engineers only when hurt or enemy < 800 HU; 0 = keep walking) | `bot_empires.cpp`, `bot_empires_skirmish.cpp` |
| `rcbot_empires_skirmish_squad_alert` | 1 | TODO 18: ordered infantry without a visible enemy turns its view toward a teammate's fresh fight contact within 1500 HU so nearby squadmates react together | `bot_empires_skirmish.cpp` |
| `rcbot_empires_sprint` | 1 | 1: bots on foot move at full Empires `sv_maxspeed` (368 -> 215 HU/s walk, 320 HU/s sprint) and sprint on long walks (> 1200 HU), human-follow catch-up (> 450 HU), and Scout stun approach without an enemy in view (start at 60 stamina, stop at 25; immediate release before firing/reloading/ducking); 2 = also log stamina and sprint state every 2 s; 0 = never sprint | `bot_empires.cpp`, `bot_empires_priority.h` |
| `rcbot_empires_sprint_min_dist` | 1200 | remaining distance to the navigation or order goal above which a walking bot sprints | `bot_empires.cpp` |
| `rcbot_empires_tactical_callouts` | 1 | TODO 8.6: rare, throttled tactical team callouts (enemy heavy armor, hot zone, medic request) and engineer response to human medic voice calls (0 = off) | `bot_empires_heal.cpp`, `bot_empires_skirmish.cpp`, `bot_empires_vehicle.cpp` |
| `rcbot_empires_tank_escort_wait` | 0 | 1: a tank with an escorting engineer stops while it is more than 1500 HU ahead (up to 15 s, legacy). 0: it drives on; the engineer follows and the tank holds only while being repaired | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_push_hold_escalate` | 1 | push hold point before an enemy building: pick it with the aim sight test (cannon height to building centre); a vehicle at the hold without a target for 8 s tries another spot, after two drops the building for 60 s (0 = legacy) | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_spread_push` | 1 | TODO 21: tanks pushing the same enemy building claim distinct hold spots spaced >= 420 HU across angular firing lanes and keep spacing on column drives instead of bunching up (0 = legacy) | `bot_empires_vehicle.cpp` |
| `rcbot_empires_vehicle_weapon_target_filter` | 1 | TODO 23: vehicles without armour-damaging ammo (MG-only APC or empty cannon/missiles) do not target or push enemy vehicles/buildings, shooting infantry with MG or resupplying instead (0 = legacy) | `bot_empires_vehicle.cpp` |

## SourceMod Control Plugin (`rcbot2_empires.sp`) — Idle Standby

| Cvar | Default | Description | Source |
|---|---:|---|---|
| `sm_rcbot_idle_standby` | 0 | Opt-in idle standby for 24/7 servers: parks active bots to 0 after `sm_rcbot_idle_standby_delay` seconds with 0 connected humans so `sv_hibernate_when_empty` can sleep natively on Linux & Windows, then idempotently restores the saved bot mode/quota on human connect (0 = off, 1 = on) | `scripting/rcbot2_empires.sp` |
| `sm_rcbot_idle_standby_delay` | 180 | Seconds with 0 connected human players (excluding bots, HLTV/SourceTV, Replay) before `sm_rcbot_idle_standby` parks bots to 0 (minimum 15) | `scripting/rcbot2_empires.sp` |
