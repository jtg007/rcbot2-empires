# Commander seat

Order types are in [commander-order-types.md](commander-order-types.md).

## Commander seat: enter and leave (server_srv.so, measured 2026-11-11)

- Seat roles of the CV (`CEmpTank`, flag `+0xfe0` = command vehicle): role 0 = driver, role 1 = commander seat.
- `CEmpTank::EnterVehicle` 0x695020: a non-commander entering any seat gets `CEmpPlayer::ChangeCommanderState(true, role==1)` 0x6620f0 (so the CV driver is already commander). A commander entering role != 1 gets `CommanderInterface(false)`.
- `CEmpTank::Think` 0x6a34e0 (0x6a38c8): a passenger in role 1 is thrown out via `HandlePassengerExit` and gets `ChangeCommanderState(true, true)`. In the commander view the player is **outside** the CV, so `m_hVehicle` reads 4095.
- `Command_emp_comm_exit` 0x64bc20: needs `IsCommander` (vfunc 0x72c, byte `player+0x1438` = `m_bCommander`) and `player+0x144c` (CV handle). Moves the player to the CV origin and, if `GetPassengerRole` (vfunc 0x3cc) != 0, calls `GetInVehicle(sv, 0)` (vfunc 0x658): back into the **driver seat**, still commander. It does not resign.
- `CEmpTank::ExitVehicle` 0x6956e0 (0x695a10): leaving a command vehicle from role != 1 calls `ChangeCommanderState(false,false)` -> `CEmpTeam::SetCommander(NULL)`, `m_bCommander=0`, `+0x144c=-1`.
- Use key in a vehicle: `CBaseServerVehicle::ItemPostFrame` 0x8baef0 (`m_afButtonPressed & IN_USE`), `CEmpTank::CanExitVehicle` 0x6a4900 (curtime >= `tank+0x8fc` = entry time + 1.0 s, speed `+0x810` <= cvar).
- `emp_change_seat` 0x64c340 requires `IsInAVehicle` (vfunc 0x4cc): no effect in the commander view.

Leave sequence for a bot: `emp_comm_exit`, wait until `m_hVehicle == CV` (>= 1 s), then tap IN_USE.
Measured (emp_streetsoffire): tick 1 comm_exit (vehicle=4095), tick 2 use (vehicle=74), then `LEFT_SEAT` (`IsCommander` = 0).

Who is commander: player netprop `m_bCommander` (`+0x1438`), view `m_bInCommanderInterface` (probably `+0x1449`), team pointer `CEmpTeam+0x474`. `m_hVehicle` does not show a commander in the commander view.

## Exit point (2026-11-14)

`CEmpTank::GetExitPoint` 0x69c620 uses the attachments `exit_pos_%i_%i` (string 0x9ded55) and sweeps
a player hull there with `TraceRay`, ignoring the CV and its 8 passengers (loop 0x69c780). A point is
rejected only for fraction < 1.0 or start/allsolid (0x69c9e7–0x69ca08). Building footprints are not
checked: a free spot in a niche of a building counts as valid. Run 20261114-093847: the commander
drove the CV onto the BE barracks (drive goal inside its footprint), got out into a niche and could
not leave for ~10 minutes. The bot now keeps the CV drive goal 150 away from buildings.

## Commander camera origin, kick vote & factory restrict (2026-12-05)

- **Commander RTS camera origin (`CPlayerMove::FinishMove` `0x7f2c90`, `CPlayerInfo::RunPlayerMove` `0x7d7ea0`):**
  - `CEmpPlayer::m_bInCommanderInterface` is confirmed at `+0x1449` (`DT_SDKPlayer` `0x658d5a`).
  - `CEmpPlayer::CommanderInterface(true)` (`0x661d10`) sets `MOVETYPE_ISOMETRIC` (`1`), `FSOLID_NOT_SOLID`, `EF_NODRAW`, and `m_bInCommanderInterface = 1`.
  - Empires extends `CUserCmd` with `comm_origin` at `+0x4c..+0x54` and `comm_velocity` at `+0x64..+0x6c` (`WriteUsercmd` `0x460ca4`, `ReadUsercmd` `0x4619e3`). Human clients send their RTS camera coordinates here.
  - Inside `CPlayerMove::FinishMove` (`0x7f2d0d`), when `m_bInCommanderInterface != 0`, it calls `SetAbsOrigin(ucmd + 0x4c)` and `SetAbsVelocity(ucmd + 0x64)` (`0x7f2dc0`).
  - `CPlayerInfo::RunPlayerMove(CBotCmd*)` (`0x7d7ed0`) constructs a stack `CUserCmd` with `+0x4c..+0x6c` zeroed, so every bot tick resets the commander origin to `(0, 0, 0)` (or falls under gravity in `FullWalkMove` if `m_bInCommanderInterface` is `0`). Re-applying `IBotController::SetAbsOrigin` immediately after `RunPlayerMove` (`debugAfterRunPlayerMove`) keeps the commander entity smoothly positioned above the base/active build site.
- **Commander kick vote (`Command_emp_kick_commander` `0x64c530` -> `CEmpParams::KickCommander` `0x642ce0`):**
  - The commander kick vote is a game-DLL `ConCommand` named `emp_kick_commander` (not `emp_vote`, which calls `CEmpParams::VoteKickPlayer` at `0x64a830`). Because it is a game-DLL `ConCommand`, `IServerGameClients::ClientCommand` never receives it; plugins must hook `ConCommand::Dispatch` via `icvar->FindCommand("emp_kick_commander")` + `SetCommandClient`.
- **Vehicle factory restriction (`Command_emp_factory_restrict` `0x64e7a0`):**
  - Sets `emp_params::m_bTeamRestrictFactory[team - 2]` (`SendPropArray3`, 1-byte bool at `CEmpParams + 0x368`, index `0` = NF, `1` = BE). `emp_eng_restrict` (`m_iRestrict_NF`/`m_iRestrict_Imp`) is unrelated (map brush for engineer turret/wall limits).

## `Bad SetLocalAngles(..., -nan)` on CV transitions (2026-12-07)

- `CBaseEntity::SetAbsAngles(QAngle const&)` (`0x5b49d0`) converts world angles into parent-local angles via `AngleMatrix` -> `MatrixInvert(parent)` -> `ConcatTransforms` -> `MatrixAngles` -> `CBaseEntity::SetLocalAngles` (`0x5b55d0`, warning string `0x9b1864`).
- Two occurrences observed in Palmbay logs (`20261207-125129`):
  1. `Bad SetLocalAngles(nan,nan,0.000000)` inside `CEmpTank::EnterVehicle` (`0x695020` -> `0x695191`) calling `CEmpPlayer::CommanderInterface(true)` (`0x661d10` -> `0x661d41` `SetAbsAngles(0,0,0)`) while the entering player is still parented to the CV seat. This occurs inside `server_srv.so` itself.
  2. `Bad SetLocalAngles(1.249147,90.994858,-nan)` at `cv-drive start` (`Command_emp_comm_exit` `0x64bc20` -> `GetInVehicle(sv, 0)`): calling `IBotController::SetAbsAngles` in `updateCommanderCamera` / `debugAfterRunPlayerMove` while seated/parented to the tilted CV caused `MatrixInvert` + `MatrixAngles` to emit `-nan` roll. Because only `SetAbsOrigin` is needed to keep the commander RTS camera off `(0,0,0)`, skipping `SetAbsAngles` and re-verifying `m_bInCommanderInterface` in `debugAfterRunPlayerMove` eliminates the bot-induced `-nan` roll.

## Pre-round commander voting (2026-12-08)

- **Game-DLL `ConCommand`s (`_GLOBAL__sub_I__Z19Command_emp_ungriefRK8CCommand` `0x2cbaa6..0x2cbbd9`):**
  - `emp_commander_vote_add_in` (`Command_emp_commander_vote_add_in` `0x64dc20`): no args; sets `CEmpPlayer + 0x1439 = 1` (`WantsCommand()`). No `IsBot()` check.
  - `emp_commander_vote_drop_out` (`Command_emp_commander_vote_drop_out` `0x64df30`): no args; calls `CEmpParams::RemoveCommanderVotes(playerEntIndex)` (`0x643c40`) resetting all same-team votes pointing to `playerEntIndex - 1` back to `-1`, then clears `CEmpPlayer + 0x1439 = 0`.
  - `emp_commander_vote <ent_index>` (`Command_emp_commander_vote` `0x64c580`): requires `argc == 2`; parses 1-based player entity index (`1..maxClients`), calls `CEmpParams::CastCommanderVote(voterIdx, targetIdx)` (`0x643ac0`), overwriting `m_iCommanderVotes[team-2][voterIdx-1] = targetIdx - 1` and firing game event `"commander_vote"` (`team`, 0-based `voter_id`, 0-based `player_id`). No `IsBot()` check.
- **Portable SendProps:**
  - `emp_info_params` (`DT_EmpParams`): `m_bCommanderExists` (`+0x370`, `SendPropBool`, set in `CEmpTank::BuildCommandVehicle`), `m_iGamePhase` (`+0xbc4`, `2` = `GAME_PHASE_VOTE`, `4` = `GAME_PHASE_GAME`), `m_flCommanderVoteEnd` (`+0x394`, `SendPropFloat`).
  - `emp_player_manager` (`DT_PlayerResource`): `m_bWantsCommand` (`+0x15c0`, `SendPropArray3` of 4-byte `int`, updated in `CPlayerResource::UpdatePlayerData()` `0x80178f..0x8017df` from `WantsCommand()` vtable `+0x758`).
- **Tally & Direct CV Spawn:**
  - At vote end (`SetGamePhase(4)` -> `CEmpParams::EndCommanderVote()` `0x644040`), the player with strictly most votes (`> 0`, lowest ent index breaks ties) gets `CEmpPlayer + 0x1448 = 1` and fires `"commander_elected_player"`. No `IsBot()` check.
  - On next `CEmpPlayer::Spawn()` (`0x66b024..0x66bbd5`, no `IsBot()` check), if `+0x1448 != 0` and CV seats 0 & 1 are empty, the player is teleported to the team CV and `cv->Use(player, player, USE_TOGGLE, 1.0f)` seats them straight into CV seat 1 (`m_bCommander = 1`, `m_bInCommanderInterface = 1`, `m_hVehicle = 4095`). Bots spawning directly into CV seat 1 are adopted into `m_commanderEntry.stage = 4` on spawn.
