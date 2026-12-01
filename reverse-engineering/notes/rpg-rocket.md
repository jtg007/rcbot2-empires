# Infantry RPG rocket (CWeaponRPG / CEmpBaseMissile)

Binary: `empires/bin/server_srv.so` (32 bit). Static analysis only, not measured in game.

## Launch (CWeaponRPG::PrimaryAttack 0x3da870)

- Refuses to fire while its own rocket is alive (weapon field 0x5b8 = missile handle, checked at 0x3da8c2, set at 0x3dabc6).
- Origin = `Weapon_ShootPosition()` + forward*12 + right*6; angles = `EyeAngles()` (player vtable 0x440 / 0x224).
- `CEmpBaseMissile::Create` (0x6159c0) args from PrimaryAttack: guidance mode **3**, inherit-velocity vector **(0,0,0)**,
  spread 0, seek range 5000, target entity = the RPG weapon itself (stored in missile 0x4d0), speed = script
  "Velocity" (wpn data 0x8c8 -> missile 0x490), turn = "Turning Speed" (0x8cc -> 0x4e8), lifetime = "Max Travel Time"
  (0x8d8, missile 0x4dc = curtime + 60).
- Shooter velocity is **not** inherited. Create sets a provisional velocity fwd*2500 + (0,0,64) (0x615c80), but
  Spawn schedules IgniteThink (0x614ed0) at nextthink = curtime (no delay), which overwrites it with fwd*speed.

## Guidance (CEmpBaseMissile::SeekThink 0x616930, runs every tick)

Mode at missile 0x4cc: 0 = DumbThink (straight), 1 = seek entity, 2 = tank-guided (CEmpTank::GetWeaponVectors),
3 = infantry player-guided (0x617108):

- owner = weapon(0x478)->GetOwner(), cast to player. Missing weapon/owner -> return without SetNextThink
  (rocket keeps last velocity, flies straight). Missile farther than 15000 u from the weapon -> mode 0.
- aim point = `EyePosition() + AngleVectors(EyeAngles()) * (|owner.origin - missile.origin| + |v|*0.05)`
  (0x617257..0x6173f3): a point on the shooter's current view ray ~100 u beyond the rocket's own range.
  No trace: it is a beam rider on the eye ray, it does not use the crosshair hit point or any target entity.
- Steering (0x6169e4): `k = TurningSpeed * gpGlobals->frametime`; `dir = normalize(v̂ + (t̂ - v̂)*k)`;
  `vel = dir * speed` (constant 2000), angles = VectorAngles(dir).
  With 1.5 at 66 tick: k = 0.0225 per tick; heading error decays ~e^(-1.5 t) (time constant 0.67 s);
  max turn rate ~1.5 rad/s (~86 deg/s), min turn radius ~1300 u at 2000 u/s.
- `CWeaponRPG::Holster` (0x3da4c0) sets missile 0x4cc = 0 (rocket goes dumb) and clears 0x5b8.
- Explodes when curtime > 0x4dc (60 s).

## Consequence for bots

Aim directly at the target and keep the view on it until impact (line-of-sight guidance). Leading the target by
velocity*distance/2000 makes the rocket fly to the lead point on the view ray, i.e. miss ahead of the target, as
long as the bot keeps holding that lead. Do not switch weapons or look away during flight; the bot cannot fire a
second RPG rocket until the first one is gone. Steering lag against fast crossing targets is small but untested.

## Player observation (user, 29.11.)

In game the guided RPG only steers while the shooter keeps **primary fire held** until impact; releasing the
button lets the rocket fly on unguided. The static reading of SeekThink above does not show a button check, so the
check is elsewhere (weapon think or the missile owner test) and is not located yet. Bot consequence: after the shot
hold IN_ATTACK, keep the RPG selected and the view on the target until impact (about distance / 2000 s).
Measured before any fix: 16 of 30 bot RPG shots hit (runs 28.-29.11., `rpg-shot ... hit=`), 800-1500 u only 2 of 7.
