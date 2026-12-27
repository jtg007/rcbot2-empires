// This is an open source non-commercial project. Dear PVS-Studio, please check it.
// PVS-Studio Static Code Analyzer for C, C++, C#, and Java: http://www.viva64.com
#include <string>

#include "icvar.h"
//#include "iconvar.h"
#include "convar.h"

#include "bot_cvars.h"
#include "bot_const.h"

static ICvar* s_pCVar; //TODO: Unused? [APG]RoboCop[CL]

ConVar rcbot_tf2_debug_spies_cloakdisguise("rcbot_tf2_debug_spies_cloakdisguise", "1", 0, "Debug command : allow spy bots to cloak and disguise");
ConVar rcbot_tf2_medic_letgotime("rcbot_tf2_medic_letgotime", "0.5", 0, "Time for medic to let go of medigun to switch players");
ConVar rcbot_tf2_pyro_airblast("rcbot_tf2_pyro_airblast_ammo", "50", 0, "Ammo must be above this to airblast -- if 200 airblast will be disabled");
ConVar rcbot_projectile_tweak("rcbot_projtweak", "0.05", 0, "Tweaks the bots knowledge of projectiles and gravity");
// Session-local kill switch for the bounded Transition Experience penalty.
// Defaults off; explicitly setting it to 1 enables the experimental v1 costs.
ConVar eta_nav_learning("eta_nav_learning", "0", 0,
	"Enable bounded session-local learned navigation edge costs (0 = off)");
// Session-local kill switch for Conservative Active Recovery v1.  Passive
// Recovery Episode telemetry remains available while this is disabled.
ConVar eta_recovery_active("eta_recovery_active", "0", 0,
	"Enable bot-local Conservative Active Recovery v1 for Capture (0 = off)");
// Session-local kill switch for Local Yielding v1. Passive conflict
// observation remains active while this is disabled.
ConVar eta_local_yielding("eta_local_yielding", "0", 0,
	"Enable deterministic WAIT-only local ally yielding (0 = off)");

// Fortress Forever [APG]RoboCop[CL]
ConVar rcbot_ff_grenades("rcbot_ff_grenades", "1", 0, "Fortress Forever bots throw primary (frag) hand grenades at enemies");
ConVar rcbot_ff_grenade_cook("rcbot_ff_grenade_cook", "1.8", 0, "FF bot grenade cook/hold time (s) before throwing; clamped 0.6..3.0 (fuse is 3.81s)");
ConVar rcbot_ff_grenade_chance("rcbot_ff_grenade_chance", "0.5", 0, "Chance 0..1 an FF bot throws a grenade when a valid opportunity arises");
ConVar rcbot_ff_sniper_charge("rcbot_ff_sniper_charge", "2.0", 0, "FF sniper-rifle charge/hold time (s) before the shot is released; clamped 0.5..5.0 (full charge is 5.0s)");

ConVar rcbot_ranged_strafe("rcbot_ranged_strafe", "1", 0, "FF/TF2/HL2DM bots strafe side-to-side during ranged firefights to be harder to hit (0 = stand still). Not applied to Counter-Strike (recoil widens with movement).");
ConVar rcbot_melee_fallback_dist("rcbot_melee_fallback_dist", "150", 0, "Max distance a bot charges to melee when it has no usable ranged weapon (lower = less melee-rushing)");

ConVar bot_cmd_enable_wpt_sounds("rcbot_enable_wpt_sounds", "1", 0, "Enable/disable sound effects when editing waypoints");
//ConVar bot_general_difficulty("rcbot_skill", "0.8", 0, "General difficulty of the bots. 0.5 = stock, < 0.5 easier, > 0.5 = harder");//TODO: Broken! [APG]RoboCop[CL]
ConVar bot_visrevs_clients("rcbot_visrevs_clients", "3", 0, "how many revs the bot searches for visible players and enemies, lower to reduce cpu usage");
ConVar bot_spyknifefov("rcbot_spyknifefov", "80", 0, "the FOV from the enemy that spies must backstab from");
ConVar bot_visrevs("rcbot_visrevs", "6", 0, "how many revs the bot searches for visible monsters, lower to reduce cpu usage min:5");
ConVar bot_pathrevs("rcbot_pathrevs", "30", 0, "how many revs the bot searches for a path each frame, lower to reduce cpu usage, but causes bots to stand still more");
ConVar bot_command("rcbot_cmd", "", 0, "issues a command to all bots");
ConVar bot_attack("rcbot_flipout", "0", 0, "Rcbots all attack");
ConVar bot_scoutdj("rcbot_scoutdj", "0.5", 0, "time scout uses to double jump");
ConVar bot_anglespeed("rcbot_anglespeed", "0.25", 0, "smaller number will make bots turn slower (1 = instant turn but may overshoot)");
ConVar bot_stop("rcbot_stop", "0", 0, "Make bots stop thinking!");
ConVar bot_waypointpathdist("rcbot_wpt_pathdist", "400", 0, "Length for waypoints to automatically add paths at");

ConVar bot_rj("rcbot_rj", "0.01", 0, "time for soldier to fire rocket after jumping");
ConVar bot_defrate("rcbot_defrate", "0.2", 0, "rate for bots to defend");
ConVar bot_beliefmulti("rcbot_beliefmulti", "20.0", 0, "multiplier for increasing bot belief"); //Not referenced properly? [APG]RoboCop[CL]
ConVar bot_belief_fade("rcbot_belief_fade", "0.75", 0, "the multiplayer rate bot belief decreases");
ConVar bot_change_class("rcbot_change_classes", "0", 0, "bots change classes at random intervals");
ConVar bot_use_vc_commands("rcbot_voice_cmds", "1", 0, "bots use voice commands e.g. medic/spy etc");
ConVar bot_use_disp_dist("rcbot_disp_dist", "800.0", 0, "distance that bots will go back to use a dispenser");
ConVar bot_max_cc_time("rcbot_max_cc_time", "240", 0, "maximum time for bots to consider changing class <seconds>");
ConVar bot_min_cc_time("rcbot_min_cc_time", "60", 0, "minimum time for bots to consider changing class <seconds>");
ConVar bot_avoid_radius("rcbot_avoid_radius", "80", 0, "radius in units for bots to avoid things");
ConVar bot_avoid_strength("rcbot_avoid_strength", "100", 0, "strength of avoidance (0 = disable)");
ConVar bot_messaround("rcbot_messaround", "1", 0, "bots mess around at start up");
ConVar bot_heavyaimoffset("rcbot_heavyaimoffset", "0.1", 0, "fraction of how much the heavy aims at a diagonal offset");
ConVar bot_aimsmoothing("rcbot_aimsmoothing", "0", 0, "(0 = no smoothing)");//TODO: Broken! [APG]RoboCop[CL]
ConVar bot_bossattackfactor("rcbot_bossattackfactor", "1.0", 0, "the higher the more often the bots will shoot the boss");

ConVar rcbot_enemyshootfov("rcbot_enemyshootfov", "0.97", 0, "the fov dot product before the bot shoots an enemy 0.7 = 45 degrees");
ConVar rcbot_enemyshoot_gravgun_fov("rcbot_enemyshoot_gravgun_fov", "0.98", 0, "the fov dot product before the bot shoots an enemy 0.98 = 11 degrees");
ConVar rcbot_wptplace_width("rcbot_wpt_width", "48", 0, "width of the player, automatic paths won't connect unless there is enough space for a player");
ConVar rcbot_wpt_autoradius("rcbot_wpt_autoradius", "0", 0, "every waypoint added is given this radius, 0 = no radius");
ConVar rcbot_wpt_autotype("rcbot_wpt_autotype", "1", 0, "If 1, types will be automatically added to waypoints when they are added (only for resupply/health/capture/flag etc)\nIf 2: types will autoamtically be added even if the waypoint is cut/paste");
ConVar rcbot_wpt_autotype_detection_range("rcbot_wpt_autotype_detection_range", "80", 0, "Maximum distance between entities and a waypoint for automatic type detection.");
ConVar rcbot_move_sentry_time("rcbot_move_sentry_time", "120", 0, "seconds for bots to start thinking about moving sentries");
ConVar rcbot_move_sentry_kpm("rcbot_move_sentry_kpm", "1", 0, "kpm = kills per minute, if less than this, bots will think about moving the sentry");
ConVar rcbot_smoke_time("rcbot_smoke_time", "10", 0, "seconds a smoke grenade stays active");
ConVar rcbot_move_disp_time("rcbot_move_disp_time", "120", 0, "seconds for bots to start thinking about moving dispensers");
ConVar rcbot_move_disp_healamount("rcbot_move_disp_healamount", "100", 0, "if dispenser heals less than this per minute, bot will move the disp");
ConVar rcbot_demo_runup_dist("rcbot_demo_runup", "99.0", 0, "Distance the demo bot will take to run up for a pipe/sticky bomb jump");
ConVar rcbot_demo_jump("rcbot_enable_pipejump", "1", 0, "Enable experimental pipe jumping at rocket jump waypoints");
ConVar rcbot_move_tele_time("rcbot_move_tele_time", "120", 0, "seconds for bots to start thinking about moving teleporters");
ConVar rcbot_move_tele_tpm("rcbot_move_tele_tpm", "1", 0, "if no of players teleported per minute is less than this, bot will move the teleport");
ConVar rcbot_tf2_protect_cap_time("rcbot_tf2_prot_cap_time", "12.5", 0, "time that the bots will spend more attention to the cap point if attacked");
ConVar rcbot_tf2_protect_cap_percent("rcbot_tf2_protect_cap_percent", "0.25", 0, "the percentage that bots defend the capture point by standing on the point");
ConVar rcbot_tf2_spy_kill_on_cap_dist("rcbot_tf2_spy_kill_on_cap_dist", "200.0", 0, "the distance for spy bots to attack players capturing a point");

ConVar rcbot_move_dist("rcbot_move_dist", "800", 0, "minimum distance to move objects to");
ConVar rcbot_shoot_breakables("rcbot_shoot_breakables", "1", 0, "if 1, bots will shoot breakable objects");
ConVar rcbot_shoot_breakable_dist("rcbot_shoot_breakable_dist", "128.0", 0, "The distance bots will shoot breakables at");
ConVar rcbot_shoot_breakable_cos("rcbot_shoot_breakable_cos", "0.9", 0, "The cosine of the angle bots should worry about breaking objects at (default = 0.9) ~= 25 degrees");
ConVar rcbot_move_obj("rcbot_move_obj", "1", 0, "if 1 rcbot engineers will move objects around");
ConVar rcbot_taunt("rcbot_taunt", "0", 0, "enable/disable bots taunting");
ConVar rcbot_notarget("rcbot_notarget", "0", 0, "bots don't shoot the host!");
ConVar rcbot_nocapturing("rcbot_dontcapture", "0", 0, "bots don't capture flags in DOD:S");
ConVar rcbot_jump_obst_dist("rcbot_jump_obst_dist", "80", 0, "the distance from an obstacle the bot will jump");
//ConVar rcbot_jump_obst_speed("rcbot_jump_obst_speed", "100", 0, "the speed of the bot for the bot to jump an obstacle");
ConVar rcbot_speed_boost("rcbot_speed_boost", "1", 0, "multiplier for bots speed");
ConVar rcbot_melee_only("rcbot_melee_only", "0", 0, "if 1 bots will only use melee weapons");
ConVar rcbot_debug_iglev("rcbot_debug_iglev", "0", 0, "bot think ignores functions to test cpu speed"); //Not referenced properly? [APG]RoboCop[CL]
ConVar rcbot_dont_move("rcbot_dont_move", "0", 0, "if 1 , bots will all move forward");

ConVar rcbot_runplayercmd_dods("rcbot_runplayer_cmd_dods", "417", 0, "offset of the DOD:S PlayerRunCommand function");
ConVar rcbot_ladder_offs("rcbot_ladder_offs", "42", 0, "difference in height for bot to think it has touched the ladder waypoint");
ConVar rcbot_ffa("rcbot_ffa", "0", 0, "Free for all mode -- bots shoot everyone");
ConVar rcbot_prone_enemy_only("rcbot_prone_enemy_only", "1", 0, "if 1 bots only prone in DOD:S when they have an enemy");
ConVar rcbot_menu_update_time1("rcbot_menu_update_time1", "0.04", 0, "time to update menus [displaying message]");
ConVar rcbot_menu_update_time2("rcbot_menu_update_time2", "0.2", 0, "time to update menus [interval]");
ConVar rcbot_autowaypoint_dist("rcbot_autowpt_dist", "150.0", 0, "distance for autowaypoints to be placed");
ConVar rcbot_stats_inrange_dist("rcbot_stats_inrange_dist", "320.0", 0, "distance for bots to realise they have other players in range (for particular radio commands in DOD:S)");
ConVar rcbot_squad_idle_time("rcbot_squad_idle_time", "3.0", 0, "time for bots to do other things if squad leader is idle for a short time");
ConVar rcbot_bots_form_squads("rcbot_bots_form_squads", "1", 0, "if 1, bots will form their own squads via voice commands");
ConVar rcbot_empires_bot_name_tag("rcbot_empires_bot_name_tag", "[AI]", 0, "tag in front of generated Empires bot names (\"[AI] M. Berg\"); empty = no tag; a change renames the bots with generated names at once");
ConVar rcbot_empires_bot_names("rcbot_empires_bot_names", "", 0, "optional comma-separated custom name list for normal Empires bots (prefixed with rcbot_empires_bot_name_tag); empty = built-in faction lists; a change renames the bots with generated names at once");
ConVar rcbot_empires_auto_commander("rcbot_empires_auto_commander", "1", 0, "if 1, one bot per team takes the Commander seat and builds the base (refineries, barracks, factory, armory, repair) and assigns Engineers; it leaves the seat to a human who sits in or uses the Commander vehicle");
ConVar rcbot_empires_commander_vote("rcbot_empires_commander_vote", "1", 0, "if 1 (and rcbot_empires_auto_commander is 1), during pre-round commander voting on CV maps one bot per team opts in and team bots vote for it unless any human applies or holds priority, spawning the bot directly into the CV");
ConVar rcbot_empires_build_requests("rcbot_empires_build_requests", "1", 0, "1 = a bot commander builds what a player of its team asks for in team chat (ref, rax, armory, vf, rep pad, rturrets, rwalls, rradar) near the player and answers in team chat");
ConVar rcbot_empires_commander_first("rcbot_empires_commander_first", "-1", 0, "test: building type the auto Commander builds first (0 refinery, 1 barracks, 2 radar, 3 armory, 4 repair, 5 vehicle factory), -1 normal order");
ConVar rcbot_empires_vehicles("rcbot_empires_vehicles", "1", 0, "if 1, bots buy vehicles at their team's vehicle factory (or anywhere with emp_sv_debug_build_vehicles 1), drive them, fight and run over enemies");
ConVar rcbot_empires_debug_log("rcbot_empires_debug_log", "0", 0, "if 1, print the bots' diagnostic [RCBOT2] lines to the server console (on in the dev harness)");
ConVar rcbot_empires_engibot("rcbot_empires_engibot", "1", 0, "1 = the commander can buy base engineer bots with /buildengibot in chat");
ConVar rcbot_empires_engibot_cost("rcbot_empires_engibot_cost", "100", 0, "team resources one /buildengibot costs");
ConVar rcbot_empires_skirmish("rcbot_empires_skirmish", "1", 0, "infantry in a fight keeps an effective distance to its weapon, side-steps away from the enemy aim and backs off when too close, reloading or hurt, instead of running straight at the enemy (2 = NF only, 3 = BE only, for comparisons)");
ConVar rcbot_empires_skirmish_pause_order("rcbot_empires_skirmish_pause_order", "1", 0, "TODO 18: infantry under a move order pauses its route to skirmish/cover when a visible enemy is in its engagement band and resumes the order afterwards (engineers only when hurt or enemy < 800 HU; 0 = keep walking)");
ConVar rcbot_empires_skirmish_contact_cover("rcbot_empires_skirmish_contact_cover", "1", 0, "TODO 18: on initial skirmish contact, step into nearby navmesh cover immediately when exposed instead of waiting to take 35% damage");
ConVar rcbot_empires_skirmish_continuity("rcbot_empires_skirmish_continuity", "1", 0, "TODO 26 / Wave 2: a fight ends on distance only after the enemy stayed 2.5 s beyond the leave distance (+250 HU hysteresis), and a new enemy switches the target seamlessly without restarting the fight (contact cover 12 s cooldown; skirmish switch); 0 = legacy restart");
ConVar rcbot_empires_skirmish_squad_alert("rcbot_empires_skirmish_squad_alert", "1", 0, "TODO 18: ordered infantry without a visible enemy turns its view toward a teammate's fresh fight contact within 1500 HU so nearby squadmates react together");
ConVar rcbot_empires_hurt_switch_far("rcbot_empires_hurt_switch_far", "1", 0, "TODO 18: when hit from a damage origin much closer than the locked far enemy (>= 1100 HU), drop the far lock and turn toward the close shooter");
ConVar rcbot_empires_fight_odds("rcbot_empires_fight_odds", "1", 0, "in a fight, infantry compares visible enemies with teammates nearby: outnumbered it gives ground, ahead it presses in");
ConVar rcbot_empires_navmesh_hurt_cover("rcbot_empires_navmesh_hurt_cover", "1", 0, "3.25: with a navmesh, damage outside a skirmish takes a short navmesh cover (at most 6 s, 2-3.5 s wait) instead of the legacy CGotoHideSpotSched, and the bot keeps firing at a visible attacker unless reloading; 0 = legacy hide spot with fire held");
ConVar rcbot_empires_fair_intel("rcbot_empires_fair_intel", "1", 0, "3.20: team director, commander, objective, tank/APC goals and Lawliet know only fair enemy contacts (teammate sight, game spotting, own cameras/radars, bot sight reports; memory 10-180 s) plus the initial enemy base; 0 = off (full entity list), 1 = both teams, 2 = NF only, 3 = BE only");
ConVar rcbot_empires_threat_map("rcbot_empires_threat_map", "1", 0, "lean 2D threat map per team (512 HU cells, rebuilt every 1.5 s from fair intel: known infantry, tanks/APCs, MG turrets, hot zones, own building damage; needs rcbot_empires_fair_intel). 1 = hurt/fight cover avoids high-threat spots and retreats away from threat without line-of-sight cover; an engineer stalled against a known enemy vehicle gives up the job and the team holds that building for 30-120 s instead of sending the next engineer into the same spot (TODO 9.8). 0 = off");
ConVar rcbot_empires_health_poll_hurt("rcbot_empires_health_poll_hurt", "1", 0, "3.25b / Wave 2: Empires sends no player_hurt; compare the bot's health each think and react immediately on any real hit (>= 1 HP, not world/fall damage, not in a vehicle) with hurt_look, releasing unprotected build/repair locks, and immediate cover if the shooter is beyond enemy_max_dist; 35% HP window still gates full cover retreat. 0 = off");
ConVar rcbot_empires_fight_cover("rcbot_empires_fight_cover", "1", 0, "in a fight, infantry that is reloading, badly hurt or outnumbered steps out of the enemy's sight to a close safe spot and comes back afterwards");
ConVar rcbot_empires_join_fight("rcbot_empires_join_fight", "1", 0, "free infantry walks to a fight of a teammate within 2000 units (max 2 helpers per fight)");
ConVar rcbot_empires_callouts("rcbot_empires_callouts", "1", 0, "infantry calls out (spots) enemies it starts fighting, like a player (only a group of enemies or one within 800 units; once per team per minute, per bot every 3 minutes)");
ConVar rcbot_empires_scout_flank("rcbot_empires_scout_flank", "1", 0, "a scout whose teammate fights the same enemy circles to the other side of the enemy instead of attacking from the same direction (up to 1200 units)");
ConVar rcbot_empires_scout_binoculars("rcbot_empires_scout_binoculars", "1", 0, "a scout that sees an unspotted enemy 1000-4000 units away stops and spots him with the binoculars for the team (per bot every 45 s, per team every 20 s)");
ConVar rcbot_empires_grenadier_rpg("rcbot_empires_grenadier_rpg", "1", 0, "a grenadier with rockets keeps 550-1300 units from an enemy vehicle and fires the RPG from there instead of running at it; against soldiers it keeps at least 400 units (rocket splash)");
ConVar rcbot_empires_human_tank_spot_priority("rcbot_empires_human_tank_spot_priority", "1", 0, "if 1, friendly Grenadiers on foot within ~3400 HU prioritize enemy vehicles spotted by human teammates (emp_menu_command 19/16/18) with RPG (clear projectile fire-line) or safe mortar arc, while keeping close-range self-defense (< 400 HU)");
ConVar rcbot_empires_rpg_guide("rcbot_empires_rpg_guide", "1", 0, "TODO 33: after an RPG shot the bot keeps primary fire held, the RPG selected and the view on the target until impact (distance / 2000 + 0.4 s, at most 2.5 s): the guided rocket only steers while fire is held (user 29.11.; rpg-guide start/end); 0 = tap fire");
ConVar rcbot_empires_engineer_rear("rcbot_empires_engineer_rear", "1", 0, "an engineer in a fight stays behind the teammate closest to the enemy instead of pushing in front (up to 1600 units)");
ConVar rcbot_empires_calm_look("rcbot_empires_calm_look", "1", 0, "a bot standing without a route looks toward the last enemy it saw (20 s) or calmly around its current facing (+-30 degrees, level, every 3-5 s) instead of at random points around its head every 2-3 s");
ConVar rcbot_empires_move_look_own_sight("rcbot_empires_move_look_own_sight", "1", 0, "a walking bot turns its view toward the last known enemy (5 s) only if it saw that enemy itself; a teammate's report still sends it there but it keeps looking ahead along its route");
ConVar rcbot_empires_build_request_priority("rcbot_empires_build_request_priority", "1", 0, "engineers finish a building or wall that was placed on a player's request before other core buildings (nearest engineer, 240 s); 0 = normal priority");
ConVar rcbot_empires_lmg("rcbot_empires_lmg", "0", 0, "1 = every third rifleman carries the light machine gun (NF HMG, BE HMG); 0 = he gets the team's rifle and keeps his sticky grenades");
ConVar rcbot_empires_grenadier_mortar("rcbot_empires_grenadier_mortar", "1", 0, "grenadiers fire the mortar at soldiers on foot (450-1800 units, no teammate within 300 of the impact, two rockets kept) and keep the RPG for vehicles, turrets and buildings; against close soldiers the sidearm; 0 = RPG against everything");
ConVar rcbot_empires_ref_standoff("rcbot_empires_ref_standoff", "500", 0, "bots that guard or attack a resource point without a refinery stop this far from it, so the refinery can be placed; 0 = at the point");
ConVar rcbot_empires_infantry_avoid_vehicles("rcbot_empires_infantry_avoid_vehicles", "1", 0, "a bot on foot that cannot hurt an enemy vehicle goes behind cover when the vehicle sees it within 900 units, or aims at it within 1800; not under a human order, at most four times in a row");
ConVar rcbot_empires_engineer_vehicle_walls("rcbot_empires_engineer_vehicle_walls", "1", 0, "an engineer puts one wall piece between himself and an enemy vehicle 350-1200 units away that comes or aims at him, builds it up crouched and takes it down when no enemy vehicle is near for 15 s");
ConVar rcbot_empires_engineer_vehicle_turrets("rcbot_empires_engineer_vehicle_turrets", "1", 0, "an engineer near an own building puts up an ML turret against an enemy vehicle 700-2800 units away; with all turret slots used his farthest level 1 MG turret is recycled for it; needs rcbot_empires_engineer_turrets");
ConVar rcbot_empires_armor_memory("rcbot_empires_armor_memory", "90", 0, "seconds the dynamic class switch remembers the most enemy vehicles known at once when it decides how many grenadiers the team wants; 0 = only what is known right now");
ConVar rcbot_empires_infantry_vehicle_grenades("rcbot_empires_infantry_vehicle_grenades", "1", 0, "scouts with sticky stun and riflemen with sticky grenades break off a bot order or goal for an enemy vehicle when there is an opportunity: within throw range, or close, slow, not aiming at them alone and no enemy infantry near; 0 = only without any order or goal, riflemen never walk up (legacy)");
ConVar rcbot_empires_vehicle_wall_ahead("rcbot_empires_vehicle_wall_ahead", "1", 0, "a driving vehicle checks 5x per second for engineer walls (finished or not) across its route and plans a new one at once, and its steering avoids them like buildings; 0 = walls only count at the route plan every 4 s");
ConVar rcbot_empires_walk_face_route("rcbot_empires_walk_face_route", "1", 0, "a bot on foot faces its walking direction when its view target stays more than 90 degrees behind it without a current reason (close fight or fall-back; a far or just lost enemy or a fresh hit count for 1.5 s); 0 = walks backwards with the view on stale targets, legacy");
ConVar rcbot_empires_smooth_look("rcbot_empires_smooth_look", "1", 0, "stage 1 infantry realism: decoupled critically-damped pitch/yaw spring-damper turn curve and content-based look priorities (fixes shared pitch/yaw momentum wobble); 0 = legacy changeAngles");
ConVar rcbot_empires_nav_lookahead("rcbot_empires_nav_lookahead", "1", 0, "stage 2 infantry realism: walking navmesh bots look smoothly ahead along their route kept level on slopes, hold lost-LOS corners at chest height for 2.5 s, and bound last-enemy extrapolation; 0 = legacy");
ConVar rcbot_empires_smart_idle_look("rcbot_empires_smart_idle_look", "1", 0, "stage 3 infantry realism: standing bots scan open corridors instead of staring into walls (< 140 HU), add subtle idle drift, and lift noise look to chest height; 0 = legacy");
ConVar rcbot_empires_combat_polish("rcbot_empires_combat_polish", "1", 0, "stage 4 infantry realism: proactive tactical reload outside combat (< 60 pct clip), asymmetric fire-alignment gate so bots do not fire while turning away, and long-range automatic bursts (> 750 HU); 0 = legacy");
ConVar rcbot_empires_order_move_fire("rcbot_empires_order_move_fire", "1", 0, "a bot on foot under a commander move order still aims and fires at a visible enemy while it keeps walking (0 = the order suppresses all weapon use, legacy)");
ConVar rcbot_empires_build_assign_near("rcbot_empires_build_assign_near", "2500", 0, "commander build orders: each job step above idle counts as this many HU of extra walk, so an engineer beside the building drops a lower job instead of an idle one walking across the map (0 = idle engineers always first, legacy)");
ConVar rcbot_empires_build_assign_eta("rcbot_empires_build_assign_eta", "1", 0, "commander build orders: no further engineer when a teammate already builds it on site and the walk (1.3 x distance at 200 HU/s) takes longer than the remaining build time at 2 HP/s per helper");
ConVar rcbot_empires_deploy_finished_refinery("rcbot_empires_deploy_finished_refinery", "1", 0, "engineer walls and cameras only at fully built refineries, so an engineer beside a fresh refinery builds it first (0 = also unfinished ones, legacy)");
ConVar rcbot_empires_commander_refinery_first("rcbot_empires_commander_refinery_first", "1", 0, "while one of the first two refineries has no buildable site, the commander saves instead of building armory or turrets and re-sends an engineer escort to a resource point after 60 s instead of 120 s (0 = legacy)");
ConVar rcbot_empires_commander_refinery_reserve("rcbot_empires_commander_refinery_reserve", "1", 0, "TODO 25: during the first 5 minutes, while refinery 1 or 2 waits for a site, the commander keeps 100 per missing refinery back and builds nothing else (radar, barracks, factory) that would eat that money (0 = legacy: the radar took the start money)");
ConVar rcbot_empires_commander_lane_build("rcbot_empires_commander_lane_build", "1", 0, "TODO 25: with squad lanes active each lane's engineer walks to the lane's free resource point nearest the own CV (commander-econ lane-escort), and each lane gets exactly one forward barracks at 30-55 percent of the base-to-base distance after the first two refineries, before radar and factory (lane-barracks); 0 = one escort from the base, forward barracks only after the factory");
ConVar rcbot_empires_spawn_lane("rcbot_empires_spawn_lane", "1", 0, "TODO 31: with squad lanes active a bot spawns at the most forward spawn of its own lane (forward barracks, APC, flag group) before the generic APC/front rules; base alert, base defense and vehicle buyers keep their rules (spawn-select lane); 0 = front-nearest as before");
ConVar rcbot_empires_lane_map("rcbot_empires_lane_map", "1", 0, "TODO 32: squad lanes come from the map: sides of the base axis with resource points, richest first, one lane per bot squad (2 or 3; none on a linear map); squads round-robin over them (0 = fixed A/B or A/B/C by squad count)");
ConVar rcbot_empires_squad_lane_split("rcbot_empires_squad_lane_split", "1", 0, "TODO 32: bots fill a squad only up to the lane size (4-5 free bots: 2 squads, from 6: 3, 2-5 each) instead of up to 5, so every lane gets its own squad; 0 = fill one squad up to 5");
ConVar rcbot_empires_buildup_phase("rcbot_empires_buildup_phase", "1", 0, "TODO 32: with map lanes, pushes stay on the own half (55 percent of the base axis) until every lane has an own refinery (or no free point) and two forward barracks stand, at most 8 minutes (team-director buildup-done); 0 = push at once");
ConVar rcbot_empires_base_defense_all("rcbot_empires_base_defense_all", "1", 0, "TODO 32: two or more enemy vehicles within 3000 of the own CV while the CV is hit, an armor side of the CV is used up (core damage) and its hull is below rcbot_empires_base_defense_all_hull: every free infantry bot defends the CV for 20 s on foot and vehicles drive home (team-director all-defend; no field kill-spawn); 0 = about a third defends");
ConVar rcbot_empires_base_defense_all_hull("rcbot_empires_base_defense_all_hull", "0.6", 0, "TODO 32: CV hull share below which the all-in base defense may start (with an armor side used up and two enemy vehicles at the CV)");
ConVar rcbot_empires_commander_refinery_wait_engineer("rcbot_empires_commander_refinery_wait_engineer", "1", 0, "TODO 2: do not drop a distant refinery solely because a non-engineer walks within 3800 HU; escort an engineer and place once an own engineer is within 1800 HU (0 = legacy)");
ConVar rcbot_empires_cv_retreat_local("rcbot_empires_cv_retreat_local", "1", 0, "TODO 22: keep commander CV survival retreats local (<= 3000 HU pad with valid route), prefer shelter behind own turrets/buildings, and remember the last retreat direction to avoid map-wide ping-pong (0 = legacy)");
ConVar rcbot_empires_commander_build_under_fire("rcbot_empires_commander_build_under_fire", "1", 0, "TODO 20: under known enemy vehicle attack in the base, hold comfort/forward builds and place an anti-tank ML turret near the threat instead (0 = legacy)");
ConVar rcbot_empires_vehicle_weapon_target_filter("rcbot_empires_vehicle_weapon_target_filter", "1", 0, "TODO 23: vehicles without armour-damaging ammo (MG-only APC or empty cannon/missiles) do not target or push enemy vehicles/buildings, shooting infantry with MG or resupplying instead (0 = legacy)");
ConVar rcbot_empires_vehicle_spread_push("rcbot_empires_vehicle_spread_push", "1", 0, "TODO 21: tanks pushing the same enemy building claim distinct hold spots spaced >= 420 HU across angular firing lanes and keep spacing on column drives instead of bunching up (0 = legacy)");
ConVar rcbot_empires_class_switch_kill_spawn_only("rcbot_empires_class_switch_kill_spawn_only", "1", 0, "TODO 16: engineer-quota class switches only suicide right after spawning at a spawn/barracks (not out in the field 55-75 s later); field bots switch on next natural death (0 = legacy)");
ConVar rcbot_empires_goal_alert_respect_avoid("rcbot_empires_goal_alert_respect_avoid", "1", 0, "a defender does not re-pick a base-alert building or own threatened capture point it just failed to reach (no-path/route-ended/timeout avoid window, 60 s); it takes another goal meanwhile (stall-escalate who=goal-roam reason=base-alert-unreachable, 0 = legacy re-pick every 0.1 s)");
ConVar rcbot_empires_repair_weld_passing("rcbot_empires_repair_weld_passing", "1", 0, "an engineer walking to the damaged side of a vehicle welds the nearest hull point whenever it is in kit reach, also when side armor is readable (0 = only from the side centre, legacy)");
ConVar rcbot_empires_sprint("rcbot_empires_sprint", "1", 0, "1: bots on foot sprint on long walks and human-follow catch-up without an enemy in view (start at 60 stamina, stop at 25; full 368 sv_maxspeed scale -> 215 walk / 320 sprint) and when forced (scout stun closing on a vehicle); 2 = also log stamina and sprint state every 2 s; 0 = never sprint");
ConVar rcbot_empires_sprint_min_dist("rcbot_empires_sprint_min_dist", "1200", 0, "remaining distance to the navigation or order goal above which a walking bot sprints");
ConVar rcbot_empires_legacy_stuck_hop("rcbot_empires_legacy_stuck_hop", "0", 0, "1: the generic RCBot stuck check taps jump + duck when a bot with a move target barely moves (legacy; it fired on engineers standing still at work, bots bobbed up and down). The navmesh follower keeps its own unstick handling");
ConVar rcbot_empires_nav_lip_jump("rcbot_empires_nav_lip_jump", "1", 0, "navmesh routes also jump when the next point is 4-18 higher and a steep surface blocks just above step height (a lip the step-up does not take); replaces the generic stuck hop for this case (0 = off)");
ConVar rcbot_empires_tank_escort_wait("rcbot_empires_tank_escort_wait", "0", 0, "1: a tank with an escorting engineer stops while it is more than 1500 HU ahead (up to 15 s, legacy). 0: it drives on; the engineer follows and the tank holds only while being repaired");
ConVar rcbot_empires_vehicle_push_hold_escalate("rcbot_empires_vehicle_push_hold_escalate", "1", 0, "push hold point before an enemy building: pick it with the aim sight test (cannon height to building centre); a vehicle at the hold without a target for 8 s tries another spot, after two drops the building for 60 s (0 = legacy)");
ConVar rcbot_empires_combat_v2("rcbot_empires_combat_v2", "3", 0, "combat v2 wave 1: 0 = off (legacy, switch back any time), 1 = target_keep counts only while the current target is visible (a hidden target no longer blocks a closer or firing visible enemy) + 0.2 s cache for the corner look traces, 2 = bell-shaped aim error with a small settling base error (scoped snipers nearly exact) + steady aim for the player-guided RPG (no lead), 3 = all (default)");
ConVar rcbot_empires_target_keep("rcbot_empires_target_keep", "600", 0, "units of distance a newly seen enemy must be better than the current target before the bot switches (stops flicking between enemies that fire in bursts); 0 = off");
ConVar rcbot_empires_enemy_max_dist("rcbot_empires_enemy_max_dist", "3000", 0, "a bot on foot takes no enemy player farther than this as its target (it kept looking at enemies 6000-18000 away on open maps, dropped its task and missed enemies beside it); the current target is kept up to 1.2x; bots in vehicles are not limited; 0 = off");
ConVar rcbot_empires_footstep_speed("rcbot_empires_footstep_speed", "150", 0, "a bot hears an enemy's footsteps (within rcbot_listen_dist, out of sight) above this speed and turns to it, also with teammates in sight; Empires players run at most ~186, so the generic rcbot_footstep_speed 250 never fired; 0 = off");
ConVar rcbot_empires_target_switch_reaction("rcbot_empires_target_switch_reaction", "1", 0, "a bot that switches targets during a fight (enemy seen within the last 1.5 s) waits only 0.05-0.15 s before firing instead of the full first-sight reaction of 0.20-0.55 s");
ConVar rcbot_empires_hurt_look("rcbot_empires_hurt_look", "1", 0, "a bot hit by a shooter it does not see turns toward the damage origin for 1-1.5 s (Empires has no player_hurt, the polled hit had no attacker and the generic turn was skipped); seeing an enemy ends any hurt look at once");
ConVar rcbot_empires_commander_build_lift("rcbot_empires_commander_build_lift", "1", 0, "1 = a bot commander lifts its emp_build request above the ground so the building lands where a human commander's does (requested at the ground, turrets landed 14 and other buildings 10 below it, human test 26.11.); 0 = old request at the ground");
ConVar rcbot_empires_revive_getup("rcbot_empires_revive_getup", "2", 0, "dev_revive 26.11.: duck gets up in 0.6 s, jump never; a revived bot (revived lying, human test 26.11.) presses keys to get up from lying (box height 16) until it stands (height >= 60), for up to 6 s: 1 = jump, 2 = duck, 3 = jump and duck alternating; 0 = off. Log revive getup");
ConVar rcbot_empires_sniper_aim("rcbot_empires_sniper_aim", "1", 0, "a bot with a scoped rifle (scout_rifle, imp_rifle3) scopes in from 700 units, crouches, waits 0.6-1.1 s for its aim to settle on a new target and fires at most every 1.7-2.2 s (cycle 1.28 + kick recovery) instead of every cycle unscoped; aim itself unchanged. Log sniper shot");
ConVar rcbot_empires_vehicle_mg_no_damage("rcbot_empires_vehicle_mg_no_damage", "1", 0, "a vehicle MG that hits an infantry target for 1.2 s without damage aims at the body on the ground (origin + 12, e.g. a soldier revived lying); after 3 s without damage it takes another target for 10 s (stall-escalate who=vehicle-mg)");
ConVar rcbot_empires_vehicle_runover("rcbot_empires_vehicle_runover", "1", 0, "an armed vehicle runs a soldier over when its MG fired 2 s at him without damage or he is below the gun, and the straight way (< 1500, level, ground ahead) is safe; up to 6 s, then it leaves him for 10 s (stall-escalate who=vehicle-mg)");
ConVar rcbot_empires_humans_first("rcbot_empires_humans_first", "1", 0, "TODO 8.3: humans come first: engineers prefer hurt humans (and leave a bot patient for a hurt human in reach), serve ammo calls of humans before bots, and a bot repair call does not take over the request for a human-driven vehicle, while a damaged human vehicle nearby replaces a bot call");
ConVar rcbot_empires_buddy_wait("rcbot_empires_buddy_wait", "1", 0, "TODO 8.3: bots hold briefly when a human engineer heals them on foot or repairs their damaged vehicle, and multi-seat vehicle drivers pause briefly for a nearby human approaching to board (0 = off)");
ConVar rcbot_empires_personalities("rcbot_empires_personalities", "1", 0, "TODO 8.5: deterministic bot personalities derived from the fixed bot name (frontliner, flanker, hunter, builder) applying light weights to existing combat, vehicle, and objective decisions (0 = off)");
ConVar rcbot_empires_squad_doctrine("rcbot_empires_squad_doctrine", "1", 0, "Etappe C3: dynamic profile-free squad doctrine (infantry Breacher/Overwatch roles, multi-engineer Squad-Medic vs Lane-Builder weighting with single-engineer and Home-Bootstrap protection, and combat-vehicle Vanguard/Standoff staggering; 0 = exact neutral baseline)");
ConVar rcbot_empires_tactical_callouts("rcbot_empires_tactical_callouts", "1", 0, "TODO 8.6: rare, throttled tactical team callouts (enemy heavy armor, hot zone, medic request) and engineer response to human medic voice calls (0 = off)");
ConVar rcbot_empires_scout_hide("rcbot_empires_scout_hide", "1", 0, "TODO 5.31/5.25: scouts equip the Hide skill (128) and crouch still in cover or while scouting without close enemies so Empires stealth activates (0 = off)");
ConVar rcbot_empires_road_mines("rcbot_empires_road_mines", "1", 0, "TODO 5.31/5.25: grenadiers on foot drop anti-tank road mines along contested front lanes, flags, resource nodes and known enemy vehicle routes, up to 8 live mines (0 = off)");
ConVar rcbot_empires_group_push("rcbot_empires_group_push", "1", 0, "INFANTRY_PLAN step 1: a leading push infantry bot 900-2200 HU before its push goal pauses up to 4.5 s for a trailing push teammate on the same goal to close in (0 = off)");
ConVar rcbot_empires_pad_stall_escalate("rcbot_empires_pad_stall_escalate", "1", 0, "TODO K6: a vehicle stalled on the way to a repair pad tries the next pad entrance after 2 stalls and gives the retreat up after 4 (60 s retreat cooldown)");
ConVar rcbot_empires_nav_enemy_vehicle_block("rcbot_empires_nav_enemy_vehicle_block", "1", 0, "TODO K7: infantry stuck against an ENEMY vehicle blocks the mesh links through its box for 60 s for every bot (own vehicles keep the soft 15 s edge penalty)");
ConVar rcbot_empires_nav_keep_last_exit("rcbot_empires_nav_keep_last_exit", "1", 0, "Limit a block on the last navmesh exit to 60 s. If temporary blocks trap the bot or an engineer wall stalls it, try a clear step and replan the same order. 0 = legacy");
ConVar rcbot_empires_nav_trap_respawn("rcbot_empires_nav_trap_respawn", "1", 0, "A bot on foot whose plans all fail from one spot for 15 s, also to points nearby, respawns (60 s cooldown). 0 = off");
ConVar rcbot_empires_defend_fallback("rcbot_empires_defend_fallback", "1", 0, "A bot outside the defender share guards the threatened own flag when no other goal is left, instead of standing at the spawn. 0 = off");
ConVar rcbot_empires_nav_lip_escape("rcbot_empires_nav_lip_escape", "1", 0, "TODO K2: a stuck bot whose feet hit a building edge (hip height free, e.g. the repair pad lip) steps 64 units away along the hit face for 0.8 s before the next route");
ConVar rcbot_empires_commander_far_core("rcbot_empires_commander_far_core", "1", 0, "Commander engineer builds a core building (refinery, radar, factory, first barracks) outside his zone himself after two rounds without a free engineer, and treats buildings near his current vehicle position as inside the zone; 0 = old zone rule");
ConVar rcbot_empires_escort_standoff("rcbot_empires_escort_standoff", "500", 0, "Commander escort sends the engineer to a navmesh point this far from a distant resource point instead of its centre, so he does not block the refinery site (needs >= 250 from every friend) or jump against the point prop; 0 = old centre goal");
ConVar rcbot_empires_nav_wall_detour("rcbot_empires_nav_wall_detour", "1", 0, "Wave 2: Infantry and vehicle routes detour around all solid engineer walls (emp_eng_walls) taller than 52 HU (finished or unfinished), exempting wall entities that the planning engineer is actively building/repairing; 0 = walk the mesh through them");
ConVar rcbot_empires_factory_stand_retry("rcbot_empires_factory_stand_retry", "0.5", 0, "Seconds before a vehicle buyer in the factory bay repeats a failed stand-spot scan (about 25 ms each, ran every frame while the bay was occupied); 0 = every frame (old)");
ConVar rcbot_empires_factory_site_steps("rcbot_empires_factory_site_steps", "1", 0, "The commander's remote factory-site ground scan (70-90 ms on Palmbay) runs in steps of rcbot_empires_frame_heavy_budget_us per server frame; 0 = in one go (old)");
ConVar rcbot_empires_nav_detour_share_inside("rcbot_empires_nav_detour_share_inside", "1", 0, "Building detours that start inside the building box (bots spawning in a barracks) share the cached cell grid with other plans from the same height (ceiling rounded to 4 units) instead of planning alone each time (15-30 ms per plan); 0 = old: own grid per plan, exact ceiling");
ConVar rcbot_empires_nav_unreachable_cache("rcbot_empires_nav_unreachable_cache", "5", 0, "Seconds a failed foot path search remembers the nav areas it reached: a later search starting inside that set for a goal outside it fails at once instead of walking the whole mesh again (Palmbay one-way drops: 35-80 ms per failed search, up to 9 in one think); 0 = off");
ConVar rcbot_empires_nav_occupied_cache("rcbot_empires_nav_occupied_cache", "1", 0, "TODO 17: vehicle route planning caches per building which nav areas it blocks instead of tracing every area against every building on each plan (was up to 33 ms); 2 = also run the legacy scan and log vehicle-nav occupied-verify, 0 = legacy scan only");
ConVar rcbot_empires_vehicle_gap_cost("rcbot_empires_vehicle_gap_cost", "3", 0, "TODO 28 hot zones: extra vehicle route cost (times the segment length) for nav areas within half the vehicle width + 150 of two different buildings (a gap between buildings); 0 = off");
ConVar rcbot_empires_apc_flee_alone("rcbot_empires_apc_flee_alone", "1", 0, "TODO 30: a spawn APC that loses 10 percent of hull+armor within 5 s with no own soldier or vehicle within 1500 starts the normal retreat (vehicle apc-flee); 0 = only the hull threshold");
ConVar rcbot_empires_passenger_bail("rcbot_empires_passenger_bail", "1", 0, "TODO 30b: a bot riding as passenger gets out at once when the vehicle is about to die (hull below 25 percent or 15 percent of it lost within 2 s), also a Lawliet crew and at speed (vehicle passenger-bail); 0 = only the slow/no-driver/10 s exits");
ConVar rcbot_empires_vehicle_clutter_cost("rcbot_empires_vehicle_clutter_cost", "2.5", 0, "TODO 28 / Wave 8 hot zones: extra vehicle route cost per static prop (tree, rock) beyond the first within half the vehicle width + 100 of a nav area centre (at most 3); 0 = off");
ConVar rcbot_empires_vehicle_danger_cost("rcbot_empires_vehicle_danger_cost", "2.0", 0, "TODO 28c vehicle danger zones: soft extra vehicle route cost multiplier for nav areas near destroyed friendly vehicles (180 s decay) or known enemy turrets (fair intel), never blocking; 0 = off");
ConVar rcbot_empires_front_field("rcbot_empires_front_field", "1", 0, "TODO 27: commander heading to the front (pad/factory/turret yaw) from one vehicle distance field per team (reverse Dijkstra, rebuilt every 60 s or when the enemy CV moved) instead of one A* route per spot (pad search: 15 routes made a 505 ms frame, Canyon 15v15 20261129-194545); 0 = route per spot");
ConVar rcbot_empires_vehicle_slope_cost("rcbot_empires_vehicle_slope_cost", "1", 0, "Vehicle routes: climbing into a nav area steeper than 20 deg costs 6x its length, steeper than 30 deg 20x (times this value); downhill is free and nothing is closed, so routes go around cover craters (Canyon 20261129-194545: 5 of 6 NF vehicles stuck in one) unless there is no other way; 0 = off");
ConVar rcbot_empires_nav_wreck_detour("rcbot_empires_nav_wreck_detour", "1", 0, "Treat solid tank wrecks as obstacles in infantry routes, vehicle routes and vehicle drive-line checks; 0 = off");
ConVar rcbot_empires_lane_barracks_vf_first("rcbot_empires_lane_barracks_vf_first", "1", 0, "TODO 25: with the vehicle factory researched and none placed yet, the second lane barracks waits for the factory (the first one still comes first); 0 = both lane barracks before the factory");
ConVar rcbot_empires_squad_cohesion("rcbot_empires_squad_cohesion", "1", 0, "Squads stay together: a push bot ahead of a living teammate on the same goal waits on the whole way (not only 900-2200 before the goal), for teammates 700-3000 behind, up to 12 s, then 12 s cooldown; 0 = group push wait only near the goal (4.5 s, gap <= 1200)");
ConVar rcbot_empires_skirmish_engage_dist("rcbot_empires_skirmish_engage_dist", "1800", 0, "Infantry fight starts with a seen enemy within this distance (not only inside the weapon band, rifle 1050), so groups close in and fight instead of walking past each other while shooting; 0 = band only as before");
ConVar rcbot_empires_skirmish_min_dist("rcbot_empires_skirmish_min_dist", "0", 0, "Wave 2: minimum skirmish standoff distance (HU); 0 = class/weapon defaults from ComputeSkirmishBand; > 0 raises the close-range floor for non-shotgun weapons so bots backpedal while firing without blocking active build/flag/revive work");
ConVar rcbot_empires_frame_profile("rcbot_empires_frame_profile", "1", 0, "TODO 27: time think and player move of every bot; a server frame whose bots need >= 15 ms logs bot-frame with both totals and the three most expensive bots (userid:total/think us); 0 = off");
ConVar rcbot_empires_world_snapshot_cache("rcbot_empires_world_snapshot_cache", "1", 0, "Wave 5: central per-tick EmpiresWorldSnapshot + immutable SendProp/DataMap offset cache + PVS-per-update caching instead of N-fold entity scans and SendTable walks (0 = legacy)");
ConVar rcbot_empires_nav_wall_wreck_cache("rcbot_empires_nav_wall_wreck_cache", "1", 0, "Wave 5: incremental nav-area obstacle cache for walls/wrecks/buildings keyed by (entIndex, serial, quantizedBounds, solidFlags, halfWidth) with spatial grid lookup and O(1) engineer-wall exemption filter (0 = legacy)");
ConVar rcbot_empires_frame_heavy_budget_us("rcbot_empires_frame_heavy_budget_us", "2500", 0, "Wave 5: per-server-tick token-bucket CPU budget in microseconds for heavy background A* routes, two-sided FactoryRoute, APC staging, flow-field builds, and commander placement scans (0 = unlimited; short local combat/aiming always immediate)");
ConVar rcbot_empires_ray_lookahead_cache("rcbot_empires_ray_lookahead_cache", "1", 0, "Wave 5: cache valid vehicle repair hull aim points (~0.45 s within 12 HU / 5 deg) and 1100-HU vehicle passage/lookahead rays (~0.2 s within 45 HU) while keeping immediate close-collision rays live (0 = legacy)");
ConVar rcbot_empires_engineer_quota("rcbot_empires_engineer_quota", "-1", 0, "Field engineers per team (the commander does not count): -1 = auto, max(1, (players + 2) / 4), e.g. 3 for 11 players; N = fixed; 0 = off. One bot below the quota switches to engineer at its next death, preferring a dead bot, a squad without an engineer, not the only grenadier (log class-switch)");
ConVar rcbot_empires_dynamic_classes("rcbot_empires_dynamic_classes", "1", 0, "1 = normal bots dynamically switch classes on their next death based on team needs (anti-armor Grenadiers against enemy vehicles, trimming excess Scouts/Engineers into Riflemen/Grenadiers, factoring in human teammates); 0 = off");
ConVar rcbot_empires_factory_builders("rcbot_empires_factory_builders", "2", 0, "Engineers the commander sends to an unfinished vehicle factory at once; the nearest free or preemptable engineer goes first (DMZ human test 27.11.: one engineer walked 6500 HU, VF 131 s); 1 = old behaviour");
ConVar rcbot_empires_factory_gap("rcbot_empires_factory_gap", "300", 0, "Ground gap (HU, rotated footprints) the commander keeps between the vehicle factory and other own buildings, both ways (DMZ human test 27.11.: VF 130-180 HU beside the radar, engineer stuck in the gap); 0 = off");
ConVar rcbot_empires_building_vehicle_gap("rcbot_empires_building_vehicle_gap", "400", 0, "TODO 29: ground gap (HU, rotated footprints) the commander keeps between two large own buildings so a vehicle lane stays open instead of a half gap vehicles wedge in (turrets keep 96; the gap fallback still applies when no spot fits); 0 = 96 as before");
ConVar rcbot_empires_cv_max_climb("rcbot_empires_cv_max_climb", "22", 0, "9.8: commander CV routes do not climb into navmesh areas steeper than this many degrees (Palmbay shore banks); 0 = no limit");
ConVar rcbot_empires_seek_medic("rcbot_empires_seek_medic", "0.25", 0, "TODO K5: a bot below this health fraction (0 = off) with no enemy in sight walks to the nearest team engineer within 3000 units and waits there to be healed");
ConVar rcbot_empires_use_build("rcbot_empires_use_build", "1", 0, "1 = soldiers (not engineers) build and repair an own unfinished commander building or turret within 1000 units with +use (E) when no own engineer is within 450 of it, at most 3 per building (log use-build); 0 = off");
ConVar rcbot_empires_squad_engineers("rcbot_empires_squad_engineers", "2", 0, "Engineers wanted per bot squad: the auto engineer quota is at least this many per squad, a squad short of engineers is filled first, and a bot picked for such a squad that spawned in the last 20 s or stands within 1200 units of an own spawn dies at once to switch (log class-switch kill); 0 = old quota only");
ConVar rcbot_empires_engineer_max_share("rcbot_empires_engineer_max_share", "40", 0, "Most field engineers per team in percent of its players (10 players: 4, 15: 6), never below the auto engineer quota: squads short of engineers are only filled up to it, and surplus engineers switch at their next death; only with rcbot_empires_engineer_quota -1; 0 = no limit");
ConVar rcbot_empires_test_human_userid("rcbot_empires_test_human_userid", "0", 0, "test only: the bot with this userid counts as a human for rcbot_empires_humans_first and rcbot_empires_buddy_repair (0 = off)");
ConVar rcbot_empires_test_human_hold("rcbot_empires_test_human_hold", "0", 0, "test only (TODO K9): the bot of rcbot_empires_test_human_userid holds still in its vehicle and makes no bot calls, like a parked human driver");
ConVar rcbot_empires_select_owned_weapon("rcbot_empires_select_owned_weapon", "1", 0, "TODO K3: Empires bots switch to an owned weapon by weaponselect; 0 = old SetActiveWeapon, which creates a new weapon with free ammo on every call (endless grenades)");
ConVar rcbot_empires_lawliet_driver_stays("rcbot_empires_lawliet_driver_stays", "1", 0, "Lawliet: the APC driver stays seated and holds near the enemy CV while the crew fights on foot (0 = driver disembarks too)");
ConVar rcbot_empires_tank_escort("rcbot_empires_tank_escort", "1", 0, "TODO 8.4: one free engineer per team follows an own driven tank within 3000 HU about 350 HU behind it and repairs it there when it stands damaged");
ConVar rcbot_empires_buddy_repair("rcbot_empires_buddy_repair", "1", 0, "TODO 8.3: a free engineer bot repairs a damaged, standing own vehicle within 1200 HU unasked when a human drives it or it is parked empty (hull below 90 percent or an armor side below 85 percent); 2 = also bot-driven vehicles (test)");
ConVar rcbot_empires_self_preservation("rcbot_empires_self_preservation", "1", 0, "TODO 8.2: two teammates killed by the enemy within 8 s and 600 HU of a bot make it take cover or fall back 300-450 HU from the killer for 5 s instead of walking on (20 s cooldown); in a fight it backs off and breaks line of sight like when outnumbered");
ConVar rcbot_empires_grenadier_rpg_vehicle_priority("rcbot_empires_grenadier_rpg_vehicle_priority", "1", 0, "if 1, a grenadier with rockets breaks off any task (commander orders included) for an RPG shot at an enemy vehicle within 300-2600 units in sight, and only an enemy within 500 units interrupts that shot; 0 = old order (orders first, any visible enemy interrupts)");
ConVar rcbot_empires_vehicle_vf_grace("rcbot_empires_vehicle_vf_grace", "90", 0, "seconds after a team's first finished vehicle factory in a map before its bots start a vehicle purchase (infantry opening); once per map, a known living enemy vehicle or APC ends it at once; 0 = off");
ConVar rcbot_empires_squad_flanks("rcbot_empires_squad_flanks", "1", 0, "1 = from 3 free infantry bots the team director splits squads onto flanks left/right of the base axis (at least 1000 units off it), and from 6 free infantry into 3 lanes (Squad A left, B right, C center); bots without a squad or in a human-led squad spread as before; 0 = off");
ConVar rcbot_empires_lean_defense("rcbot_empires_lean_defense", "2", 0, "2 = no standing base defender and no hold goal on the own side while no alert is active (alerts and stabilize as before); 1 = standing defender only from 5 free infantry bots (floor 20 %, minima from 8/12 team bots); 0 = round 20 % (3 free bots: push/hold/defense)");
ConVar rcbot_empires_defend_patrol("rcbot_empires_defend_patrol", "1", 0, "if 1, a bot holding a defend or sector spot moves on to the next spot around it after 12 s instead of standing 30 s, and has to walk to within 100 of the spot (0 = 30 s hold, 250 arrive radius)");
ConVar rcbot_empires_hot_zones("rcbot_empires_hot_zones", "1", 0, "TODO 8.1: 3 deaths of a team on foot within 30 s and 700 HU make the spot hot for 90 s (each further death there renews it); routes of that team pay 1500 to enter and 3x per unit inside, so the next wave detours");
ConVar rcbot_empires_kill_spawn("rcbot_empires_kill_spawn", "0", 0, "Deprecated/disabled for living bots in the open field (Wave 1 fair-play): living bots never vanish via kill-spawn");
ConVar rcbot_empires_commander_orders("rcbot_empires_commander_orders", "1", 0, "the seated bot commander orders its free attacker bots to the next capture point (attack location)");
ConVar rcbot_empires_human_order_strict("rcbot_empires_human_order_strict", "1", 0, "Wave 2: explicit human commander orders (Move, Guard, Attack, Attack-Target, Cancel) strictly override TeamDirector, auto-building, crate/camera/turret detours, skirmish_pause_order and grenadier_rpg_vehicle_priority (0 = legacy)");
ConVar rcbot_empires_follow_human_squadleader("rcbot_empires_follow_human_squadleader", "1", 0, "Wave 2: squad bots follow a live human squadleader loosely offset (unless the human is in the CV, dead, or the bot has a direct commander order), fighting/building nearby and regrouping after respawn (0 = off)");
ConVar rcbot_empires_engibot_limit("rcbot_empires_engibot_limit", "2", 0, "maximum EngiBots per team (0-8)");
ConVar rcbot_empires_engineer_help_human("rcbot_empires_engineer_help_human", "2", 0, "with a human commander, up to this many engineer bots per team build and repair the team's unfinished or damaged buildings near the CV on their own (0 = only on the commander's guard order)");
ConVar rcbot_empires_engibot_leash("rcbot_empires_engibot_leash", "2500", 0, "EngiBots work only within this distance of their team CV (else their first spawn)");
ConVar rcbot_empires_engibot_max_humans("rcbot_empires_engibot_max_humans", "0", 0, "disable EngiBots and kick active ones when at least this many human players are connected (0 = no limit)");
ConVar rcbot_empires_engibot_names("rcbot_empires_engibot_names", "Builder Bob,Fix It Felix", 0, "comma-separated custom names for bought EngiBots (falls back to \"EngiBot NF/BE <n>\" when all listed names are taken or empty)");
ConVar rcbot_empires_engibot_respawn_time("rcbot_empires_engibot_respawn_time", "-1", 0, "Wave 3: custom respawn delay in seconds for EngiBots (-1 = game default, >= 0 = override respawn timer)");
ConVar rcbot_empires_engibot_build_rate("rcbot_empires_engibot_build_rate", "1.0", 0, "Wave 3: build and repair rate duty-cycle factor for EngiBots (0.1 to 1.0; 1.0 = full native engineer kit rate)");
ConVar rcbot_empires_engibot_free_tickets("rcbot_empires_engibot_free_tickets", "1", 0, "TODO 47: 1 = EngiBots consume 0 net team tickets (immediately refunds +1 ticket on finite-ticket respawns; stays dead at 0 tickets so a lost round still ends)");
ConVar rcbot_empires_engibot_start_count("rcbot_empires_engibot_start_count", "0", 0, "TODO 47: free EngiBots spawned once per round/map per team (0..rcbot_empires_engibot_limit) once a non-EngiBot player joins that team, or immediately for both teams when rcbot_wait_for_human_team is 0");
ConVar rcbot_empires_cv_repair_threshold("rcbot_empires_cv_repair_threshold", "0.5", 0, "Wave 3: unsolicited auto-repair of the Command Vehicle starts only when CV hull drops below this share (default 0.5) or any armor side drops below 0.25, repairing with hysteresis up to 0.90 (or 1.0 when idle / on explicit commander Guard order)");
ConVar rcbot_empires_vehicle_save_tier("rcbot_empires_vehicle_save_tier", "1", 0, "Wave 3: when Medium or Heavy tank is researched and funds are moderately close, briefly save instead of immediately buying a Light/AFV (disabled during base alert or when heavy tier is resource-locked; 0 = off)");
ConVar rcbot_empires_vehicle_aim_error("rcbot_empires_vehicle_aim_error", "1.0", 0, "Wave 3: human-like bell-curve drift and movement aim error scale for vehicle MG and lead against moving infantry/vehicles (0 = exact aim; stationary buildings exempt)");
ConVar rcbot_empires_vehicle_long_range("rcbot_empires_vehicle_long_range", "1", 0, "Tanks engage enemy vehicles from afar: the turret fires at a visible one up to 5500 units while the driver keeps his route, and a tank hit from up to 8000 units shoots back at the vehicle aiming at it (0 = only within 3500 units, 1 = both teams, 2 = NF only, 3 = BE only, for comparisons)");
ConVar rcbot_empires_vehicle_buy_weight("rcbot_empires_vehicle_buy_weight", "1.0", 0, "Wave 4b: personality-weighted probability scale for non-engineer bots to buy combat tanks (hunter ~0.80, frontliner ~0.50, flanker ~0.25; scales with team resources toward 1.0 above 2200 res; negative rolls cool down 45-60 s; 0 = disable voluntary combat-tank rolls)");
ConVar rcbot_empires_vehicle_min_res("rcbot_empires_vehicle_min_res", "550", 0, "Wave 4b: minimum team resources before bots buy combat tanks (automatic +350 buffer = 900 when a human is seated as own Commander; 1st Spawn-APC stays allowed below this floor, the team's very first vehicle needs only 330 without a human Commander; 0 = off)");
ConVar rcbot_empires_vehicle_heavy_min_res("rcbot_empires_vehicle_heavy_min_res", "1350", 0, "Wave 4b: minimum team resources before bots buy Medium/Heavy/Artillery chassis (automatic +550 buffer = 1900 when a human is seated as own Commander; Light/AFV stays allowed below this threshold; bypassed during base alert; 0 = off)");
ConVar rcbot_empires_guard_drive_empty_tank("rcbot_empires_guard_drive_empty_tank", "1", 0, "Wave 6: when a human commander or squadleader orders a bot to Guard an empty friendly combat vehicle, the bot accepts vocally (Roger), enters as driver, and preserves its custom loadout on repair pads (0 = off)");
ConVar rcbot_empires_vehicle_human_handover("rcbot_empires_vehicle_human_handover", "1", 0, "Wave 6: bot tank drivers yield the vehicle to a human passenger automatically after 5 s in an unarmed 2nd seat (combat tanks), or immediately in any vehicle when the human types drive/mine/out/get out in chat (0 = off)");
ConVar rcbot_empires_max_chassis_tier("rcbot_empires_max_chassis_tier", "3", 0, "Wave 6: highest vehicle chassis tier bots may purchase (0 = Jeep only, 1 = Light/AFV/APC, 2 = Medium, 3 = Heavy)");
ConVar rcbot_empires_allowed_classes("rcbot_empires_allowed_classes", "0,1,2,3", 0, "Wave 6: comma-separated list of Empires classes normal bots may spawn as or switch to (0=Scout, 1=Rifleman, 2=Grenadier, 3=Engineer)");
ConVar rcbot_empires_min_scouts("rcbot_empires_min_scouts", "0", 0, "Wave 6: minimum Scouts per team enforced by dynamic class balancing (0 = no floor)");
ConVar rcbot_empires_min_riflemen("rcbot_empires_min_riflemen", "0", 0, "Wave 6: minimum Riflemen per team enforced by dynamic class balancing (0 = no floor)");
ConVar rcbot_empires_min_grenadiers("rcbot_empires_min_grenadiers", "0", 0, "Wave 6: minimum Grenadiers per team enforced by dynamic class balancing (0 = no floor)");
ConVar rcbot_empires_min_engineers("rcbot_empires_min_engineers", "0", 0, "Wave 6: minimum field Engineers per team enforced by dynamic class balancing (0 = no floor)");
ConVar rcbot_empires_vote_follow_humans("rcbot_empires_vote_follow_humans", "1", 0, "Wave 6: when at least half of human teammates vote to kick the commander (emp_kick_commander), team bots vote with them and a bot commander steps down cleanly (0 = off)");
ConVar rcbot_empires_chat_revive("rcbot_empires_chat_revive", "1", 0, "Wave 6: when a dead human types revive in chat, a living bot Engineer in the squad triggers Squad Mass Revive (or replies with points needed and queues for 20 s; 0 = off)");
ConVar rcbot_empires_research_doctrine("rcbot_empires_research_doctrine", "-1", 0, "Wave 7: bot commander research doctrine (-1 = random per team/match among 1..3, 0 = legacy path, 1 = Bio+Chem Regen/HE/UML, 2 = Elec+Reactive/Homing/Railgun, 3 = Physics+Fission/Composite/Plasma)");
ConVar rcbot_empires_rifle_crouch_fire("rcbot_empires_rifle_crouch_fire", "1", 0, "Wave 8: riflemen crouch for mid/long-range rifle bursts (>= 400 HU) and continuously when firing an LMG/HMG (>= 220 HU; 0 = legacy)");
ConVar rcbot_empires_nav_prop_avoid("rcbot_empires_nav_prop_avoid", "1", 0, "Wave 8: enable local PathFollower::Avoid steering around clustered trees and props on foot (0 = off)");
ConVar rcbot_empires_bot_squad_cohesion("rcbot_empires_bot_squad_cohesion", "1", 0, "Wave 9: pure-bot squads receive unified objectives and stay in formation around their living bot squadleader inside the 3000-HU Squad-XP aura (0 = off)");
ConVar rcbot_empires_bot_squad_powers("rcbot_empires_bot_squad_powers", "1", 0, "Wave 9: living bot squadleaders actively trigger class squad powers (Revive/Heal, Armor/Charge, Damage, Recon) when squad points allow (0 = off)");
ConVar rcbot_empires_horn_boarding("rcbot_empires_horn_boarding", "1", 0, "TODO 11: when a human driver honks (emp_activate_vehichorn), nearby bots board free passenger seats (squad first, then team) and disembark at combat or hotspots (0 = off)");
ConVar rcbot_empires_squad_ride_along("rcbot_empires_squad_ride_along", "1", 0, "TODO 3.11 / 3.11a: free squadmates proactively board friendly multi-seat vehicles driven by their squad (and early jeeps on emp_rainbowroad), stay seated until combat/hotspots, and drivers pause briefly for boarding squadmates (0 = off)");
ConVar rcbot_empires_engineer_holster_kit("rcbot_empires_engineer_holster_kit", "1", 0, "User feedback 04.12.: engineers switch off the calculator/kit back to their firearm while walking, under fire, or facing enemies (0 = off)");
ConVar rcbot_empires_vehicle_drivers("rcbot_empires_vehicle_drivers", "-1", 0, "maximum concurrent combat-vehicle drivers per team including living human drivers (CV and Bill Nye not counted); -1 = ~30% of total team players with >= 50% infantry floor (+1/+2 wealth bonus at >= 1800/2800 res; 1st Spawn-APC allowed on top within infantry floor)");
ConVar rcbot_empires_vehicle_debug_mixed("rcbot_empires_vehicle_debug_mixed", "0", 0, "tests only: bought tanks get the MG on the cannon's fire button (mixed loadout, TODO 3.10d)");
ConVar rcbot_empires_vehicle_debug_team("rcbot_empires_vehicle_debug_team", "0", 0, "tests only: 2 or 3 = only bots of this team buy or adopt vehicles (infantry-vs-vehicle tests); 0 = both");
ConVar rcbot_empires_vehicle_debug_medium("rcbot_empires_vehicle_debug_medium", "0", 0, "tests only: bots treat the Heavy Tank as not researched and buy the Medium (dev_pad.sh with PAD_MEDIUM=1); 2 = neither Heavy nor Medium: Light Tank / AFV");
ConVar rcbot_empires_vehicle_debug_buy("rcbot_empires_vehicle_debug_buy", "0", 0, "tests only: with emp_sv_debug_build_vehicles 1 buy in place (also when a vehicle factory exists); 0 = only at a vehicle factory");
ConVar rcbot_empires_billnye("rcbot_empires_billnye", "-1", 0, "Bill Nye mode: one Scout bot of a team always takes a jeep, rams enemy vehicles off the map, stuns them when stuck and runs over infantry. -1 = on maps named *rainbowroad* for NF, 0 = off, 2 = NF, 3 = BE");
ConVar rcbot_empires_commander_engineer("rcbot_empires_commander_engineer", "1", 0, "the auto Commander seat goes to the team's first Engineer bot (Repair role); he leaves the CV to finish buildings near it when no other Engineer is close and idle");
ConVar rcbot_empires_commander_drive_from("rcbot_empires_commander_drive_from", "1000", 0, "Commander Engineer drives the CV toward a building farther than this before leaving it to build");
ConVar rcbot_empires_force_offsets("rcbot_empires_force_offsets", "0", 0, "Use the fixed game-object offsets even when the game binary (server_srv.so) is not a known build (Linux only; ignored on Windows): 0 off, 1 on");
ConVar rcbot_empires_placement_force_fallback("rcbot_empires_placement_force_fallback", "0", 0, "Test: force geometric building placement fallback instead of native Linux placement hooks (0 = native on Linux / automatic fallback when unavailable, 1 = force geometric fallback)");
ConVar rcbot_empires_commander_boomtank("rcbot_empires_commander_boomtank", "1", 0, "Commander bot drives the CV over enemy infantry inside the base zone: 0 off, 1 on except rainbowroad maps, 2 on everywhere");
ConVar rcbot_empires_engineer_turrets("rcbot_empires_engineer_turrets", "1", 0, "Engineer bots build MG and ML turrets on the front side of own refineries");
ConVar rcbot_empires_engineer_deployables("rcbot_empires_engineer_deployables", "3", 0, "Engineer deployables at own refineries (bits): 1 = radar and camera, 2 = three-part wall on the enemy side");
ConVar rcbot_empires_build_ref_walls("rcbot_empires_build_ref_walls", "1", 0, "1 = allow automatic refinery wall building by engineers/commanders; 0 = disable all automatic refinery walls");
ConVar rcbot_empires_vacancy_revive("rcbot_empires_vacancy_revive", "1", 0, "if 1, bots may run the death-vacancy Engineer Mass Revive transaction (promote/revive/restore) on a consumed per-vacancy-epoch basis");
ConVar rcbot_empires_lawliet("rcbot_empires_lawliet", "1", 0, "Lawliet mode (desperation APC rush on the enemy CV): 0 = off, 1 = auto when losing in research & map control, 2 = force NF, 3 = force BE");
ConVar rcbot_empires_vehicle_highway_cost("rcbot_empires_vehicle_highway_cost", "1", 0, "Wave 4 (TODO 77): map-agnostic geometric terrain-highway cost in BuildVehiclePath (all-direction slope/camber > 4.9 deg, neighbor surface roughness, and 0..380 HU wide-corridor medial-axis centering); 0 = off");
ConVar rcbot_empires_vehicle_road_overlay_bonus("rcbot_empires_vehicle_road_overlay_bonus", "0.16", 0, "Wave 4 (TODO 77): admissible off-road penalty on maps with a verified BSP LUMP_OVERLAYS road network (>= 12 drivable road areas) so routes prefer painted roads when clearance >= 110 HU; 0 = off");
ConVar rcbot_empires_vehicle_corridor_smooth("rcbot_empires_vehicle_corridor_smooth", "1", 0, "Wave 4 (TODO 77): clearance-centered elastic corridor spine smoothing on open BuildVehiclePath segments between pinned tight-gate precisePoints and endpoints; 0 = raw portal clamp");
ConVar rcbot_empires_vehicle_lane_pass("rcbot_empires_vehicle_lane_pass", "1", 0, "Wave 4 (TODO 77): speed-adaptive steering slew-rate damping, smooth replan waypoint handoff, and situational right-hand passing when an oncoming friendly vehicle approaches on a wide corridor; 0 = off");
ConVar rcbot_listen_dist("rcbot_listen_dist", "512", 0, "the distance for bots to hear things");
ConVar rcbot_footstep_speed("rcbot_footstep_speed", "250", 0, "the speed players can go when you first hear them make footsteps");
ConVar rcbot_bot_squads_percent("rcbot_bot_squads_percent", "50", 0, "the percentage of time bots make squads with other bots");
ConVar rcbot_tooltips("rcbot_tooltips", "1", 0, "Enables/disables help tooltips");

ConVar rcbot_debug_notasks("rcbot_debug_notasks", "0", 0, "Debug command, stops bots from doing tasks by themselves");
ConVar rcbot_debug_dont_shoot("rcbot_debug_dont_shoot", "0", 0, "Debug command, stops bots from shooting everyone");
ConVar rcbot_debug_show_route("rcbot_debug_show_route", "0", 0, "Debug command, shows waypoint route to host");
ConVar rcbot_tf2_autoupdate_point_time("rcbot_tf2_autoupdate_point_time", "60", 0, "Time to automatically update points in TF2 for any changes");
ConVar rcbot_tf2_payload_dist_retreat("rcbot_tf2_payload_dist_retreat", "512.0", 0, "Distance for payload bomb to be greater than at cap before defend team retreats");
ConVar rcbot_spy_runaway_health("rcbot_spy_runaway_health", "70", 0, "health which spies run away after attacking");
ConVar rcbot_supermode("rcbot_supermode", "0", 0, "If 1 will make every bot skill and reaction much higher");
ConVar rcbot_addbottime("rcbot_addbottime", "5", 0, "The time in seconds for bots to be added after another");
ConVar rcbot_gamerules_offset("rcbot_gamerules_offset", "5", 0, "offset for gamerules object");
ConVar rcbot_datamap_offset("rcbot_datamap_offset", "0", 0, "offset for datamaps");
ConVar rcbot_bot_quota_interval("rcbot_bot_quota_interval", "10", 0, "Interval between bot quota checks, 0 or lower to disable");
ConVar rcbot_bots_enabled("rcbot_bots_enabled", "1", 0, "1 = enable normal bots (auto-fill, bot_quota.ini, rcbotd addbot); 0 = disable normal bots and kick active ones without affecting EngiBots");
ConVar rcbot_show_welcome_msg("rcbot_show_welcome_msg", "1", 0, "Show welcome message on player connect");//Not referenced properly? [APG]RoboCop[CL]
ConVar rcbot_force_class("rcbot_force_class", "0", 0, "Force bots to choose specified class, kills alive bots on change (1 - 9, set to 0 for none)");
ConVar rcbot_ignore_spectators("rcbot_ignore_spectators", "1", 0, "Ignore spectators when calculating target number of bots (while always keeping 1-2 server slots free for joining humans)");
ConVar rcbot_wait_for_human_team("rcbot_wait_for_human_team", "1", 0, "1 = automatic bot filling (min_bots/max_bots, bot_quota.ini) waits until a human has joined a playing team; manual addbot is not affected");
ConVar rcbot_nonrandom_kicking("rcbot_nonrandom_kicking", "0", 0, "Choose newest bot from largest team when kicking bots");
ConVar rcbot_nonrandom_profile("rcbot_nonrandom_profile", "0", 0, "Choose first free bot from profile list when creating bots");

// Synergy CVars
ConVar rcbot_runplayercmd_syn("rcbot_runplayer_cmd_syn", "424", 0, "offset of the Synergy PlayerRunCommand function");
ConVar rcbot_syn_use_search_range("rcbot_syn_use_search_range", "256", 0, "Sets the maximum button search range.", true, 150.0f, true, 1024.0f);

// Counter-Strike:Source Cvars
ConVar rcbot_css_economy_eco_limit("rcbot_css_economy_eco_limit", "2000", 0, "If the bot money is less than this, it won't purchase anything.");

ConVarRef sv_gravity("sv_gravity");
ConVarRef mp_teamplay("mp_teamplay");
ConVarRef sv_tags("sv_tags");
ConVarRef mp_friendlyfire("mp_friendlyfire");
ConVarRef mp_stalemate_enable("mp_stalemate_enable");
ConVarRef mp_stalemate_meleeonly("mp_stalemate_meleeonly");

// For CS:S
ConVarRef mp_roundtime("mp_roundtime");
ConVarRef mp_c4timer("mp_c4timer");

void RCBOT2_Cvar_setup(ICvar* cvar) //'cvar' hides global declaration from /public/icvar.h [APG]RoboCop[CL]
{
    if (cvar == nullptr)
    {
        return; // Handle null pointer gracefully
    }

    ConVar* svTagsVar = cvar->FindVar("sv_tags");

    if (svTagsVar == nullptr)
    {
        return; // Handle missing variable gracefully
    }

    std::string sv_tags = svTagsVar->GetString();
    if (sv_tags.find("rcbot") == std::string::npos)
    {
        sv_tags += ",";
        sv_tags += "rcbot";
        svTagsVar->SetValue(sv_tags.c_str());
    }
}
