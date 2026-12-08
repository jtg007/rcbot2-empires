# RCBot2 for Empires — working rules for AI agents and contributors

Shared rules for AI agents and human contributors.

Goal: improve the existing RCBot2 Empires bots step by step into good, playable bots.
No rewrite, no parallel "AI v2", no new framework without a measured gap.

## Working rules

- **One agent runs the whole loop:** change, build, test (in the background, output to a file,
  filter only the needed lines), evaluate. No mandatory hand-offs between agents.
- **Prioritize by player impact:** what a player notices in a 10-bot match at 1× (captures,
  vehicles bought and arriving, no hangs) comes before technical fine-tuning. Yardstick:
  10-bot 1× matches on `emp_crossroads` (no flags) and flag maps (e.g. `emp_palmbay`).
- **Shortest test first:** unit tests → targeted scenario script / `dev_quick.sh` (fast-forward
  only where allowed) → 10-bot 1× match once the short test passes and match impact is the question.
- Before a diagnostic run, state which observation changes the next step. Reuse a saved baseline
  when build, map, speed and trigger match; compare the same outcome under the same conditions.
- Trigger rare mechanics in the smallest scenario that ends at the observable outcome; assess
  natural activation in regular matches separately. Give each 10-bot 1× match one primary question.
- **Do not assume game mechanics:** check the game binary (`server_srv.so`) or game data before
  implementing rules (valid targets, turret limits, ammo/reload behaviour).
- Revert a fix that worsens the measured metric instead of committing it. Write "built, not measured"
  whenever a change has no numbers from a real run yet.
- **Timebox & escalation:** park a topic in [`docs/OPEN_WORK.md`](docs/OPEN_WORK.md) with a one-line
  finding if ~1 session yields no measurable gain. If two serious attempts fail to find the root
  cause, ask the user (with symptom, numbers, run folder and both attempts) or park the topic.
- Build, deploy and test only on an **isolated** test server, never on a public/production one.
- Never kill processes by name or pattern (`pkill`, `killall srcds`, …); stop only PIDs you started.
- **Act like a player, not a loop:** check progress locally and escalate in steps (try differently →
  other goal → give up), logging `stall-escalate who=... stage=... reason=...` so real bugs stay visible.
- Documentation, static review and analysis of saved logs need no server run; note which build
  revision a gameplay observation covers. Keep `README.md` and [`docs/OPEN_WORK.md`](docs/OPEN_WORK.md)
  in sync with capability, cvar, script or known-issue changes (English, no local paths).

## Fast-Iteration Rule (bundle server tests)

- Never run `dev_*.sh` or `dev_check.sh` separately for each subtask or single cvar edit.
- Implement the full work package first, build once incrementally with `scripts/dev_build.sh` (~5 s;
  use `SDK_ROOT=... MANIFEST_DIR=... scripts/build_empires.sh` only when a clean from-scratch build
  is needed), and verify new decision logic primarily via fast offline unit tests
  (`scripts/run_unit_tests.sh` / `*_test.cpp`).
- Run live server tests (`dev_*.sh`, `scripts/dev_check.sh`) once bundled at the end of the package.

## Architecture guardrails (Graphify & No Band-Aids)

- **Code graph before edits:** when `graphify-out/graph.json` is present, check callers and
  neighboring systems (`graphify callers`, `graphify affected`) before modifying `CBotEmpires` /
  `bot_empires*.cpp`, and refresh with `graphify update .` afterwards.
- **No band-aids:**
  - Do not attach new loose `bool`/`float` flags directly to `CBotEmpires` when the field belongs
    in an existing or thematic sub-struct.
  - Do not append ad-hoc flag-chain exceptions to `getTasks()`, `modThink()`, `handleWeapons()`,
    `applyCustomLookAngles()` or `alterOutgoingUserCmd()` — model new exclusive modes or action
    capabilities through `EmpiresActionOwner` (`bot_empires_action_owner.h`).
  - Do not mask buttons blindly at tick end in `alterOutgoingUserCmd()` to hide symptoms from
    earlier phases; fix the root cause where the wrong button or movement originates.

## Setup

| What | Where |
|---|---|
| Source | `utils/RCBot2_meta/` |
| Build dependencies | folder with `alliedmodders/{hl2sdk-sdk2013,metamod-source,sourcemod}` and `hl2sdk-manifests/`; default `../rcbot2-clean`, override with `RCBOT_DEPS_DIR` |
| Test server | isolated Empires dedicated server (Linux, SteamCMD) with Metamod:Source + RCBot2; set `EMPIRES_TEST_SERVER` in `scripts/dev.local` (copy `scripts/dev.local.example`) |
| Navmeshes | `empires/maps/<map>.nav`; missing ones: load map, `sv_cheats 1; p_nav_generate`, then `sv_cheats 0` |
| Test runs | `<test server>/dev-runs/` (recorder sessions: `<test server>/empires/analysis/session-*`) |
| Game binary | `<test server>/empires/bin/server_srv.so` (32-bit Linux, with symbols) |

## Build and test

```sh
scripts/dev_build.sh                          # incremental build (~5 s), prints the .so path
scripts/run_unit_tests.sh                     # 64 offline unit tests (~5 s, no SDK or server)
scripts/dev_check.sh                          # regression: unit + 5 parallel scenarios (6/6, ~1 min)
scripts/dev.sh <map> <bots> <minutes>         # build, deploy, run, summary
scripts/dev_quality.sh <fast|match|full|--audit RUN|--compare A B>  # quality & bug audit
scripts/dev_run.py --summarize RUN_DIR SESSION_DIR
SDK_ROOT=../rcbot2-clean/alliedmodders MANIFEST_DIR=../rcbot2-clean/hl2sdk-manifests scripts/build_empires.sh  # clean build
```

GitHub Actions builds Linux and Windows (MSVC, x86) on every push; pushes to `main` refresh the
`latest` release. For MSVC compatibility: write `(std::min)(…)`, `(std::numeric_limits<T>::max)()`
and plain `snprintf(` (SDK macro collisions), and guard Linux-only APIs (`dlfcn.h`, ELF) under
`#ifdef __linux__`.

Key scenario scripts (`scripts/`, see script headers for exact flags):
- Core & quality: `dev_chain.sh`, `dev_quick.sh [map] [min]` (`QUICK_*`), `dev_econ.sh`,
  `dev_team_match.sh [map] [min]` (`DEV_REAL_ECON=1`, `--summarize RUN_DIR`, `MATCH_FLOW.md`),
  `dev_threat_ab.sh`, `manual_match.sh` (production rules by default; `MANUAL_FAST_ECON=1` for fast econ).
- Vehicles & driving: `dev_buy.sh`, `dev_vf_drive.sh [0|1|place]`, `dev_turn.sh <1-4>`,
  `dev_vehicle_obstacle.sh`, `dev_gate.sh [east|west] [runs] ["B cvars"]`, `dev_pad.sh`,
  `dev_mixed.sh`, `dev_ammo.sh`, `dev_crate.sh`, `dev_ammocall.sh`, `dev_lawliet.sh`.
- Infantry, engineers & orders: `dev_orders.sh`, `dev_cmdorders.sh`, `dev_request.sh`,
  `dev_engibot.sh`, `dev_turret.sh`, `dev_deploy.sh`, `dev_revive.sh`, `dev_heal.sh`,
  `dev_seismic.sh`, `dev_anti_vehicle.sh`, `dev_vehicle_grenade.sh`, `dev_wallwalk.sh`,
  `dev_cvwalk.sh`, `dev_repaircall.sh`, `dev_navgen.sh <map>`.

Environment variables for `dev.sh`:
- `DEV_UNTIL="regex"` (end on match; always set for targeted runs), `DEV_EXPECT="regex"` (require
  match after latest `mark`), `DEV_FAIL="regex"` (abort on match), `DEV_SHOW="regex"` (filter output).
- `DEV_ROSTER="2:1 2:3"` (`team:class` — 2 NF / 3 BE; 0 Scout, 1 Rifleman, 2 Grenadier, 3 Engineer).
- `DEV_PRE="cmd;cmd"` (before bots join), `DEV_CMDS="wait 10;cmd;waitfor 120 regex;mark;cmd"` (after).
- `DEV_TIMESCALE=4` (fast-forward for driving/economy only — **breaks mortars and tank cannons (`CEmpShell`)**).
- `DEV_PORT=49926` (default 49925; separate port per parallel run), `DEV_NO_RECORDER=1`,
  `DEV_SKIP_BUILD=1`, `DEV_BUILD_HASH`, `DEV_BOT_NAMES=fixed`, `DEV_SERVER_CFG="cmd;cmd"`,
  `RCBOT_CPUS` (default `4,5,10,11`, empty = all), `RCBOT_NICE` (10).

A shared library links even with missing symbols (`RCBot2 not loaded` / `undefined symbol` in
`server.log`); check with `nm -uC <.so>`. Detailed diagnostics default to off (`rcbot_empires_debug_log 0`);
the test harness enables `rcbot_empires_debug_log 1`. Always filter logs instead of reading them whole.

**Test server economy:** test `server.cfg`/`testing.cfg` uses fast economy (resource ×10, research
complete, debug vehicles). Starting resources are created at map load before `DEV_PRE`, so realistic
economy requires `DEV_SERVER_CFG` (`DEV_REAL_ECON=1` in `dev_team_match.sh`, `dev_econ.sh`,
`manual_match.sh`).

## Tools for root-cause work

| What | How |
|---|---|
| Map & navmesh image (check first for spatial bugs) | `python3 -I tools/nav_overview.py <map>.nav --bsp <map>.bsp --terrain --props --vehicle-width 284 --log <run>/server.log --userid <uid> --crop x0,y0,x1,y1 --output out.png`; `tools/check_nav.py` checks components |
| In-game navmesh scan | `rcbotd empires_nav_scan x y z x2 y2 z2 [vehicle-width]` (requires ≥ 1 bot to load mesh) |
| Move / UI unit orders | `rcbotd empires_test_commander_move bot <userid> x y z`; `rcbotd empires_test_unit_order <cmd_uid> <type> <unit_uid> x y z [target\|b\|bd]` |
| Combat / placement hooks | `empires_test_kill_zone`, `empires_test_near_death`, `empires_commander_build <type> spot`, `empires_test_botcmd` (1–32×), `empires_test_bring` |
| Game binary & notes | `nm -C --defined-only`, `objdump -d -C --start-address=…`; RE notes in `reverse-engineering/notes/` |
| Hang analysis | `navmesh-stuck` + `navmesh-stuck-trace` (`worldspawn` = map geometry) |

## Known facts (measured, do not re-derive)

- **Mortars and tank cannons require `DEV_TIMESCALE=1`:** both fire `CEmpShell`, which checks
  `curtime - realtime_spawn > 30` (`0x3abe90`) and detonates at the muzzle under `host_timescale > 1`.
- Tank turrets read command view angles relative to the hull (`reverse-engineering/notes/vehicle-driving.md`).
- Engineer kit traces 100 HU from the eye (second trace 150, `0x3cf110`); builds ~4.7 HP/s with clip.
- MOVE orders end in-game only within 100 HU (3D); `kFailureCooldown` blocks a failed goal+segment for 15 s.
- Navmesh limits (`bot_navmesh_api.cpp`): climb max 40, drop max 200; buildings are detoured dynamically (`ApplyBuildingDetours`).
- `emp_streetsoffire` and `emp_crossroads` have no flags (`emp_cap_point`); use e.g. `emp_palmbay` or `emp_coast` for flag tests.
- `bot_empires_binary.cpp` checks `server_srv.so` size/CRC (`kKnownBinaries`) on Linux; after a game update or on Windows, fixed-offset reads stay off while SendProp/DataMap features stay on (`rcbot_empires_force_offsets` is guarded by `#ifdef __linux__` and ignored on Windows).
- Sandboxes: test runs need write access to the test server and `~/.cache/rcbot2-dev-build`, a PTY, a netlink socket and local UDP ports from 49925. Without that, only edit and build.
