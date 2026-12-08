# Engineer Mechanisms

Static analysis of `server_srv.so`.

## Confirmed Entry Points

- `Command_emp_revive` (`0x0064d670`) is the individual revive command. It requires a dead same-team player, an active NF/IMP Engineer kit with at least 50 clip units, and a requested position within 512 HU. Its success path deducts 50 clip units, calls `CEmpPlayer::Revive`, emits `player_revive`, and the revive function emits `NF_engineerkit.revive`.
- `CWeaponNFEngineerKit::PrimaryAttack` (`0x003cf110`) selects targets through a trace. It supports same-team player healing/biological-agent removal, building repair, vehicle armor-side repair, and the selected Engineer deployable.
- `CWeaponNFEngineerKit::SecondaryAttack` selects a build item. PrimaryAttack dispatches placement. `BuildWalls` collects two endpoints and calls `CEmpGameRules::CompleteWalls`.
- `CEngineerCrate::Use` (`0x0062bc60`) is the teammate resupply interaction; it requires an alive same-team user and gives eligible ammo from the crate.

## Repair and Heal

- Player healing calls the target `CEmpPlayer::SetHealth`, removes biological-agent state, and consumes one kit round on success. The amount uses an unresolved player float at `+0x1e20`; range and cadence remain data-driven.
- Building repair calls `CEmpBuilding::Repair(float)`, which clamps health to the maximum and may reject an opaque state byte at `+0x498`. The kit consumes one round on success.
- Vehicle repair calls `CEmpTank::HealArmorSide` for the side selected from the hit point. The kit path establishes armor-side repair; no chassis-health repair call was found.
- No separate Engineer blueprint-progress action was identified. Building health is advanced through the repair path (measured: 1 clip round = 1 HP, about 4.7 HP/s; without clip 2 HP/s).

## Walls and Deployables

- Observed build-item values: `1` MG turret, `2` ML turret, `4` camera, `5` radar, `6` walls, `7` ammo crate (`BuildAmmoCrate` 0x3ce830, placed at once, cooldown `m_flEngineerNextSupply`; corrected 2026-11-14, earlier note had 0 crate / 7 walls). Other values remain unresolved.
- `GetBuildLocation` performs aim/attachment and geometry traces. Turret and detection allotment checks exist. Numeric range and small-deployable costs remain unresolved.
- Wall completion uses team/building properties, wall limits, `CanBuildAt`, collision/surface traces, and resource checks. `CEngineerWalls::Destroy` updates wall-count accounting.

## Skills and Bot Observations

- `SKILL_REVIVE`, `m_bSkillRevive`, `m_bSkillIncreasedHeal`, and `m_bSkillIncreasedRepair` are present, but no exact Engineer class ID or class-to-skill mapping was established. No direct revive-skill gate was mapped.
- Network-variable names include `m_iEngineerBuildItem`, Engineer wall/turret/detection allotments, and `m_flEngineerNextSupply`.
- Bot decisions need player life/team/position/health, active Engineer kit and clip, target health/team/type, build selection/allotments, and placement visibility. Heal amount, some target-state gates, and placement acceptance remain server-internal or unresolved.

## Normal Invocation Paths

- Individual revive: `COMMAND` (`emp_revive`, after confirming normal dispatch).
- Heal, building repair, vehicle armor repair, and deployable placement: Engineer-kit `WEAPON PRIMARY ATTACK`.
- Build-item selection: Engineer-kit `WEAPON SECONDARY ATTACK`.
- Resupply: crate `ENTITY INTERACTION` (`IN_USE`-style use).
- Do not invoke final-effect helpers directly when a normal command, weapon action, or entity interaction exists.

## Open Questions and Runtime Backlog

Resolve the heal float/skill mapping, numeric PrimaryAttack range and cadence, revive health restoration and command registration, deployable costs/geometry, wall recycle dispatch, and crate timers/refill values.

## Turret upgrade (emp_eng_upgrade)

Source: `server_srv.so`, `Command_emp_eng_upgrade(CCommand const&)` 0x650830. Run-confirmed 2026-11-20 (`dev-runs/20261120-195907`): a bot client command `emp_eng_upgrade` at 48 units from its own full turret raised level 1->2 and 2->3, health dropped to 25/100 and was rebuilt. The skill gate only appears after a respawn with rank points > 29 (`emp_increase_rank` with sv_cheats, 5x -> 50 points).

- Caller: `UTIL_GetCommandClient()` dynamic_cast to `CEmpPlayer`; requires byte `+0x121e` != 0. `+0x121e` = `m_bSkillTurretUpgrade`, `+0x121f` = `m_bSkillRevive` (labels from `Command_emp_debug_skills` 0x64b4c6/0x64b4f3; not a SendProp). No active-weapon check, no class check beyond the skill.
- Trace: start = eye position (vfunc 0x440), dir = AngleVectors(EyeAngles + PunchAngle), length **115.0** (`.rodata` 0x9d5a48), mask 0x4600400b (MASK_SHOT), `CTraceFilterSimple(player, 0)`.
- Hit entity: `GetServerClass()->m_pNetworkName == "CTurret"` (0x650b1c, string 0x9d4639; MG and ML turrets of both teams), then dynamic_cast `CTurret`.
- Checks on the turret (DT_EmpBuilding SendProps, `ServerClassInit<DT_EmpBuilding>` 0x61bf50):
  - `m_iOwner` (+0x494) == player entindex -> only the builder can upgrade (0x650b8f).
  - max level = `3 - player.m_iTurretRestrict` (+0x1cfc; set by brush `emp_eng_restrict`, keyvalue `turretRestrict`). If `m_iUpgradeLevel >= max` -> ClientPrint HUD_PRINTTALK `#emp_turretlevel_max` and abort.
  - `m_iUpgradeLevel` (+0x4ac) > 2 -> abort (hard cap 3).
  - `m_bFullyBuilt` (+0x492) must be true, else silent abort.
  - No resource cost, no clip use, no cooldown, no research check in the command itself (the building script lists `"Research" "Upgraded ... Turrets Lvl 2/3"` for `*_lvl2/3`; where that is enforced is not checked).
- Effect: `m_bFullyBuilt = false`, `CEmpBuilding::SetBuildingLevel(level+1)` (0x61dbd0; no-op while `m_bRecycling` +0x498), `CTurret::UpdateModel()`, `CTurret::SetHealth(GetBuildingData()->starting health)` (data +0x64, `"starting health"`; lvl1 turrets 25/100). So the turret drops to starting health and must be built up again with the Engineer kit.
- Map caps (2026-11-20): the player's `+0x1cfc` is the current turret restriction. `CEmpEngRestrict::StartTouch`
  0x636e70 copies the brush's `m_iTurretRestrict` (+0x358, keyvalue `turretRestrict`) into it; `EndTouch` 0x636ac0
  and `CEmpPlayer::Spawn` (0x66aaae) reset it to the map default `CEmpParams+0x33b4` (datamap `m_iTurretRestrict`,
  keyvalue `turretRestrict` of `emp_info_params`). The kit refuses turrets when it is 3 (0x3cfb61).
  Map defaults found: `con_urbanchaos` and `con_glycencity` = 1 (max level 2 everywhere); restrict brushes with 1/2
  on `con_urbanchaos`, `con_glycencity`, `con_eastborough`, value 3 (no turrets) on many maps, 0 on some.
  Run-confirmed: an engineer on `con_urbanchaos` read 1 at spawn (`dev-runs/20261120-200418`), on crossroads 0.
- Level values: constructor sets `m_iUpgradeLevel = 1`; valid 1..3. Bot reads it as netprop `m_iUpgradeLevel` (DT_EmpBuilding, int 8 bit unsigned, offset 0x4ac) on the turret entity; `m_bFullyBuilt` and `m_iOwner` likewise.

## MG turret placement: silent rejections (expert, 2026-11-14, static only, not yet measured)

- No research check on the MG path: `CWeaponNFEngineerKit::BuildMGTurret` 0x3ce8e0, `GetBuildLocation` 0x3cd800;
  `CEmpBuilding::Spawn` 0x61ca00 uses `GetBuildingLevel` 0x38d0e0 only for the level (>= 1). Turrets were placed
  with `emp_sv_research_complete 0` (run 110533), so research is not the cause of run 121241's 15 failures.
- Allotment: `ReEquip` sets `m_iEngineerTurretsAllotted` = 1 (0x6650a9), 2 above rank 3. Limit reached → TextMsg
  "You've reached your maximum allotted number of turrets" (0x96b08c, call 0x3d020d). Restriction brushes also send
  `#eng_restriction_*` text (`ClientPrint`, 0x3d009b). CORRECTION: the bot's textmsg log never shows game
  `TextMsg` (all dev-runs contain only RCBot's own HintText/SayText), so neither rejection is excluded.
- `PrimaryAttack` returns silently while `IsCommander` (+0x1438) is set (0x3cf152).
- Further silent aborts: kit clip 0 → `ItemPostFrame` 0x323dd7 calls `HandleFireOnEmpty` instead of `PrimaryAttack`;
  player in a vehicle (0x3cf20a); `GetBuildLocation` rejects: vehicle-factory ramp closer than 500 (0x3cda12), swept
  box ±50 hits something (0x3ce21f), ground hit farther than 150 or normal z < 0.7 (0x3cde5d/6f), any entity in the
  turret box, players included (0x3ce1c1).
- `m_iEngineerBuildItem` is reset to 0 only after a successful build (0x3d01f7); still 1 after the attempt = rejected.
  Consequence (measured 2026-11-27): while it stays non-zero, PrimaryAttack keeps dispatching to placement, so the
  engineer cannot repair or construct anything (barracks 50/250 for 67 s → `FAIL_STALL`; with `engSelect 0` before
  the repair attack: 50 → 250 in 11 s). The bot now deselects before every repair attack.
- The bot presses attack once for 0.35 s (`bot_empires_engineer.cpp` ~1789) and then waits for the deadline, so one
  short rejection costs the whole attempt.

### GetBuildLocation 0x3cd800 in order (expert, 2026-11-14, static)

1. Vehicle factory (GetBuildingType 5) with attachment "ramp" closer than 500 to the eye → reject.
2. Box ±50 along eye → eye + 150·view, mask 1, `CTraceFilterEngRestrict` (entities only): hits only
   CEmpEngRestrict, CEngineerMapBrush, CEngineerMapObject (none within ±1500 of the crossroads bases).
3. Water trace (mask 0x20).
4. `UTIL_TraceLine` MASK_SHOT, group 0, length 150 (0x3cde46): must hit, normal.z ≥ 0.7, `DidHitWorld`, team-0 BSP model;
   0x3cdf2d also rejects normal.z < 0.9 with normal.x < -0.2.
5. Box ±25 × 0..25 at the spot, `CTraceFilterOnlyPlayersAndVehicles` team 0: any player or vehicle → reject.
- The game filter ignores `emp_resource_point` (ShouldCollide); the bot's `CEmpiresEngineerShotTraceFilter` does not,
  so the bot's `build=trace` line is no evidence (NF turret 541 stood on the floor although the bot trace hit point 135).
- MG branch 0x3d0193 builds only while `m_iEngineerTurretsBuilt` (0x129c) < `m_iEngineerTurretsAllotted` (0x1298).
  0x1298 is written only in the constructor (0) and ReEquip (1); 0x129c in AddTurret/RemoveTurret/InitialSpawn/constructor.
- Same BE stand spots at refinery 136 worked in runs 110533/111419/114814 and failed in 125445: a state, not geometry.
  Most likely (unproven): allotment (built ≥ allotted) after commander seat in/out, or the restriction state 0x1cfc==3.
  Next: print built/allotted/kit_clip/build_item/m_bCommander at `no-new-mg-turret-observed`
  (`bot_empires_engineer.cpp` ~2111) and check why `Hook_UserMessageBegin` (`bot_plugin_meta.cpp` ~395) never sees TextMsg.

### TextMsg hook (expert, 2026-11-14, static)

- The plugin installs its message hooks on `VEngineServer021`; the Empires game binary uses
  `VEngineServer023` for `UTIL_ClientPrintFilter` (`UserMessageBegin` slot 43, `MessageEnd` slot 44).
  The engine factory returns different interface subobjects for 021 and 023, so the existing
  hook does not intercept the game's calls. `AddRecipient` does not exclude fake clients.
- A separate hook on 023 could capture these messages; this has not been implemented or tested.
  Direct failure-state logging is the smaller diagnostic for the turret case.

## Supply crate (item 7): why the bot placed none (expert, 2026-11-15, static)

- `PrimaryAttack` item-7 branch (0x3cfb9b..0x3cfbbb, 0x3d0be0): only `m_flEngineerNextSupply` (+0x12a8) > curtime
  (ClientPrint "You cannot build a supply crate...") and `BuildAmmoCrate` 0x3ce830. No research, allotment, clip cost
  or build state. Common gates before it: not commander (0x3cf152), kit clip > 0 (ItemPostFrame), not in a vehicle
  (0x3cfb35), `+0x1cf4 == 2` (`#eng_restriction_all`, 0x3d033e). On success item -> 0 (0x3d0c0d) and next supply =
  curtime + `+0x12ac`.
- `BuildAmmoCrate` calls ChangeTeam and Spawn first, then `GetBuildLocation` (turrets: the reverse); on failure the
  crate is removed. `GetBuildLocation` rejects for every item except walls when a vehicle factory "ramp" attachment is
  within **625** of the eye (500 for walls; 0x96b814/0x95a89c). Player/vehicle box (±25, 0..25) uses a filter without
  pass entity: an aim spot closer than about 41 to the bot's centre hits the bot itself.
- Cause in run 20261115-002134 (crossroads, `ammo-crate miss item=7`): the attack never reached the game.
  `CBot::think` calls `modThink`/`getTasks` (where `handleEmpiresAmmoRequest` calls `primaryAttack(true, 0.35f)`)
  and afterwards `handleWeapons`; `CBotEmpires::handleWeapons` without a visible enemy calls
  `m_pButtons->letGo(IN_ATTACK)` before `doButtons`. The MG-turret action works because `handleWeapons` returns early
  while `isEmpiresEngineerBuildActionActive()`. Fix: the same early return while the crate action aims or observes.

## Seismic grenade (measured 23.11.2026, emp_crossroads, 1x)

- Weapon script (`scripts_dir.vpk`, `weapon_emp_{nf,imp}_seismic_grenade.txt`): Damage 20, Explosion Radius 300,
  Explosion Falloff Offset 0.5 (full damage within 150), Grenade Timer 6. Projectile classes
  `emp_nf_seismic_grenade_projectile` / `emp_imp_seismic_grenade_projectile`; detonation removes the entity.
- Damages every building. `InfantrySeismicResist` is a resistance: barracks (0) lost exactly 20 per hit
  (250 HP barracks destroyed by 14 throws). Turrets -0.7 / engineer camera+radar -1.0 should take extra
  damage (not measured yet), walls 0.5 half.
- Throw: `CBaseSDKGrenade::ThrowGrenade` 0x445240 formula confirmed (view pitch p -> a = -10 + p*10/9,
  v = min(750, (90 - a) * 6), plus player velocity). Measured launch ~640 u/s at p = -10.
- **Gravity of the projectile is ~0.4x: g = 317..322** (apex and descent of a traced throw,
  run 20261123-015951), not sv_gravity 800. Flat range at v 750 / 45 deg is ~1750 standing.
- Fuse: detonation 4.7-4.8 s after the bot releases attack.
- `emp_building_vehicle_physbox` (barracks: OBB +-496 x +-360 x +-272, solid 6, studio mesh) stops
  grenades: a throw at the barracks centre bounced back off the box face ~350 from the centre.
  Aim at the floor in front of the box.
- The engineer's seismic ammo read 6 before every throw (23 throws in one life): no visible depletion.
- Own grenades landing ~130-170 from the thrower cost it ~1 HP each (100 -> 80 over 23 throws).
- With no player left on the enemy team, destroying its barracks ends the round: every player gets
  flag 0x40 and freezes in place (looked like a bot stall in the 1-bot test).

## Walls (item 6): placement conditions (expert, 2026-11-24)

Static analysis; not measured. Also covers camera/radar (items 4/5).

- `PrimaryAttack` 0x3cf110 dispatch on `m_iEngineerBuildItem` (+0x128c) at 0x3cfb6e..0x3cfb9e: 1 MG, 2 ML, 4 camera
  (0x3d0588), 5 radar (0x3d08e0), 6 walls (0x3d0b75 -> `BuildWalls`), 7 crate. Common gates before it: not commander,
  clip > 0, not in vehicle, `+0x1cf4` (1 + item 6 -> `#eng_restriction_walls`; 2 -> restriction all), `+0x1cfc == 3`.
- Items 4/5: only gate is `m_iEngineerDetectionBuilt` (+0x12a4) < `...Allotted` (+0x12a0), else "maximum allotted number
  of surveillance devices". `BuildCamera` 0x3ceb00 / `BuildRadar` 0x3cebe0 create `emp_eng_camera` / `emp_eng_radar`,
  ChangeTeam, `GetBuildLocation` (same non-wall path as MG/crate), then Spawn; on success item -> 0 and `AddDetection`.
  No research, rank, cooldown or resource check. Nothing gates 4/5/6 that does not also gate 1.
- `BuildWalls` 0x3cecc0: `GetBuildLocation(NULL, ...)` (item 6 takes its own branch 0x3ce388; no player box, no
  vehicle-factory 625 rule, 500 instead); a zero vector is ignored. Point count at kit +0x5c4, points at +0x5c8 / +0x5d4.
  Count 0 -> store first point, count 1. Count 1 -> store second point, `CompleteWalls(p0, p1, owner)`.
  On success p0 = p1 and count stays 1 (walls chain: the next click extends from the last end). On failure nothing is
  reset; the next click is again a second point against the old p0. Count is reset to 0 only by `Holster` (0x3cc25c),
  `SecondaryAttack` (0x3cc330) and the constructor. No time window, no item reset (item stays 6 after success).
- `CompleteWalls` 0x397fc0 (player path; commander path differs):
  1. p0 or p1 zero, or p0 == p1 -> fail. Yaw from atan(|dx|/|dy|).
  2. Creates `emp_eng_walls` (0x9599c8), spawns it to read its OBB; piece width = OBBmaxs.y - 2.
     Pieces n = max(1, int(len2D / width)); remainder >= 0.75 -> n+1.
  3. Allotment: 3*n + f(remainder*3) > `m_iEngineerWallsAllotted` (+0x1294) - `...Built` (+0x1290) -> "maximum allotted
     number of walls" (0x959ce8). 30 allotted -> at most about 10 pieces.
  4. Per piece: two ground traces (+-300 z, mask 0x400b) at both ends must hit world BSP with normal.z >= 0.7, else fail
     silently; box trace over the piece with mask 0x200400b (includes CONTENTS_MONSTER): any non-world entity (players,
     buildings, turrets) -> fail. `CanBuildAt` 0x397af0 is only called in the commander branch.
  5. Team wall limit (`GetWallLimit`, `#comm_reached_wall_limit`), then built += cost.
- Bot finding (run 20261124-115412 and radar run 115517): `bot_empires_deployables.cpp` presses `primaryAttack(true, 0.35)`
  but `CBotEmpires::handleWeapons` (bot_empires.cpp ~1962) has no early return for `m_deploy`, so the no-enemy branch
  calls `letGo(IN_ATTACK)` before `doButtons`, the same bug as the crate (2026-11-15). The MG works because it runs
  through the build action (`isEmpiresEngineerBuildActionActive`). The bot's "first-point" log line is only a timer.
- Holding attack across several refires calls `BuildWalls` repeatedly; a jittered second aim point would complete a
  one-piece wall next to p0 (n >= 1). A single short press per endpoint is safer.

## Kit clip refill and the repair upgrade during construction (static, 2026-11-25)

- The kit clip is `m_iClip1` (+0x4c8), script `clip_size 100`, ammo type `AMMO_ENGINEER_RESOURCES`.
  `CWeaponNFEngineerKit::Reload` (0x3be0b0) is a stub (returns 1). The clip only grows in `RegenerateAmmo`
  (0x3cc830): clip += player +0x12b4 every player +0x12b0 seconds, up to player +0x12b8.
- The engineer supply crate does **not** refill the clip: `CEngineerCrate::Use` (0x62bc60) calls `TryGiveAmmo`
  for the active weapon and weapon slots; `GiveAmmo` (0x62bb50) adds a quarter of the class maximum of the weapon's
  primary ammo type to the player's reserve (vfunc +0x408, table 0xc3547c, doubled with flag +0x1222). The kit never
  moves reserve into the clip.
- Construction is the repair path: `PrimaryAttack` calls `CEmpBuilding::Repair(amount)` (0x3d09a6) and then
  `DeductAmmo(1)` (0x3d0329). `amount` = kit `+0x8f4` ("Repair Amount" 1), multiplied by `+0x8fc` ("Repair Modifier" 2)
  when the repair-upgrade effect byte +0x121d is set (0x3cf5cd -> 0x3cfc90). The upgrade therefore doubles build HP per
  clip unit and also the clip-less rate (regenerated units are spent at once). A global at 0xbf9bbc (+0x30 != 0)
  forces amount 100 (likely a debug/instant-build convar).
- The bot can choose skills only after its first spawn, so without help the first life ran without the upgrade
  (Palmbay run 20261125-144235: `active repair=0` for 15 min). The bot now sets the slot-1 effect byte and active
  slot like a pre-spawn choice (`rcbot_empires_engineer_first_perk_now`).

## Wall point counter reset needs a selected item (expert 2026-11-28, static)

- `CWeaponNFEngineerKit::SecondaryAttack` 0x3cc2e0: with `m_iEngineerBuildItem` (+0x128c) == 0 it jumps to 0x3cc560;
  `CBasePlayer::IsInAVehicle()` (vtable +0x4cc, 0x5d4030) false -> 0x3cc376, skipping the counter reset at 0x3cc330 (`kit+0x5c4 = 0`).
- `kit+0x5c4` is otherwise cleared only in `Holster` (0x3cc25c) and the constructor (0x3cd51c); `engSelect` does not touch it.
  The BE kit is the same class (no own `SecondaryAttack`).
- Effect (coast 20261128-164103, engineer 13): wall chain leaves the counter at 1, a camera job ends with `engSelect 0`,
  the next wall job's right-click reset does nothing and stage 2 waited for a zero counter until the 360 s job limit.
- Bot fix: select item 6 (`engSelect 6`) before the right click when the item is 0 and the counter > 0; escalate after 3 resets.

## Wall height and jumping over it (static + measured, 2026-12-04)

- Jump: `CGameMovement::CheckJumpButton` 0x3f56a0 uses 259.23 at gravity 800 (0x977410), else sqrt(84 * gravity) = 42 HU.
  Hulls (`g_EmpiresViewVectors` 0xbfc9a0, set at 0x2b137a): 72 standing, 46 ducked. Ducking in the air lifts the feet by
  26, so a crouch jump reaches 68 HU (measured peak 68-70). A jump out of a held crouch only reaches 42.
- Wall height: `CEngineerWalls::SetHealth(int)` 0x639060 moves the whole model. Rise over full build =
  0.25 * maxs.z - mins.z, linear from 25 HP to max HP; BE (team 3) stands 7 lower.
  A new piece starts at 25/100 HP: NF 55.5, BE 57.5 HU above the ground, then about 1.5 HU per HP, so it can be jumped
  up to about 31 HP. Finished pieces are 160-170 HU high.
- Collision (local): origin at one end, long side along local Y (0..256). `mins/maxs` for `team=2` in the test server:
  (-38 0 -64)-(40 259 207); `team=3`: (-16 0 -64)-(16 256 172).
- `Spawn()` 0x638d60 assigns team 2/3 only for the class names `emp_building_nf_wall` / `emp_building_imp_wall`.

## `emp_eng_map_brush` (`CEngineerMapBrush`) and `emp_eng_restrict` (`CEmpEngRestrict`)

Verified in `server_srv.so` (08.12.2026):
- `CEngineerMapBrush::Spawn()` (`0x630470`) reads `initialOwner` (`+0x36c`): `0` disables the brush via `InputDisable()` (`0x62f4b0`: `m_iHealth = 0`, `EF_NODRAW`, `FSOLID_NOT_SOLID`, `m_bFullyBuilt = 0`, `team = 0`); `1` calls `InputNFEnable()` (`0x62f6f0`) then sets `team = 0` (neutral buildable); `2` = NF; `3` = BE.
- Enabled unbuilt holograms clear `EF_NODRAW` and `FSOLID_NOT_SOLID` (`SOLID_BSP`, traceable by `MASK_SHOT`), set `m_nRenderMode = 4`, `m_bFullyBuilt = 0`, and destroy VPhysics collision; finished brushes set `m_nRenderMode = 0`, `m_bFullyBuilt = 1`, and restore VPhysics. World brush models (`*N`) leave `entityOrigin == (0, 0, 0)`, so real bounds come from `ICollideable::WorldSpaceSurroundingBounds()`.
- `CWeaponNFEngineerKit::PrimaryAttack()` (`0x3cf625..0x3d0448`) builds/heals `emp_eng_map_brush` when `health > 0 && health < maxHealth && kitClip > 0 && (team == 0 || InSameTeam)` and `CEngineerMapBrush::CanBeHealed()` (`0x62e510`) passes (blocks completion only when a vehicle obstructs a non-`m_bSolidOnSpawn` brush). `IsUseable()` (`0x62d3e0`) is enemy Scout sabotage only — non-engineers cannot `+use`-build map brushes.
- `CEmpEngRestrict::Spawn()` (`0x636a20`) calls `SetSolidFlags(old | FSOLID_TRIGGER)` (`0x0008`), `SetSolid(SOLID_VPHYSICS)` (`6`), `VPhysicsInitStatic()` (`0x6369b0`), and `m_pPhysicsObject->EnableCollisions(false)` without setting `FSOLID_NOT_SOLID`. Custom `CTraceFilter` subclasses must therefore reject `(GetSolidFlags() & (FSOLID_NOT_SOLID | FSOLID_TRIGGER)) != 0` so `MASK_PLAYERSOLID` ground/hull traces do not `startsolid` inside deployable-restriction volumes (such as around `emp_mvalley` `dam_ramp_*_buildable`).
