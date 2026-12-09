# Windows

Sources: [docs/WINDOWS.md](../docs/WINDOWS.md) (authoritative porting guide, updated 2026-12-07), [docs/FAQ.md](../docs/FAQ.md), [README.md](../README.md), [AGENTS.md](../AGENTS.md) (MSVC rules), `utils/RCBot2_meta/bot_empires_binary.{h,cpp}`.

Windows x86 builds are produced automatically in CI on every push and run on 32-bit Windows Empires dedicated servers (commander seat entry/handover and core SendProp/DataMap features work; full multi-match testing has been on Linux). All reverse engineering was done on the Linux `server_srv.so`.

## First test on Windows

1. Install Metamod:Source (`1.11`, `1.12`, or `2.0`); either unzip `rcbot2-empires-windows-x86.zip` (from Releases, `latest` tracks `main`) into the server's `empires\` folder, or run the Windows updater `update_rcbot2.ps1` attached to Releases (see [docs/UPDATING.md](../docs/UPDATING.md) — preserves configs, checks DLL locks, supports `-ServiceName` and `-Rollback`).
2. Every map needs `empires\maps\<map>.nav` (`sv_cheats 1; p_nav_generate`, then `sv_cheats 0`).
3. Console: `meta list` (RCBot2 listed), `rcbot_empires_debug_log 1`, `rcbotd addbot 1 2 TestBot`.
4. Expected log line: `[RCBOT2] empires binary size=0 crc=00000000 trusted=0`. Setting `rcbot_empires_force_offsets 1` on Windows is safely ignored (`#ifdef __linux__` guard; Linux-only offsets stay off and a warning is logged).
5. Report: that log line, warnings/errors, map, bot count, what worked, last 50 console lines and dump on a crash. Prebuilt releases target Metamod 1.12 (API 16) and load on Metamod 1.11, 1.12, and 2.0.

## Works on Windows (portable SendProps & DataMaps)

Since the SendProp/DataMap port (`EmpiresFindEntityPropPtr` / `EmpiresIsSpawnPointEnabled`), the following work portably on Linux, Windows, and across game updates without fixed offsets:

- **Navigation, combat, classes, captures, commander seat handover, vehicle driving/combat & EngiBot ticket refunds.**
- **Commander economy & research:** `CEmpTeam` SendProps (`m_iTeamNum`, `resource_balance`, `tickets_balance`, `m_iResearchItem`, `m_iResearchTimeRemaining`, `m_bResearchBuildingBuilt`, `m_bResearchPaused`, `m_bResearched[128]`).
- **Resource points / refineries:** `DT_ResourcePoint` SendProps (`m_bEnabled`, `m_flResSecond`, `m_iResIndex`).
- **Non-refinery commander base building (Barracks, VF, Radar, Armory, Repair Pad, Turrets):** Additive geometric placement fallback (`bot_empires_placement_fallback.{h,cpp}`) runs automatically when `CanPlaceNative()` returns `Unavailable` (slope/flatness, water/void, 8-point perimeter ring, 3D hull & entity overlap, CV/teammate/enemy range, plus per-spot rejection backoff); native Linux placement stays unchanged.
- **Vehicle armor, health & factory restrictions:** `DT_EmpTank` (`m_flVehicleArmor[4]`, `m_iArmorInches[4]`, `m_iArmorInchesMax[4]`, `m_iMaxArmorHealth`, `m_flTotalHealth`) and `DT_EmpParams::m_bTeamRestrictFactory`.
- **Spawns, respawn gate, turret zones, velocity & wages read:** `CEmpSpawn` DataMap `spawnEnabled`, `m_flTimeToRespawn`, `deadflag`, `m_iTurretRestrict`, `CClassInterface::getVelocity`, `DT_PlayerResource::m_flWages` (+ `sm_give` handover).

## Off or reduced on Windows (fixed Linux offsets, guarded by `EmpiresBinaryOffsetsTrusted()`)

| Feature | File | Fallback on Windows |
|---|---|---|
| Revive (skill check & ragdoll origin) | `bot_empires_revive.cpp` | no revives |
| EngiBot purchase (team resource deduction) | `bot_empires_commander_economy.cpp`, `bot_empires_engibot.cpp` | purchase refused (free round-start EngiBots via `rcbot_empires_engibot_start_count` and ticket refunds still work) |
| Engineer skills by rank | `bot_empires.cpp` | default skills only |
| Direct wages transfer (without `sm_give`) | `bot_empires_vehicle.cpp` | works via `sm_give` plugin |
| Vehicle stun timer & internal ammo arrays | `bot_empires_vehicle.cpp`, `bot_empires_lawliet.cpp` | stun duration unknown; generic ammo read used |
| Bot round-stats dedup on join | `bot_empires_binary.cpp` | skipped |
| Native non-refinery build placement | `bot_empires_native_placement.cpp`, `bot_empires_placement_fallback.{h,cpp}` | native hooks compiled out (`#if __linux__`); `CanPlaceNative()` returns `Unavailable` and automatically falls back to the geometric placement check (slope/flatness, water/void, 8-point ring, 3D hull & entity overlap, range/enemy check, plus per-spot server-rejection backoff). Refineries work via `DT_ResourcePoint` |
| Placement diagnosis `empires_commander_build obstruct` | `bot_commands.cpp` | compiled out |

## Porting & MSVC build rules

See [docs/WINDOWS.md](../docs/WINDOWS.md) for the full porting recipe and local Visual Studio 2022 + AMBuild steps. Remaining port order: revive skill/ragdoll origin, EngiBot team-ledger deduction, engineer rank/skills, direct wages write. Code rules: `(std::min)(a, b)`, `(std::numeric_limits<T>::max)()`, plain `snprintf(`; Linux APIs (`dlfcn.h`, ELF, `/proc`) under `#ifdef __linux__`; unique class names across files (`LNK2005`); `static constexpr` in lambdas.
