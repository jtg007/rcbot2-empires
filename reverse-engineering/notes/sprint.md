# Infantry Sprint & Move Speed (`CGameMovement::Sprint`)

Source: `empires/bin/server_srv.so` (32-bit, with symbols), static analysis 2026-12-04.

## Key symbols and constants

| Symbol / Address | Value / Meaning |
|---|---|
| `sv_maxspeed` (`0x979309`) | Default `"368"` (not 320). `CBasePlayer::GetPlayerMaxSpeed()` (`0x333820`) returns `sv_maxspeed` when `m_flMaxspeed` (`+0xdec`) is 0. |
| `CGameMovement::Sprint()` (`0x3f1940`) | Called from `CGameMovement::PlayerMove()` via vtable `+0xe8` (`0x3fa330`). |
| `CEmpPlayerShared::ApplyStamina()` (`0x3a5790`) | Drains stamina while `+0x1acc != 0` (`18.0/s` Scout, `19.0/s` other classes); regenerates when `+0x1acc == 0` (`7.0/s` Scout, `6.0/s` other). |
| `CEmpPlayer+0x1148` | `float m_flStamina` (0..100). |
| `CEmpPlayer+0x1acc` | `bool m_bIsSprinting` (networked). |

## Exact activation conditions (`CGameMovement::Sprint` `0x3f1940`)

1. `IsAlive()` (`vtable+0x108`), `!(0xae0 & 0x8)` (not prone/locked).
2. `mv->m_nButtons & IN_SPEED` (`0x20000`, tested as byte `+0x26 & 0x02` at `0x3f19a4`).
3. `mv->m_flForwardMove != 0.0f` (`+0x2c`, `0x3f19ad`). `IN_FORWARD` is **not** required by `Sprint()`.
4. `GetAbsVelocity().Length() > 10.0f` (`0x94ea94`, `0x3f19f5`).
5. `m_nWaterLevel <= 2` (`+0x20f`, `0x3f1a05`).
6. `(m_fFlags & 0x8001) != 0` (`+0x11c`, `FL_ONGROUND`, `0x3f1d18`).
7. `m_flStamina > 0.01f` (`0x95097c`, `0x3f1d28`).
8. To **start** sprinting (`+0x1acc = 1`): `m_flStamina >= 7.5f` (`0x9773e0`, `0x3f1d35`). Below `7.5f`, an already active sprint continues down to `0.01f`; a fresh `IN_SPEED` press below `7.5f` emits `HL2Player.SprintEmpty` (`0x976fa0`).

## Speed scaling (root cause of ~187 HU/s bot speed)

`CGameMovement::CheckParameters()` (`0x3f3f60`) clamps `(forwardmove, sidemove, upmove)` magnitude to `mv->m_flMaxSpeed` (`368.0f`). Immediately after, `CGameMovement::Sprint()` scales `mv->m_flForwardMove` by `targetSpeed / mv->m_flMaxSpeed`:

- **Walking (`+0x1acc == 0`, `0x3f1cf0`)**: `215.0f / 368.0f` (`140.0f / 368.0f` when `CEmpWeaponBase::InIronSights()` at `0x3b7ae0` is true).
- **Sprinting (`+0x1acc == 1`, `0x3f1a40`)**: `320.0f / 368.0f` (sidemove `272.0f / 368.0f` when `forwardmove > 0`; multiplied by `1.15f` with `SKILL_SPEEDUPGRADE` → `368.0 HU/s`).

Human clients send `forwardmove = cl_forwardspeed` (`400.0f`), which `CheckParameters` clamps to `368.0f`, yielding **215 HU/s** walking and **320 HU/s** sprinting. Generic RCBot2 sent `m_fIdealMoveSpeed = 320.0f` (`< 368`), so Empires scaled it down to `320 * 215 / 368 = 186.96 HU/s` walking and `320 * 320 / 368 = 278.26 HU/s` sprinting. Setting `m_fIdealMoveSpeed = 368.0f` for Empires bots restores native human walk (215 HU/s) and sprint (320 HU/s) speeds.
