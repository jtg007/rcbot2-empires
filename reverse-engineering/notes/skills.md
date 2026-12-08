# Player skills (perks): when a choice becomes active

Static analysis of `server_srv.so` (32 bit, symbols), 2026-11-15. Not yet confirmed by a run.

## Fields (CEmpPlayer)

- `+0x12c0` rank points. Slot gates (`DesiresSkill` 0x65a590, `UpdateSkills` 0x65b220,
  `ImplementSkills` 0x664320): slot 1 at points >= 0 (`jns`/`not;shr 31`), slot 2 > 9,
  slot 3 > 29, slot 4 > 59. Slot 1 is therefore free at 0 points, as in the game UI.
- `+0x1200..+0x120c` wanted skill per slot. `changeskill <slot> <code>`
  (`Command_changeskill` 0x64aa30 -> `ChangeSkill` 0x65a530) only stores here. No alive check.
- `+0x11f0..+0x11fc` active skill per slot (networked; `UpdateSkills` copies wanted -> active
  with a change accessor).
- Effect bytes, server only (not SendProps; the name strings are used only by
  `emp_debug_skills` 0x64aeb0). `AddSkill` 0x662b90 sets them: SKILL_HEALINGUPGRADE `+0x121c`,
  SKILL_REPAIRUPGRADE `+0x121d`, SKILL_TURRETUPGRADE `+0x121e`, SKILL_REVIVE `+0x121f`.
  Consequence: reading `m_bSkillIncreasedRepair` as a SendProp always fails (reads false).

## Order of calls

- `CEmpPlayer::Spawn` 0x66a8d0: when `+0x131c == 0`, branch 0x66a990 -> block 0x66b460
  (copy wanted loadout, `UpdateSkills` at 0x66b58a), jump back to 0x66a9a9, later
  `ReEquip(true)` at 0x66af8b -> `ImplementSkills` (clears all effect bytes, then `AddSkill`
  for each unlocked active slot). So a wish stored before a spawn is effective in that life.
- `ChangeEquipment` 0x665370 (console `changeequipment`): calls `ValidateLoadout(true)` (0x65a5f0),
  which validates both the 4 wanted weapons (`+0x11e0..+0x11ec`) and the 4 wanted skills
  (`+0x1200..+0x120c`) against the desired class (`+0x11dc`). If any non-zero wanted skill does not
  belong to the desired class's skill list or general skills, `ValidateLoadout(true)` returns false
  and reverts `m_iDesiredClass` (`+0x11dc`) back to `m_iClass` (`+0x11c0`). Clear skills with
  `changeskill 1..4 0` before switching classes mid-match. If valid and `IsInBarracks` (0x65f9f0)
  or `IsBot` (vtable +0x71c), `ChangeEquipment` commits `m_iClass`, runs `UpdateSkills` and tail-jumps
  to `ReEquip(false)`.
- No other caller of `UpdateSkills`/`ReEquip`. A `changeskill` sent while alive therefore takes
  effect only at the next spawn.

## Effect on the engineer kit

`CWeaponNFEngineerKit::PrimaryAttack` 0x3cf110 (shared by the BE kit): at 0x3cf5cd, if
`+0x121d` is set, the amount from kit field `+0x8f4` is multiplied by kit field `+0x8fc`
(0x3cfc90). `+0x121c` multiplies the `+0x8f0` amount by `+0x8f8`. Only the effect byte is read,
not the active slot. Not yet determined: whether `+0x8f4` applies to construction or only to repair.

## Scout binoculars (23.11.2026)

- `CWeaponNFBinoculars::PrimaryAttack` (0x3ca180): trace from the eye along eye angles + punch,
  12000 units; on a hit enemy player (not same team) it calls `CEmpPlayer::SetSpotted` (0x660300),
  prints to the scout and gives rank points (`IncrementRank`).
- Spot state lives in a component at player+0x1170; `CEmpPlayer::IsSpotted` = component state == 3.
  Players have **no** `m_bSpotted`; the networked mirror is `m_VisibilityState` (0 -> 3 when spotted,
  measured run `20261123-164922`, scout 1900 units from the target).
- A single-frame IN_ATTACK right after drawing the binoculars does nothing (weapon still locked
  after deploy); repeated taps every 0.3 s spot within ~1 s.

## Human target & vehicle spotting (`emp_menu_command 19`, 2026-12-08)

- `CEmpPlayer::ClientCommand` (`0x66d200`) handles `"emp_menu_command"` (2.0 s per-player cooldown at `+0x1534`) with a 50-entry jump table (`0x9d8db0`):
  - `ArgC == 4`: `emp_menu_command <id> <location> <ent_index>` resolves `UTIL_EntityByIndex(ent_index)`.
  - `ArgC == 3` or `arg(3) == 0`: traces from eye along `EyeAngles + GetPunchAngle` up to `10000.0f` HU using mask `0x4600400b` (`MASK_SHOT | CONTENTS_GRATE`), stores `tr.endpos` for positional squad orders, and sets `ent_index = -1`.
  - **`menuId == 19` (Spot Target, `0x672205`)**: rejects same-team targets; for `CEmpTank` (`IsVehicle()`, classnames `emp_vehicle`, `prop_vehicle_jeep`, `emp_nf_commander`, `emp_imp_commander`), calls `CEmpTank::SpottedByPlayer(pCaller, false)` (`0x696de0`) -> `CEmpDetectableComponent::SetSpotted(6.0f, pCaller)` (`0x6aeb10`), mirroring into networked `DT_EmpTank::m_VisibilityState = 3` (there is no `m_bSpotted` SendProp on `CEmpTank`). Scout binoculars pass `isBinoculars = true` (60.0 s).
  - **Carcass quirk (`0x66d343`)**: `menuId == 19` still enters the vehicle branch when `!pTarget->IsAlive()`, so plugins must verify `DT_EmpTank::m_flTotalHealth > 0.0f` (`EmpiresVehicleAlive`).
  - `menuId == 16` / `18` dispatch enemy Squad Attack Target orders (`GiveSquadOrder` type `3`, `!InSameTeam`).
