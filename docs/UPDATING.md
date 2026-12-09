# RCBot2-Empires Server Updater

Safe, zero-dependency update scripts for Empires dedicated servers running [RCBot2-Empires](https://github.com/jtg007/rcbot2-empires).

- **`scripts/update_rcbot2.sh`** — Linux (`bash`, `curl`/`wget`, `unzip`/`python3`; no `jq`, `git`, or `gh` needed)
- **`scripts/update_rcbot2.ps1`** — Windows (PowerShell 5.1+ / PowerShell 7+, built-in cmdlets only)

Both scripts are also attached directly to every [GitHub Release](https://github.com/jtg007/rcbot2-empires/releases) alongside the Linux and Windows `.zip` packages.

## What It Does

1. **Checks GitHub Releases (`latest` or a pinned `v*` tag)** using the GitHub REST API (with native SHA-256 asset verification) and automatic fallback to direct `HEAD` headers if the API is rate-limited.
2. **Skips work when already up to date** (idempotent via `addons/rcbot2/.rcbot2-updater.state`) — safe for cron jobs, `systemd`, or Windows Task Scheduler.
3. **Protects server-owner files:**
   - **Always updated:** `addons/rcbot2/bin/*` (atomic replacement on Linux; file-lock detection on Windows) and internal data tables (`weapons.ini`, `hookinfo.ini`, `bot_mods.ini`, `emp_map_spawnpoints.ini`, `*.csv`).
   - **SourceMod auto-detection (`--sourcemod auto` / `-SourceMod auto`):** updates `addons/sourcemod/plugins/rcbot2_empires.smx` and `scripting/` only if `addons/sourcemod/` exists (override with `yes` or `no`). Never touches `cfg/sourcemod/rcbot2_empires.cfg`.
   - **Never overwritten once present:** `config.ini`, `bot_quota.ini`, `accessclients.ini`, `addons/metamod/rcbot2.vdf`. If upstream defaults changed, the new version is saved alongside as `*.default` so you can inspect new cvars with `diff -u`.
   - **Never touched:** `maps/*.nav`, `addons/rcbot2/profiles/`, `addons/rcbot2/waypoints/`, `cfg/*`.
4. **Pre-flight safety:**
   - Linux verifies **glibc >= 2.36** before touching anything (prevents silent Metamod load failures on older distros).
   - Verifies archive **SHA-256** and blocks zip-slip, symlinks, corrupted archives, wrong-platform zips, and unexpected paths outside `addons/`.
   - Saves rollback backups in `addons/rcbot2/.updater-backups/` (keeps last 5 by default).

---

## Linux Quick Start

Download directly from the latest GitHub Release (or copy `scripts/update_rcbot2.sh` from this repository):

```bash
curl -fsSLO https://github.com/jtg007/rcbot2-empires/releases/download/latest/update_rcbot2.sh
chmod +x update_rcbot2.sh

# Check if an update is available (exit 0 = current, 10 = update available)
./update_rcbot2.sh --check /srv/empires-ds/empires

# Install or update to latest
./update_rcbot2.sh /srv/empires-ds/empires

# Pin a specific versioned tag
./update_rcbot2.sh --tag v1.0.0 /srv/empires-ds/empires

# Undo the last update
./update_rcbot2.sh --rollback list /srv/empires-ds/empires
./update_rcbot2.sh --rollback /srv/empires-ds/empires
```

### Automation Examples (Linux)

**Best zero-disruption setup — `systemd ExecStartPre=`** (automatically updates whenever the server restarts, never kicking active players):

```ini
[Service]
ExecStartPre=/usr/local/bin/update_rcbot2.sh --quiet /srv/empires-ds/empires
ExecStart=/srv/empires-ds/srcds_run -game empires ...
```

**Nightly cron job (only restarts if an update was actually installed):**

```cron
# Every day at 04:30 — silent unless an update is applied or an error occurs
30 4 * * * /usr/local/bin/update_rcbot2.sh --quiet --systemd empires.service /srv/empires-ds/empires
```

**LinuxGSM example:**

```cron
30 4 * * * "$HOME/update_rcbot2.sh" --quiet --post-cmd "$HOME/empserver restart" "$HOME/serverfiles/empires"
```

**Only update when the server is stopped:**

```bash
./update_rcbot2.sh --only-if-stopped /srv/empires-ds/empires
```

---

## Windows Quick Start

Download directly from the latest GitHub Release (or copy `scripts/update_rcbot2.ps1` from this repository):

```powershell
Invoke-WebRequest -Uri https://github.com/jtg007/rcbot2-empires/releases/download/latest/update_rcbot2.ps1 -OutFile update_rcbot2.ps1

# Check if an update is available (exit 0 = current, 10 = update available)
.\update_rcbot2.ps1 -Check C:\servers\empires-ds\empires

# Update (stop srcds.exe first, or pass -ServiceName / -PreCmd and -PostCmd)
.\update_rcbot2.ps1 C:\servers\empires-ds\empires

# Automatically stop & restart a Windows service ONLY when an update is available
.\update_rcbot2.ps1 -Quiet -ServiceName EmpiresServer C:\servers\empires-ds\empires

# Roll back the last update
.\update_rcbot2.ps1 -Rollback list C:\servers\empires-ds\empires
.\update_rcbot2.ps1 -Rollback latest C:\servers\empires-ds\empires
```

---

## Common Options

| Linux (`update_rcbot2.sh`) | Windows (`update_rcbot2.ps1`) | Purpose |
|---|---|---|
| `--check` | `-Check` | Dry-run check only (`0` = current, `10` = update available) |
| `--tag <tag>` | `-Tag <tag>` | Install a pinned release tag (default: `latest`) |
| `--from-zip <file>` | `-FromZip <file>` | Install from a local release zip without network access |
| `--force` | `-Force` | Reinstall even if the installed release already matches |
| `--quiet` | `-Quiet` | Suppress output when already up to date (ideal for cron / Task Scheduler) |
| `--sourcemod auto\|yes\|no` | `-SourceMod auto\|yes\|no` | Control `addons/sourcemod/` installation (default: `auto`) |
| `--keep-all-configs` | `-KeepAllConfigs` | Protect every file under `addons/rcbot2/config/` |
| `--overwrite-configs` | `-OverwriteConfigs` | Overwrite protected configs with release defaults (backed up first) |
| `--keep-backups <N>` | `-KeepBackups <N>` | Number of rollback backups to retain (default: `5`, `0` = disable) |
| `--rollback [id\|list]` | `-Rollback <latest\|id\|list>` | List or restore saved backups |
| `--only-if-stopped` | `-OnlyIfStopped` | Exit `20` if the server is running / DLLs are locked |
| `--systemd <unit>` | `-ServiceName <name>` | Restart a systemd unit (Linux) or stop/restart a Windows service only on change |
| `--pre-cmd` / `--post-cmd` | `-PreCmd` / `-PostCmd` | Shell hooks run only when an update or rollback actually executes |

---

## Exit Codes

| Code | Meaning |
|---:|---|
| `0` | Success (updated, rolled back, or already up to date) |
| `1` | Error (download/checksum/glibc/permission/lock failure) |
| `10` | Update available (`--check` / `-Check` mode only) |
| `20` | Skipped because the server is currently running (`--only-if-stopped` / `-OnlyIfStopped`) |

---

## Testing the Updater

The offline regression suite (`scripts/run_updater_tests.sh`) runs automatically as part of `scripts/run_unit_tests.sh` and CI. To also probe the live GitHub Releases endpoint (read-only `--check`), run:

```bash
scripts/run_updater_tests.sh --live
```
