# Scout Sniper Scope Cycling (`server_srv.so`)

Verified in `CWeaponIMPRifle3::ItemPostFrame()` (`0x3c31a0`) and
`CWeaponNFScoutRifle::ItemPostFrame()` (`0x3dd480`):

- Both bolt-action scout rifles call `CEmpWeaponBase::ToggleIronSights()` (`0x3bafe0`)
  after a shot to drop out of iron sights/scope during the bolt cycle.
- Both immediately set `m_flNextPrimaryAttack` (`+0x480`) to `curtime + SequenceDuration()`
  and copy it to `m_flNextSecondaryAttack` (`+0x484`).
- `CEmpWeaponBase::ItemPostFrame()` (`0x3bc7a0`) delegates to `CBaseCombatWeapon::ItemPostFrame()`,
  which ignores `IN_ATTACK2` (`SecondaryAttack()`) while `gpGlobals->curtime < m_flNextSecondaryAttack`.

Bot implication: wait until `gpGlobals->curtime >= m_flNextSecondaryAttack` (and `m_flNextPrimaryAttack`)
before tapping `IN_ATTACK2` to re-scope after a shot, and clear any toggle-fail tracking once a shot
is fired or the desired scope state is reached.
