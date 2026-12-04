# Buildings, Resources, and Research

This note groups shared native anchors.

## Static anchors

| Symbol or string | Evidence |
|---|---|
| CEmpBuilding | CONFIRMED RTTI/typeinfo and vtable symbols |
| CEmpParams::AddBuilding(CEmpBuilding*, int), 0x00641750 | CONFIRMED exact symbol identity |
| CEmpParams::RemoveWalls(int, int), 0x00641910 | CONFIRMED exact symbol identity |
| CEmpParams::SetWallLimit(int, int), 0x006455d0 | CONFIRMED exact symbol identity |
| CRefinery DataMap/ServerClass initialization | CONFIRMED generated symbol names |
| emp_building_refinery | CONFIRMED embedded string |
| resource/maps/%s.txt | CONFIRMED embedded string |
| emp_sv_research_item, emp_sv_unresearch_item, emp_sv_research_complete | CONFIRMED embedded command strings |
| CEmpResearch | CONFIRMED class/type symbol evidence |

## Separate the layers

- **Building class/API presence:** Symbols establish named types and methods in the binary.
- **Refinery/resource data:** Class and resource strings identify useful search areas, not autonomous economy logic.
- **Placement rules:** Placement-rule names are static search anchors. They do not establish the complete validation algorithm or legal runtime placement.
- **Autonomous bot economy/placement policy:** The binary’s native features do not show that RCBot2 chooses or places refineries.
- **Commander research policy:** Native research commands and CEmpResearch symbols do not establish autonomous commander research by a bot.

Binary strings and symbols do not establish that RCBot2 has refinery placement or autonomous research behavior. Continue with a narrow call path only when a bot task needs that mechanism.

## Commander building via `emp_build` (confirmed 2026-11-10)

`Command_emp_build` 0x651890 (only if player vfunc 0x72c = commander), argument forms by `argc`:

| Form | Meaning |
|---|---|
| `emp_build <type> x y z yaw` (argc 6–7) | Building at a position. **Type 0 (refinery) does nothing here**: jump table 0x9d59a0, entry 0 = 0x65201d. |
| `emp_build 0 <resIndex> <yaw>` (argc 3–5) | Refinery. argv[1] is ignored (type fixed to 0), argv[2] = `m_iResIndex` (CResourcePoint +0x4b0, netprop; running number from `CEmpParams`+0xbc0 in `Spawn`), argv[3] = yaw. Looks up the `emp_resource_point` with this index and `IsEnabled` (+0x4a8) and places the refinery at its origin. |
| argc ≥ 8 | type argv[1], second vector argv[2..4], position argv[5..7]. |

Checks (in order): research (`ResearchIsItemUnlocked`, message "not researched"), building limit (`#emp_building_limit_reached`), then the entity is created and possibly rejected. Rejection = `CBaseEntity::Remove` → `UTIL_Remove`: only `EFL_KILLME` (m_iEFlags +0x118, bit 1), the edict stays **occupied until the end of the frame**. A before/after comparison in the same frame therefore reports rejected buildings as "created"; check with `EmpiresEntityMarkedForDeletion` (bot_commands.cpp) or one frame later.
- Normal buildings: `CanBuildAt` (only type ≠ 0), cost > team resources (CEmpTeam+0x3b4 → +0x30 float) → Remove 0x652b82, `GetAllObstructions` ≠ 0 → Remove 0x652015.
- Refinery: cost > resources, `CanBuildAt(point origin)`, hull trace 50 down at the point: only a `worldspawn` hit is allowed; `emp_eng_crate`/`prop_physics_multiplayer` are removed; any other entity (including a player inside the hull) → Remove 0x652d12. No `DistanceToCV` check in the refinery path except through `CanBuildAt`.
- `CEmpGameRules::CanBuildAt(pos, team)` 0x397af0: true only if a **living non-commander teammate** is within 4000 (dist² < 16e6) **or the own CV** is within 4000; with CV distance > 1000 additionally false if a living enemy is < 1000 away or an enemy building is within a 1000 radius. The commander in the CV does not count as a teammate.
- `CRefinery::CalculateResourceOutput` (0x6768f0) resolves the associated resource point and reads its float at +0x4ac (0x6769c0). This is the map's `ResourcesSecond` factor before global and building modifiers.
- `GetAllObstructions` 0x387ed0 flags: 0x8 = > 4000 from the CV without a teammate in range, 0x40 = refinery without a resource point, 0x4/0x2 = resource point disabled/hull.
- Costs (scripts_000.vpk buildings): Refinery 100, Armory 100, Repair 150, Barracks 300, Radar 400, VehicleFactory 500 (research "Vehicle Factory"), Turrets 75, Wall 15.

Measurements (emp_streetsoffire, NF CV at (-7548 -14179 -192), probe `empires_commander_build`, runs 2026-11-10):
- Refinery via the coordinate form at RP 0 (-34 -12542): no effect; RP 0 is also occupied by the map refinery 153 (`enabled=0`).
- `emp_build 0 6 0` (RP 6 at (-8369 -3974), 10239 from the CV), teammate far away: `rejected=1`. Teammate 200 next to the point (inside the hull): rejected. Teammate 1000 next to the point: refinery 520 stays, RP 6 `enabled=0`.
- Factory (type 5) at the CV origin: `rejected=1`. Index 520 was only reused afterwards; the factory never existed.
- Team resources: `CEmpTeam` (ServerClass name, entities 33–36 = team 0–3) +0x3b4 → resource object, +0x30 float (confirmed via `emp_give_resources` 0x647610: NF +2000 shows up there). Team number `CTeam` +0x3a8 (`CTeam::GetTeamNumber` 0x8775d0), not +0x208. Start on emp_streetsoffire: NF 5031.
- The factory rejection is **hull, not cost**: still rejected at 5031 and 7033 resources. Direct call to `GetAllObstructions` (probe `obstruct <type> x y z`): type 5 at the CV `0x22`, at the barracks site (-7588 -13662, 524 from the CV) `0x2`, barracks there `0x0`; type 5 at (-7548 -13179, 1003 from the CV) `0x0`. Built there: factory 523 stays, resources 5031 → 4533 (cost 500). Flag 0x2 = building hull hits something, 0x20 comes from the collision checks (`GetCollisionObstructions`/`GetGeneralCollisions`).
- `empires_commander_place_barracks` at (-7588 -13662): barracks stays.

## Changing team resources (expert 2026-11-15, static)

- `CEmpParams::InputModifyNFResources` 0x647530 and `emp_give_resources` 0x647610 both do: ledger = `CEmpTeam+0x3b4`,
  `ledger+0x30 += x` (float), then `AddToTail` on the ledger's history vector `+0x44`. The ledger is not an entity, so
  no network change flags are needed. A plugin can subtract cost by writing `+0x30` directly (history entry skipped). The
  history is summed into ledger `+0x3c` each period by `CResourceManager::CalculateAdjustments` 0x6785f0 and
  networked as `CEmpTeam+0x3c0` (`CEmpTeam::Think` 0x680cf9); skipping it only hides the change from that
  "adjustments" value, the pool `+0x30` is correct. `CUtlVector<float>::InsertBefore` 0x39fad0 would add it. `emp_give_resources` needs a server admin (`UTIL_IsCommandIssuedByServerAdmin`),
  i.e. works from the server console.

## Factory placement flags decoded (2026-11-20, static + probe `empires_commander_build obstruct` / `obstruct_grid`)

- `GetAllObstructions` 0x387ed0 (non-refinery): `GetBuildingHullTrace` 0x387b30 = axis-aligned `TraceRay` box, mask `0x4600402b`
  (solid|window|grate|water|moveable|monster|debris|detail), start == end. Box x/y = offset ± `CollisionRadius`, z = offset .. offset+`CollisionHeight`.
  `GetCollisionObstructions` 0x386ed0 sets **0x2** when that trace hits or starts solid and the entity is not `emp_eng_crate` /
  `prop_physics_multiplayer` (strcasecmp on the entity name); worldspawn counts. It also runs `ForUnevenCylinderTraces` (ring of traces, offset -50) which can add **0x20**.
  `GetGeneralCollisions` 0x3872a0 adds 0x2 for a non-world hit that is solid/blocking. `CheckForEnemiesTooClose` 0x387730 returns **0x10**
  (enemy player or enemy building within 1000, only evaluated when CV distance > 1000); 0x8 = > 4000 from CV without a teammate.
- Measured on emp_palmbay, NF CV (9216 10464 -2254), type 5: of 53 automatic candidates all 53 hit `worldspawn` (not CV, not props);
  ground grid (step 150, radius 3900, 1944 points): 0 points with flags 0, only 1 without bit 0x2 (but 0x20). Whole map (step 400, 1920 points):
  only 27 points free of everything except 0x8, all 7000+ from the NF CV (mid map (3200..4800, 5000/-1100, -2950), east (10000..11600, 60..3700, -2063)).
  Conclusion: the NF base on Palmbay is too cramped for the 1200 x 1200 box; neither the bot search nor a human can build the factory near the CV.
  BE has one valid spot (-7444 -9281). It is lost once a radar is built at (-6694 -9388) (box overlap), so the bot reserves it first
  (100-unit ground grid, radius 3600, `FindNearFactorySite`); confirmed by a human multiplayer match building the BE factory in the base.

## `m_bFullyBuilt` lifecycle (expert 2026-11-22, static)

- Set to true only in `CEmpBuilding::SetHealth` once health reaches max (0x61b2d5).
- Set to false only by the constructors (0x61f238 / 0x61f908) and by `emp_eng_upgrade` (0x650c73, turrets only).
- So a damaged finished building stays "fully built"; use the flag, not `hp >= maxHp`, to tell finished from under construction.
  Unverified: map-placed buildings that reach full health without `SetHealth` might keep the flag false, so the bot also treats full HP as built.
- `BuildAmmoCrate` passes the owner's team to a virtual (vtable +0x178, likely `ChangeTeam`) at 0x3ce86c-0x3ce878; crate team reads match the placer at runtime (`lawliet ammo-crate placed team=2`, run 20261122-195944).

## Turret pose and height (2026-11-26)

- `Command_emp_build` (0x651890) sets the given position with `SetAbsOrigin`, no ground trace or height correction. Bot commander sends the ground z (rainbowroad: 256.03); the created turret origin reads 242 (other buildings 246), world_mins z 241.8.
- `CTurret::Spawn` (0x6887c0) starts the sequence `"deploy"`; `CTurret::SetHealth` (0x688df0) switches to `"idle"` and the think once health reaches max. An unfinished turret (commander-placed at 25/100) is folded and looks sunk into the ground; finished it stands on its base (human test 26.11., confirmed by the user in game).
- Map-placed turrets (as_escort, 10 inside the navmesh, BSP `level` 1 or 3) have their origin 0-5 above the nav ground; commander-built ones end up 14 below the requested ground z. A finished commander-built NF MG turret still stands visibly on its base (user screenshot 26.11.), so the offset is the game's and needs no bot fix.
- Confirmed 26.11. (rainbowroad, ground 256): the user's own commander-placed MG and ML turrets have world_mins z 255.8 (origin on the ground), the bot commander's (request z = ground) 241.8. So bot turrets sat 14 lower than a human can place them. The user also saw all other bot buildings too deep: they land 10 below the requested ground (origin 246; radar, armory, factory, repair pad, barracks). Fix: `rcbot_empires_commander_build_lift` (1) adds 14 for turrets and 10 for the others to the requested z; refineries (`emp_build 0 <resIndex>`) are placed on the resource point by the game.

## Building with +use (E-repair) by non-engineers (2026-11-28, static)

- `CEmpBuilding::Use` 0x61df70: activator must be a player (dynamic_cast), building flag `+0x498` must be 0, `InSameTeam`,
  and player class `+0x11c0` != 3 (engineers take another branch at 0x61e438). So every non-engineer class can build/repair by use.
- Rate: next use only when `curtime >= player+0x1d9c + 60 / emp_sv_player_erepair_speed` (ConVar 0xc317e0, default and min/max 150,
  help text "e-repair speed in health units per minute, not modifiable") -> one use per 0.4 s. `player+0x1d9c` = last use time.
- Each use needs `player+0x1148 >= 2.0` and lowers it by 2 (clamped 0..100); likely stamina (unverified).
- Then `CEmpBuilding::Repair(float)` 0x61deb0 adds the amount to health (clamped to max, no-op when full or flag `+0x498` set).
  The amount passed is not settled from the listing (100.0 constant at 0x94fbc8 is also the clamp); the cvar text suggests
  2.5 HP/s per player. Measure it in game (`use-build tick` hp in the bot log).
- Bots: `bot_empires_use_build.cpp` (`rcbot_empires_use_build`) holds IN_USE with a new press edge every 0.45 s.

## Scout sabotage via +use (2026-11-29, static)

- `CEmpBuilding::Use` (`0x61e438`, `!InSameTeam` branch): requires activator class `+0x11c0 == 0` (Scout) and calls vfunc `+0x3c4` (`CEmpBuilding::CanBeSabotaged`).
- `CEmpBuilding::CanBeSabotaged` (`0x613360`): returns `false` if `m_bFullyBuilt` (`+0x492`, set in `CEmpBuilding::SetHealth` at `0x61b2d5`) is 0; otherwise returns `!m_bSabotaged` (`+0x5c0`). Unbuilt enemy buildings ignore sabotage completely.

## Walls by the commander (static, 2026-12-04)

- Building type names (`GetBuildingType` 0x38d310): 0 Refinery, 1 Barracks, 2 Radar, 3 Armory, 4 Repair, 5 VehicleFactory,
  **7 Wall**, 8 MGTurret, 9 MLTurret, 10 EngyCamera, 11 EngyRadar. Type 6 is unused.
- `emp_build 7 x1 y1 z1 x2 y2 z2` (argc 8): 0x651df8 tests type 7 before the jump table and goes to 0x652a51: `CanBuildAt`
  on both end points, then `CompleteWalls(p0, p1, player)` (0x652a9c). The coordinate form with one point has no wall branch.
- The commander path in `CompleteWalls` also calls `CanBuildAt` per piece and uses the team wall limit, not the engineer allotment.

## Recycling (2026-12-04)

- `emp_building_recycle <entindex>` (0x64ac50): commander only (vtable +0x72c), same team; `RecycleStart(player, true)`. **Sent again
  while `m_bRecycling` (+0x498) is set it cancels.** Also takes `emp_eng_walls` placed by the commander (owner 0, measured 20261204-203630).
- `emp_eng_recycle` (0x64d150): own turret, camera, radar or wall piece in view, trace 115 from the eye (0x9d5a48), owner only (+0x494
  `m_iOwner`); a wall piece not before its time at +0x638.
- `emp_eng_recycle_1..4` -> `RecycleTurret(0..3)` 0x6594a0: index into the player's turret list (CUtlVector of EHANDLE, data +0x1234,
  count +0x1240), any distance. The slot is free in the same frame (measured `m_iEngineerTurretsBuilt` 1 -> 0, 20261204 `AV_TURRET=1`).
- `emp_eng_recycle_walls` -> `RemoveAllWalls` 0x6613f0: every wall of the player (list +0x125c, count +0x1268), any distance.
