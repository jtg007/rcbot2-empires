# Empires server internals

Notes on how the Empires server (`empires/bin/server_srv.so`, 32-bit Linux, with
symbols) handles the things the bots need: commands, entity fields, rules and
limits. They come from static analysis of the binary (symbols, disassembly,
`.rodata` constants), the game's script files, and measurements in test matches.

Addresses are ELF link-time values of the binary that was analysed; another
Empires version will have different addresses. No game files are included here.

**Assumption** marks a point that is not confirmed in the binary.

| Note | Contents |
|---|---|
| [Buildings](notes/buildings.md) | `emp_build`, placement rules, costs, team resources |
| [Commander seat](notes/commander.md) | Entering and leaving the command vehicle, who is commander, CV `SetLocalAngles` |
| [Commander orders](notes/commander-order-types.md) | Order types, fields, when an order ends, squad-order flag (`+0x152d`) |
| [Engineer](notes/engineer.md) | Engineer kit, repair, revive, deployables, wall height, turret upgrade |
| [Grenades](notes/grenades.md) | Grenade ammo fields (sticky, stun, hand grenades) and resupply |
| [Maps](notes/maps.md) | Map internals (`emp_palmbay` boat flags/ladders, `emp_dmz_b1`, `emp_coast`) |
| [Plugin callbacks](notes/plugin-callbacks.md) | Why chat/event work must be queued to `GameFrame` (SourceMod safety) |
| [Research](notes/research.md) | Starting/resuming research, team research fields, item indices |
| [RPG rocket](notes/rpg-rocket.md) | Infantry guided RPG (`CWeaponRPG` / `CEmpBaseMissile`) guidance rules |
| [Skills](notes/skills.md) | Player skills/perks fields and activation lifecycle |
| [Sniper scope](notes/sniper-scope.md) | Scout sniper bolt-cycle and scope timing (`m_flNextSecondaryAttack`) |
| [Spawn](notes/spawn.md) | Spawn selection, respawn timers, and mobile APC spawns |
| [Sprint](notes/sprint.md) | Infantry sprint mechanics and `sv_maxspeed` (`CGameMovement::Sprint`) |
| [Squads](notes/squads.md) | Squad membership, leadership, points, powers |
| [Vehicles](notes/vehicle-driving.md) | Driver input, aiming and firing, buying, repair, factory orientation |
