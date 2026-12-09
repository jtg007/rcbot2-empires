# RCBot2 for Empires — Community FAQ

Frequently asked questions for server owners, administrators, and players running RCBot2 on an Empires dedicated server.

---

## Installation & Setup

### What do I need to run the bots?
- An **Empires dedicated server** (32-bit x86 Linux or Windows; Linux prebuilt binaries require glibc 2.36+, e.g. Debian 12+ / Ubuntu 24.04+).
- **Metamod:Source** `1.11`, `1.12`, or `2.0` (if you also run SourceMod, stay on `1.11` or `1.12`).
- Extract `rcbot2-empires-linux-x86.zip` (or `-windows-x86.zip`) from Releases directly into your server's `empires/` folder so `addons/` merges cleanly.
- Verify the load with `meta list` in the server console. If `RCBot2` is missing or failed to load, check the server console log and `empires/addons/rcbot2/rcbot2_loader.log`.

### How do I update RCBot2 without overwriting my server configs?
Use the official updater scripts attached to every GitHub Release (also in `scripts/`):
- **Linux:** `scripts/update_rcbot2.sh` (`./update_rcbot2.sh /path/to/empires`)
- **Windows:** `scripts/update_rcbot2.ps1` (`.\update_rcbot2.ps1 C:\path\to\empires`)

They verify SHA-256 checksums, skip work when already up to date, preserve `config.ini`, `bot_quota.ini`, `accessclients.ini`, `rcbot2.vdf`, and `maps/*.nav` (saving new upstream defaults as `*.default`), auto-detect SourceMod, and support `--rollback` / `-Rollback`. See [docs/UPDATING.md](UPDATING.md) for `systemd`, cron, LinuxGSM, and Windows Service automation examples.

### Do I need SourceMod?
No — the bots run directly as a Metamod:Source plugin. SourceMod is optional, and the release zip includes a precompiled admin & `!votebots` plugin (`addons/sourcemod/plugins/rcbot2_empires.smx`) that is automatically ignored if SourceMod is not installed.

### Do I need hand-made `.rcw` waypoints?
No. Empires bots navigate using **Source `.nav` navmeshes** (`empires/maps/<map>.nav`), not legacy `.rcw` waypoint files. If a map has no `.nav` file yet, load the map and run:

```console
sv_cheats 1; p_nav_generate
```

Wait until the console confirms the navigation mesh was saved (typically 10–60 seconds; large maps like `emp_mvalley` take longer), then set `sv_cheats 0`.

---

## Gameplay, Commanders & Players

### How do I take over the Command Vehicle from a bot commander?
Walk up to the Command Vehicle and press **Use (`E`)** (or enter it). The bot commander yields the seat to a human player automatically. If you want to prevent bots from entering the CV at all, set `rcbot_empires_auto_commander 0`.

### Can I ask a bot commander for buildings, orders, or research?
Yes. When a bot is in your team's Command Vehicle, write a single word in **team chat**:
- Buildings: `ref`, `rax`, `armory`, `vf`, `rep pad`, `rradar`, `rturrets`, `rwalls`
- Team actions: `targets`, `orders`, `research`, `rec` (recycles the own wall/turret/building you aim at; refuses refineries and the last building of a type)

The bot also understands requests sent through the **SquadControl Plus** request menu (except "Squad Lead", which bots already hand over automatically). Toggle with `rcbot_empires_build_requests 0/1`.

### How do EngiBots work for human commanders?
While commanding, type `/buildengibot` or `!buildengibot` in chat (or `buildengibot` in console).
- Costs `rcbot_empires_engibot_cost` team resources (default `100`), up to `rcbot_empires_engibot_limit` per team (default `2`).
- By default (`rcbot_empires_engibot_free_tickets 1`), EngiBots consume **0 net team tickets** (immediately refunding `+1` ticket on finite-ticket respawns while staying dead once tickets reach `0`).
- Server owners can grant free round-start EngiBots with `rcbot_empires_engibot_start_count <0..limit>` (default `0`).
- EngiBots obey commander Move, Guard (buildings, vehicles, CV), Attack-Location (places an MG turret), and Recycle orders.

### How do I make bots ride along in my vehicle or take squad lead?
- **Ride-along:** Honk your vehicle horn (`emp_activate_vehichorn`) near friendly infantry on foot (`rcbot_empires_horn_boarding 1`). Nearby bots (squadmates first, within `1400 HU`) will board open passenger seats and disembark on combat, hotspots, or front stops.
- **Swap driver seat:** Type `drive`, `get out`, or `swap` in chat when riding with a bot driver in a non-CV vehicle (`rcbot_empires_vehicle_human_handover 1`).
- **Squad Lead & squad revive:** Bots automatically hand Squad Lead to a human squadmate (or type `!sl` in chat). Type `revive` in **squad chat** (`say_squad` or `say_team ;revive`) to trigger a squad revive when enough squad points are available.

### How do I limit bot vehicles, classes, or disable `!votebots`?
- **Auto-fill & quota:** Edit `addons/rcbot2/config/bot_quota.ini`, or use `rcbot_min_bots` / `rcbot_max_bots` (`rcbot_wait_for_human_team 1` waits until a human joins a team; `rcbot_ignore_spectators 1` ignores spectators).
- **Control or disable `!votebots`:** By default `sm_rcbot_votebots_enabled -1` (auto) follows your server config's `rcbot_bots_enabled`, so `!votebots` is automatically **off** when bots are disabled in `config.ini`/`server.cfg`. Set `sm_rcbot_votebots_enabled 1` in `cfg/sourcemod/rcbot2_empires.cfg` to allow low-pop `!votebots` even when bots start disabled, or `0` to disable player `!votebots` always. By default `!votebots` always opens a native SourceMod majority vote (`Yes > No`, ending immediately once all eligible humans vote, including solo); set `sm_rcbot_votebots_solo_instant 1` for the legacy instant solo toggle.
- **Vehicles & classes:**
  - `rcbot_empires_vehicles 0` disables bot vehicle purchases.
  - `rcbot_empires_vehicle_drivers <-1..16>` sets the combat-vehicle driver cap per team (`-1` = automatic ~30 % cap keeping at least 50 % infantry, `0` = no combat-vehicle drivers, `1..16` = fixed cap).
  - `rcbot_empires_max_chassis_tier <0..3>` caps the heaviest chassis bots buy (default `3`: `0` = Jeep only, `1` = APC/Light/AFV, `2` = Medium, `3` = Heavy).
  - `rcbot_empires_allowed_classes` and `rcbot_empires_min_engineers` / `_riflemen` / `_grenadiers` / `_scouts` constrain class picks.

---

## Windows, Game Updates & Console Messages

### Does it work on Windows servers?
Yes, Windows x86 builds are produced automatically in CI. Core gameplay — navigation, combat, captures, commander economy & research (`CEmpTeam` SendProps), refinery site discovery (`DT_ResourcePoint`), non-refinery commander base building (via the additive geometric placement fallback when native placement hooks are `Unavailable`), vehicle armor/health (`DT_EmpTank`), spawn-enabled checks (`spawnEnabled` DataMap keyvalue), turret zones, and EngiBot ticket refunds — works on Windows without fixed offsets.

A few server-internal features still rely on Linux-only offsets and turn off safely on Windows (revive skill check, EngiBot ledger deduction, direct wages transfer without `sm_give`, engineer rank-skill readout, and bot round-stats dedup). Native Linux placement hooks are replaced automatically by the geometric placement fallback with per-spot server-rejection backoff (refineries continue via `DT_ResourcePoint`). See [docs/WINDOWS.md](WINDOWS.md) for the exact table. Setting `rcbot_empires_force_offsets 1` on Windows is safely ignored (`#ifdef __linux__` guard).

### What happens after an Empires game update?
`bot_empires_binary.cpp` checks the size and CRC32 of `empires/bin/server_srv.so` at startup and logs:

```text
[RCBOT2] empires binary size=... crc=... trusted=1
```

If an update changes `server_srv.so`, the plugin logs `trusted=0` and automatically disables the remaining Linux-only offset reads while keeping all portable SendProp features and the geometric commander placement fallback active so the server does not crash.

### Which startup console messages are harmless?
Some common messages in the dedicated server log come from Empires or Source Engine itself, not from RCBot2:
- `Missing map material: GENERIC/...` — stock Empires map BSP material warnings.
- `CEmpVehicleTypes::ParseLoadout: couldn't load file.` — stock Empires server startup message.
- `WARNING: Failed to load 32-bit libtinfo.so.5 or libncurses.so.5.` — Linux `srcds` console library notice.
- `Bad SetLocalAngles(nan,nan,0.000000) on player` — triggered inside Empires' own `CEmpTank::EnterVehicle` when a player enters a Command Vehicle.

---

## Reporting Bugs

When opening an issue or sharing feedback, please include:
1. Map name, approximate player/bot count, and OS (Linux/Windows).
2. The `[RCBOT2] empires binary ...` line and `meta list` output.
3. What happened and roughly where on the map (or a screenshot / short console snippet with `rcbot_empires_debug_log 1`).
