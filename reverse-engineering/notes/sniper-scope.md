# Scout Sniper Scope Cycling (`server_srv.so`)

Verified in `CWeaponIMPRifle3::ItemPostFrame()` (`0x3c31a0`) and
`CWeaponNFScoutRifle::ItemPostFrame()` (`0x3dd480`):

- Both bolt-action scout rifles call `CEmpWeaponBase::ToggleIronSights()` (`0x3bafe0`)
  after a shot to drop out of iron sights/scope during the bolt cycle.
- Both immediately set `m_flNextPrimaryAttack` (`+0x480`) to `curtime + SequenceDuration()`
  and copy it to `m_flNextSecondaryAttack` (`+0x484`).
- `CEmpWeaponBase::ItemPostFrame()` (`0x3bc7a0`) checks player sprint state (`+0x11d & 0x02`) combined
  with movement buttons (`m_nButtons & 0x618` = `IN_FORWARD|IN_BACK|IN_MOVELEFT|IN_MOVERIGHT`):
  - If already in iron sights, it immediately drops iron sights (`0x3bc980`).
  - If not in iron sights, it pushes both `m_flNextSecondaryAttack` and `m_flNextPrimaryAttack`
    forward (`curtime + 0.1`), rejecting `IN_ATTACK2` while sprinting and moving.
- `CEmpWeaponBase::ItemPostFrame()` then delegates to `CBaseCombatWeapon::ItemPostFrame()`,
  which ignores `IN_ATTACK2` (`SecondaryAttack()`) while `gpGlobals->curtime < m_flNextSecondaryAttack`
  or `m_bInReload` is set; `CBaseCombatCharacter::ItemPostFrame()` skips the weapon frame entirely
  while `gpGlobals->curtime < m_flNextAttack` (e.g. weapon deploy).

Bot implication: ensure the scoped rifle is the active weapon first, cancel sprint before scoping,
wait while `m_bInReload` / `m_flNextAttack` / `m_flNextPrimaryAttack` / `m_flNextSecondaryAttack`
are busy without burning `toggle_fails`, never fire unscoped while a scope toggle is in flight,
and do not let `tickEmpiresZoomSafety()` unscope a walking sniper actively engaging a distant enemy.
