#!/usr/bin/env bash
# update_rcbot2.sh — Safe, idempotent updater for RCBot2-Empires on Linux dedicated servers.
#
# Updates binaries and (if SourceMod is installed) the precompiled SourceMod plugin
# from GitHub Releases (jtg007/rcbot2-empires) while preserving server-owner configs,
# navmeshes, and profiles. Supports atomic file replacement, glibc ABI pre-checks,
# SHA-256 verification, automatic backups, --rollback, --check, and pre/post hooks.
#
# Requirements: bash, curl or wget, unzip or python3. No jq, git, or gh needed.
#
# Usage:
#   ./update_rcbot2.sh [options] <empires-dir>
#
# Examples:
#   ./update_rcbot2.sh /srv/empires-ds/empires
#   ./update_rcbot2.sh --check /srv/empires-ds/empires
#   ./update_rcbot2.sh --quiet --post-cmd "systemctl restart empires" /srv/empires-ds/empires
#   ./update_rcbot2.sh --rollback /srv/empires-ds/empires

set -euo pipefail

SCRIPT_VERSION="1.0.0"
DEFAULT_REPO="jtg007/rcbot2-empires"
DEFAULT_TAG="latest"
DEFAULT_ASSET="rcbot2-empires-linux-x86.zip"
MIN_GLIBC_VERSION="2.36"

# Owner-edited config files that must NEVER be overwritten once they exist
# (unless --overwrite-configs is passed). New upstream versions are written as *.default.
PROTECTED_CONFIGS=(
  "addons/rcbot2/config/config.ini"
  "addons/rcbot2/config/bot_quota.ini"
  "addons/rcbot2/config/accessclients.ini"
  "addons/metamod/rcbot2.vdf"
)

# Options
REPO="${RCBOT2_REPO:-$DEFAULT_REPO}"
TAG="${RCBOT2_TAG:-$DEFAULT_TAG}"
ASSET_NAME="$DEFAULT_ASSET"
EMPIRES_DIR="${EMPIRES_DIR:-}"
FROM_ZIP=""
SOURCEMOD_MODE="auto"    # auto | yes | no
CHECK_ONLY=0
FORCE=0
QUIET=0
KEEP_ALL_CONFIGS=0
OVERWRITE_CONFIGS=0
SKIP_GLIBC_CHECK=0
ALLOW_NEW_DIR=0
ONLY_IF_STOPPED=0
KEEP_BACKUPS=5
ROLLBACK_TARGET=""
PRE_CMD=""
POST_CMD=""
SYSTEMD_UNIT=""
GITHUB_TOKEN="${GITHUB_TOKEN:-}"

# Runtime state
TMP_DIR=""
LOCK_FD=""
LOCK_FILE=""

usage() {
  cat <<'EOF'
RCBot2-Empires Linux Server Updater

Usage:
  update_rcbot2.sh [options] <empires-dir>

Arguments:
  <empires-dir>             Path to the Empires game directory (e.g. /srv/empires-ds/empires),
                            or its parent server directory containing empires/gameinfo.txt.

Options:
  -d, --dir <path>          Same as positional <empires-dir> (or set EMPIRES_DIR env var).
  -t, --tag <tag>           Release tag to install (default: latest). Example: v1.2.0
      --repo <owner/repo>   GitHub repository (default: jtg007/rcbot2-empires).
      --from-zip <file>     Install from a local release zip instead of downloading.
  -c, --check               Check whether an update is available without modifying files.
                            Exit codes: 0 = up to date, 10 = update available, 1 = error.
  -f, --force               Reinstall even if the installed release already matches.
  -q, --quiet               Suppress output when already up to date (ideal for cron).
      --sourcemod <mode>    How to handle addons/sourcemod/ files:
                              auto (default) — update only if addons/sourcemod/ exists
                              yes            — always install/update SourceMod plugin
                              no             — never touch addons/sourcemod/
      --keep-all-configs    Protect every file under addons/rcbot2/config/ (not only
                            config.ini, bot_quota.ini, accessclients.ini).
      --overwrite-configs   Overwrite existing configs with release defaults (backed up first).
      --keep-backups <N>    Number of rollback backups to retain (default: 5, 0 = disable).
      --rollback [id|list]  Restore the latest backup (or a specific timestamp), or 'list'.
      --only-if-stopped     Abort with exit code 20 if srcds_linux is running in this server.
      --systemd <unit>      Restart this systemd unit ONLY if an update (or rollback) occurred.
      --pre-cmd <cmd>       Shell command run right before files are modified (only when updating).
      --post-cmd <cmd>      Shell command run after a successful update (or rollback).
      --skip-glibc-check    Skip the glibc >= 2.36 compatibility check.
      --allow-new-dir       Allow installing into a directory without gameinfo.txt / addons/.
  -h, --help                Show this help text.
  -V, --version             Show updater version.

Environment variables:
  EMPIRES_DIR               Default server directory if not passed on the command line.
  GITHUB_TOKEN              Optional GitHub token to raise API rate limits (fallback works without).
  RCBOT2_REPO / RCBOT2_TAG  Override default repository or release tag.

Exit codes:
  0   Success (updated, rolled back, or already up to date)
  1   Error
  10  Update available (only with --check)
  20  Skipped because srcds_linux is running (only with --only-if-stopped)
EOF
}

log_info() {
  if [[ "$QUIET" -eq 0 ]]; then
    printf '[rcbot2-update] %s\n' "$*"
  fi
}

log_always() {
  printf '[rcbot2-update] %s\n' "$*"
}

log_warn() {
  printf '[rcbot2-update] WARNING: %s\n' "$*" >&2
}

log_err() {
  printf '[rcbot2-update] ERROR: %s\n' "$*" >&2
}

cleanup() {
  if [[ -n "$TMP_DIR" && -d "$TMP_DIR" ]]; then
    rm -rf "$TMP_DIR"
  fi
  if [[ -n "$LOCK_FD" ]]; then
    eval "exec ${LOCK_FD}>&-" 2>/dev/null || true
  fi
}
trap cleanup EXIT

have_cmd() {
  command -v "$1" >/dev/null 2>&1
}

# Compare two dotted version strings (returns 0 if $1 >= $2).
version_ge() {
  local a="$1" b="$2"
  local IFS=.
  local -a va vb
  read -r -a va <<<"$a"
  read -r -a vb <<<"$b"
  local i max_len=${#va[@]}
  if (( ${#vb[@]} > max_len )); then max_len=${#vb[@]}; fi
  for (( i = 0; i < max_len; i++ )); do
    local x="${va[i]:-0}" y="${vb[i]:-0}"
    x="${x%%[^0-9]*}"; y="${y%%[^0-9]*}"
    [[ -z "$x" ]] && x=0
    [[ -z "$y" ]] && y=0
    if (( 10#$x > 10#$y )); then return 0; fi
    if (( 10#$x < 10#$y )); then return 1; fi
  done
  return 0
}

check_glibc() {
  [[ "$SKIP_GLIBC_CHECK" -eq 1 ]] && return 0

  local ver=""
  if have_cmd getconf; then
    ver="$(getconf GNU_LIBC_VERSION 2>/dev/null | awk '{print $2}' || true)"
  fi
  if [[ -z "$ver" ]] && have_cmd ldd; then
    ver="$(ldd --version 2>&1 | head -n 1 | grep -oE '[0-9]+\.[0-9]+(\.[0-9]+)?' | tail -n 1 || true)"
  fi
  if [[ -z "$ver" ]]; then
    log_warn "Could not determine system glibc version; continuing (required: >= ${MIN_GLIBC_VERSION})."
    return 0
  fi

  if ! version_ge "$ver" "$MIN_GLIBC_VERSION"; then
    log_err "System glibc is ${ver}, but prebuilt RCBot2-Empires Linux binaries require glibc >= ${MIN_GLIBC_VERSION} (Debian 12+ / Ubuntu 24.04+)."
    log_err "Metamod will silently fail to load the plugin on older glibc. Build from source or pass --skip-glibc-check to override."
    return 1
  fi
  return 0
}

# Safe KEY=VALUE reader (never sources untrusted content).
read_state_key() {
  local file="$1" key="$2"
  [[ -f "$file" ]] || return 0
  awk -F'=' -v k="$key" '
    $1 == k {
      sub(/^[^=]*=/, "", $0)
      print $0
      exit
    }
  ' "$file"
}

compute_sha256() {
  local file="$1"
  if have_cmd sha256sum; then
    sha256sum "$file" | awk '{print tolower($1)}'
  elif have_cmd shasum; then
    shasum -a 256 "$file" | awk '{print tolower($1)}'
  elif have_cmd python3; then
    python3 -c 'import hashlib,sys; h=hashlib.sha256(); f=open(sys.argv[1],"rb");
for c in iter(lambda: f.read(65536), b""): h.update(c)
print(h.hexdigest())' "$file"
  else
    return 1
  fi
}

http_download() {
  local url="$1" out="$2" accept="${3:-}"
  if have_cmd curl; then
    local -a args=(
      -fsSL
      --connect-timeout 15
      --max-time 300
      --retry 2
      --retry-delay 2
      -A "rcbot2-empires-updater/${SCRIPT_VERSION}"
      -o "$out"
    )
    if [[ -n "$accept" ]]; then
      args+=(-H "Accept: ${accept}")
    fi
    if [[ -n "$GITHUB_TOKEN" && "$url" == *"api.github.com"* ]]; then
      args+=(-H "Authorization: Bearer ${GITHUB_TOKEN}")
    fi
    curl "${args[@]}" "$url"
  elif have_cmd wget; then
    local -a args=(
      -q
      --timeout=30
      --tries=3
      --user-agent="rcbot2-empires-updater/${SCRIPT_VERSION}"
      -O "$out"
    )
    if [[ -n "$accept" ]]; then
      args+=(--header="Accept: ${accept}")
    fi
    if [[ -n "$GITHUB_TOKEN" && "$url" == *"api.github.com"* ]]; then
      args+=(--header="Authorization: Bearer ${GITHUB_TOKEN}")
    fi
    wget "${args[@]}" "$url"
  else
    log_err "Neither 'curl' nor 'wget' is installed."
    return 1
  fi
}

# Fetch HTTP headers (following redirects) into $out.
http_head() {
  local url="$1" out="$2"
  if have_cmd curl; then
    curl -fsSIL \
      --connect-timeout 15 \
      --max-time 30 \
      -A "rcbot2-empires-updater/${SCRIPT_VERSION}" \
      "$url" >"$out"
  elif have_cmd wget; then
    wget --spider --server-response --timeout=30 \
      --user-agent="rcbot2-empires-updater/${SCRIPT_VERSION}" \
      "$url" 2>"$out" >/dev/null
  else
    log_err "Neither 'curl' nor 'wget' is installed."
    return 1
  fi
}

# Parse GitHub release JSON for our specific asset.
# Prints 7 tab-separated fields:
#   release_name, commit_sha, published_at, asset_id, asset_size, asset_sha256, download_url
parse_release_json() {
  local json_file="$1" target_asset="$2"
  if have_cmd python3; then
    python3 - "$json_file" "$target_asset" <<'PY'
import json, sys

with open(sys.argv[1], "r", encoding="utf-8") as fh:
    data = json.load(fh)

target = sys.argv[2]
asset = None
for item in data.get("assets", []):
    if item.get("name") == target:
        asset = item
        break

if asset is None:
    sys.exit(2)

digest = asset.get("digest") or ""
if digest.lower().startswith("sha256:"):
    digest = digest.split(":", 1)[1].lower()
else:
    digest = ""

fields = [
    str(data.get("name") or data.get("tag_name") or ""),
    str(data.get("target_commitish") or ""),
    str(data.get("published_at") or ""),
    str(asset.get("id") or ""),
    str(asset.get("size") or ""),
    digest,
    str(asset.get("browser_download_url") or ""),
]
print("\t".join(f.replace("\t", " ").replace("\n", " ") for f in fields))
PY
  else
    # Pure-awk JSON scanner fallback (no jq / python3 required). Works on both
    # compact single-line JSON (actual GitHub REST API output) and pretty-printed
    # JSON, safely ignoring braces/brackets inside string values like release notes.
    awk -v target="$target_asset" '
      BEGIN { buf = "" }
      { buf = buf $0 "\n" }
      END {
        len = length(buf)
        pos = 1
        sp = 0
        assets_sp = 0
        found = 0
        rel_name = ""; rel_tag = ""; rel_sha = ""; rel_pub = ""
        cur_id = ""; cur_size = ""; cur_digest = ""; cur_url = ""; cur_match = 0
        best_id = ""; best_size = ""; best_digest = ""; best_url = ""
        expect_key = 0
        expect_colon = 0
        cur_key = ""

        while (pos <= len) {
          while (pos <= len) {
            c = substr(buf, pos, 1)
            if (c == " " || c == "\t" || c == "\r" || c == "\n") pos++
            else break
          }
          if (pos > len) break

          c = substr(buf, pos, 1)

          if (c == "{" || c == "[") {
            pos++
            if (sp == 1 && stk[1] == "{" && expect_colon == 0 && cur_key == "assets" && c == "[") {
              sp++
              stk[sp] = "["
              assets_sp = sp
              cur_key = ""
              expect_key = 0
              continue
            }
            sp++
            stk[sp] = c
            if (c == "{" && assets_sp > 0 && sp == assets_sp + 1) {
              cur_id = ""; cur_size = ""; cur_digest = ""; cur_url = ""; cur_match = 0
            }
            cur_key = ""
            expect_key = (c == "{") ? 1 : 0
            expect_colon = 0
            continue
          }

          if (c == "}" || c == "]") {
            pos++
            if (c == "}" && assets_sp > 0 && sp == assets_sp + 1 && cur_match && !found) {
              found = 1
              best_id = cur_id; best_size = cur_size; best_digest = cur_digest; best_url = cur_url
            }
            if (c == "]" && sp == assets_sp) {
              assets_sp = 0
            }
            if (sp > 0) sp--
            cur_key = ""
            expect_key = 0
            expect_colon = 0
            continue
          }

          if (c == ":") {
            pos++
            expect_colon = 0
            continue
          }

          if (c == ",") {
            pos++
            cur_key = ""
            expect_key = (sp > 0 && stk[sp] == "{") ? 1 : 0
            expect_colon = 0
            continue
          }

          is_str = 0
          val = ""
          if (c == "\"") {
            is_str = 1
            pos++
            while (pos <= len) {
              ch = substr(buf, pos, 1)
              pos++
              if (ch == "\\") {
                if (pos > len) break
                esc = substr(buf, pos, 1)
                pos++
                if (esc == "\"" || esc == "\\" || esc == "/") val = val esc
                else if (esc == "n" || esc == "r" || esc == "t") val = val " "
                else val = val "\\" esc
              } else if (ch == "\"") {
                break
              } else {
                val = val ch
              }
            }
          } else {
            start = pos
            while (pos <= len) {
              ch = substr(buf, pos, 1)
              if (ch == "," || ch == "}" || ch == "]" || ch == " " || ch == "\t" || ch == "\r" || ch == "\n") break
              pos++
            }
            val = substr(buf, start, pos - start)
          }

          if (sp > 0 && stk[sp] == "{" && expect_key) {
            cur_key = val
            expect_key = 0
            expect_colon = 1
            continue
          }

          if (sp == 1 && stk[1] == "{" && cur_key != "") {
            if (is_str) {
              if (cur_key == "name") rel_name = val
              else if (cur_key == "tag_name") rel_tag = val
              else if (cur_key == "target_commitish") rel_sha = val
              else if (cur_key == "published_at") rel_pub = val
            }
            cur_key = ""
          } else if (assets_sp > 0 && sp == assets_sp + 1 && stk[sp] == "{" && cur_key != "") {
            if (cur_key == "id" && !is_str && val ~ /^[0-9]+$/) cur_id = val
            else if (cur_key == "size" && !is_str && val ~ /^[0-9]+$/) cur_size = val
            else if (cur_key == "name" && is_str) { if (val == target) cur_match = 1 }
            else if (cur_key == "digest" && is_str) cur_digest = val
            else if (cur_key == "browser_download_url" && is_str) cur_url = val
            cur_key = ""
          }
        }

        if (!found) exit 2
        if (rel_name == "") rel_name = rel_tag
        if (tolower(best_digest) ~ /^sha256:/) best_digest = tolower(substr(best_digest, 8))
        else best_digest = ""
        gsub(/[\t\r\n]/, " ", rel_name)
        gsub(/[\t\r\n]/, " ", rel_sha)
        gsub(/[\t\r\n]/, " ", rel_pub)
        gsub(/[\t\r\n]/, " ", best_url)
        printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\n", rel_name, rel_sha, rel_pub, best_id, best_size, best_digest, best_url
      }
    ' "$json_file"
  fi
}

# List and validate zip entries (blocks zip-slip, absolute paths, and non-addons paths).
validate_and_extract_zip() {
  local zip_file="$1" dest_dir="$2"

  if have_cmd unzip; then
    if ! unzip -tq "$zip_file" >/dev/null 2>&1; then
      log_err "Downloaded archive is corrupted (unzip integrity test failed)."
      return 1
    fi
    if unzip -Z "$zip_file" 2>/dev/null | awk '/^l/ { found = 1 } END { exit !found }'; then
      log_err "Archive contains symbolic links; aborting for safety."
      return 1
    fi
    local entry
    while IFS= read -r entry; do
      [[ -z "$entry" ]] && continue
      if [[ "$entry" == /* || "$entry" =~ (^|/)\.\.(/|$) ]]; then
        log_err "Refusing unsafe archive entry: ${entry}"
        return 1
      fi
      if [[ "$entry" != addons && "$entry" != addons/* ]]; then
        log_err "Refusing unexpected archive entry outside addons/: ${entry}"
        return 1
      fi
    done < <(unzip -Z1 "$zip_file")
    unzip -qo "$zip_file" -d "$dest_dir"
  elif have_cmd python3; then
    python3 - "$zip_file" "$dest_dir" <<'PY'
import os, stat, sys, zipfile

zip_path, dest = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(zip_path, "r") as zf:
    bad = zf.testzip()
    if bad is not None:
        sys.stderr.write(f"Corrupted zip member: {bad}\n")
        sys.exit(1)
    for info in zf.infolist():
        name = info.filename
        if name.startswith("/") or ".." in name.split("/") or (name != "addons" and not name.startswith("addons/")):
            sys.stderr.write(f"Refusing unsafe archive entry: {name}\n")
            sys.exit(1)
        # Reject symlinks inside zip
        mode = info.external_attr >> 16
        if stat.S_ISLNK(mode):
            sys.stderr.write(f"Refusing symlink archive entry: {name}\n")
            sys.exit(1)
    zf.extractall(dest)
PY
  else
    log_err "Neither 'unzip' nor 'python3' is installed to extract the archive."
    return 1
  fi

  # Extra safety: verify no symlinks were extracted anywhere in staging.
  if find "$dest_dir" -type l | grep -q .; then
    log_err "Archive contains symbolic links; aborting for safety."
    return 1
  fi
}

# Detect if srcds_linux is running with our server directory open (read-only /proc scan).
detect_running_srcds() {
  local target_real="$1"
  local parent_real
  parent_real="$(cd "$target_real/.." && pwd -P)"
  local pids=()
  local proc_dir comm cwd pid
  for proc_dir in /proc/[0-9]*; do
    [[ -r "$proc_dir/comm" ]] || continue
    comm="$(cat "$proc_dir/comm" 2>/dev/null || true)"
    [[ "$comm" == "srcds_linux" || "$comm" == "srcds_i686" || "$comm" == "srcds" ]] || continue
    pid="${proc_dir##*/}"
    cwd="$(readlink -f "$proc_dir/cwd" 2>/dev/null || true)"
    if [[ "$cwd" == "$target_real" || "$cwd" == "$parent_real" || "$cwd" == "$target_real/"* ]]; then
      pids+=("$pid")
      continue
    fi
    if [[ -r "$proc_dir/maps" ]] && grep -qF "${target_real}/addons/rcbot2/" "$proc_dir/maps" 2>/dev/null; then
      pids+=("$pid")
    fi
  done
  if (( ${#pids[@]} > 0 )); then
    printf '%s\n' "${pids[*]}"
    return 0
  fi
  return 1
}

is_protected_config() {
  local rel="$1"
  if [[ "$OVERWRITE_CONFIGS" -eq 1 ]]; then
    return 1
  fi
  if [[ "$KEEP_ALL_CONFIGS" -eq 1 && "$rel" == addons/rcbot2/config/* ]]; then
    return 0
  fi
  local p
  for p in "${PROTECTED_CONFIGS[@]}"; do
    if [[ "$rel" == "$p" ]]; then
      return 0
    fi
  done
  return 1
}

atomic_copy() {
  local src="$1" dst="$2"
  local dst_dir
  dst_dir="$(dirname "$dst")"
  mkdir -p "$dst_dir"
  local tmp="${dst}.rcbot2tmp.$$"
  cp -p "$src" "$tmp"
  mv -f "$tmp" "$dst"
}

run_hook() {
  local label="$1" cmd="$2"
  [[ -z "$cmd" ]] && return 0
  log_always "Running ${label}: ${cmd}"
  if ! bash -c "$cmd"; then
    log_err "${label} failed: ${cmd}"
    return 1
  fi
}

run_post_actions() {
  if [[ -n "$POST_CMD" ]]; then
    run_hook "post-cmd" "$POST_CMD"
  fi
  if [[ -n "$SYSTEMD_UNIT" ]]; then
    log_always "Restarting systemd unit: ${SYSTEMD_UNIT}"
    systemctl restart "$SYSTEMD_UNIT"
  fi
}

do_rollback() {
  local backups_root="${EMPIRES_DIR}/addons/rcbot2/.updater-backups"
  local state_file="${EMPIRES_DIR}/addons/rcbot2/.rcbot2-updater.state"

  if [[ ! -d "$backups_root" ]]; then
    log_err "No backups found in ${backups_root}."
    return 1
  fi

  local -a available=()
  while IFS= read -r d; do
    [[ -n "$d" ]] && available+=("$d")
  done < <(find "$backups_root" -mindepth 1 -maxdepth 1 -type d -printf '%f\n' | sort -r)

  if (( ${#available[@]} == 0 )); then
    log_err "No backups found in ${backups_root}."
    return 1
  fi

  if [[ "$ROLLBACK_TARGET" == "list" ]]; then
    log_always "Available backups in ${backups_root}:"
    local b meta
    for b in "${available[@]}"; do
      meta=""
      if [[ -f "${backups_root}/${b}/meta.txt" ]]; then
        meta=" ($(tr '\n' '; ' <"${backups_root}/${b}/meta.txt" | sed 's/; $//'))"
      fi
      printf '  %s%s\n' "$b" "$meta"
    done
    return 0
  fi

  local chosen="$ROLLBACK_TARGET"
  if [[ "$chosen" == "latest" ]]; then
    chosen="${available[0]}"
  fi

  local bdir="${backups_root}/${chosen}"
  if [[ ! -d "$bdir" ]]; then
    log_err "Backup '${chosen}' not found in ${backups_root}. Use '--rollback list' to see backups."
    return 1
  fi

  local running_pids=""
  if running_pids="$(detect_running_srcds "$EMPIRES_DIR")"; then
    if [[ "$ONLY_IF_STOPPED" -eq 1 ]]; then
      log_always "Server is running (PID ${running_pids}); skipping rollback due to --only-if-stopped."
      return 20
    fi
  fi

  run_hook "pre-cmd" "$PRE_CMD"

  log_always "Rolling back to backup ${chosen}..."
  local restored=0 removed=0
  if [[ -d "${bdir}/files" ]]; then
    local f rel
    while IFS= read -r -d '' f; do
      rel="${f#${bdir}/files/}"
      atomic_copy "$f" "${EMPIRES_DIR}/${rel}"
      restored=$((restored + 1))
    done < <(find "${bdir}/files" -type f -print0)
  fi

  if [[ -f "${bdir}/added.list" ]]; then
    local rel
    while IFS= read -r rel; do
      [[ -z "$rel" ]] && continue
      if [[ -f "${EMPIRES_DIR}/${rel}" ]]; then
        rm -f "${EMPIRES_DIR}/${rel}"
        removed=$((removed + 1))
      fi
    done <"${bdir}/added.list"
  fi

  if [[ -f "${bdir}/state.prev" ]]; then
    atomic_copy "${bdir}/state.prev" "$state_file"
  else
    rm -f "$state_file"
  fi

  log_always "Rollback complete: restored ${restored} file(s), removed ${removed} newly added file(s)."
  run_post_actions
  if [[ -n "$running_pids" && -z "$POST_CMD" && -z "$SYSTEMD_UNIT" ]]; then
    log_always "Server is currently running (PID ${running_pids}). Restart the server to load the restored binaries."
  fi
  return 0
}

prune_backups() {
  local backups_root="$1" keep="$2"
  [[ -d "$backups_root" ]] || return 0
  if (( keep <= 0 )); then
    return 0
  fi
  local -a dirs=()
  while IFS= read -r d; do
    [[ -n "$d" ]] && dirs+=("$d")
  done < <(find "$backups_root" -mindepth 1 -maxdepth 1 -type d -printf '%f\n' | sort -r)

  local i
  for (( i = keep; i < ${#dirs[@]}; i++ )); do
    rm -rf "${backups_root:?}/${dirs[i]}"
  done
}

# Parse command-line arguments.
while [[ $# -gt 0 ]]; do
  case "$1" in
    -d|--dir)
      [[ $# -ge 2 ]] || { log_err "Missing argument for $1"; exit 1; }
      EMPIRES_DIR="$2"; shift 2 ;;
    -t|--tag)
      [[ $# -ge 2 ]] || { log_err "Missing argument for $1"; exit 1; }
      TAG="$2"; shift 2 ;;
    --repo)
      [[ $# -ge 2 ]] || { log_err "Missing argument for $1"; exit 1; }
      REPO="$2"; shift 2 ;;
    --from-zip)
      [[ $# -ge 2 ]] || { log_err "Missing argument for $1"; exit 1; }
      FROM_ZIP="$2"; shift 2 ;;
    -c|--check)
      CHECK_ONLY=1; shift ;;
    -f|--force)
      FORCE=1; shift ;;
    -q|--quiet)
      QUIET=1; shift ;;
    --sourcemod)
      [[ $# -ge 2 ]] || { log_err "Missing argument for $1"; exit 1; }
      case "$2" in
        auto|yes|no) SOURCEMOD_MODE="$2" ;;
        *) log_err "Invalid --sourcemod mode '$2' (expected: auto, yes, or no)."; exit 1 ;;
      esac
      shift 2 ;;
    --keep-all-configs)
      KEEP_ALL_CONFIGS=1; shift ;;
    --overwrite-configs)
      OVERWRITE_CONFIGS=1; shift ;;
    --keep-backups)
      [[ $# -ge 2 && "$2" =~ ^[0-9]+$ ]] || { log_err "Invalid --keep-backups value."; exit 1; }
      KEEP_BACKUPS="$2"; shift 2 ;;
    --rollback)
      if [[ $# -ge 2 && ( "$2" == "list" || "$2" == "latest" || "$2" =~ ^[0-9]{8}-[0-9]{6}(-[0-9]+)?$ ) ]]; then
        ROLLBACK_TARGET="$2"; shift 2
      else
        ROLLBACK_TARGET="latest"; shift
      fi ;;
    --only-if-stopped)
      ONLY_IF_STOPPED=1; shift ;;
    --systemd)
      [[ $# -ge 2 ]] || { log_err "Missing argument for $1"; exit 1; }
      SYSTEMD_UNIT="$2"; shift 2 ;;
    --pre-cmd)
      [[ $# -ge 2 ]] || { log_err "Missing argument for $1"; exit 1; }
      PRE_CMD="$2"; shift 2 ;;
    --post-cmd)
      [[ $# -ge 2 ]] || { log_err "Missing argument for $1"; exit 1; }
      POST_CMD="$2"; shift 2 ;;
    --skip-glibc-check)
      SKIP_GLIBC_CHECK=1; shift ;;
    --allow-new-dir)
      ALLOW_NEW_DIR=1; shift ;;
    -h|--help)
      usage; exit 0 ;;
    -V|--version)
      printf 'update_rcbot2.sh %s\n' "$SCRIPT_VERSION"; exit 0 ;;
    --)
      shift
      if [[ $# -gt 0 ]]; then
        EMPIRES_DIR="$1"; shift
      fi ;;
    -*)
      log_err "Unknown option: $1 (try --help)"
      exit 1 ;;
    *)
      if [[ -z "$EMPIRES_DIR" ]]; then
        EMPIRES_DIR="$1"; shift
      else
        log_err "Unexpected extra argument: $1"
        exit 1
      fi ;;
  esac
done

if [[ -z "$EMPIRES_DIR" ]]; then
  log_err "Missing <empires-dir>. Run '$0 --help' for usage."
  exit 1
fi

if [[ ! -d "$EMPIRES_DIR" ]]; then
  if [[ "$ALLOW_NEW_DIR" -eq 1 ]]; then
    mkdir -p "$EMPIRES_DIR"
  else
    log_err "Directory does not exist: ${EMPIRES_DIR}"
    exit 1
  fi
fi

# Smart resolution if the user passed the dedicated server root instead of empires/.
if [[ ! -f "${EMPIRES_DIR}/gameinfo.txt" && -f "${EMPIRES_DIR}/empires/gameinfo.txt" ]]; then
  EMPIRES_DIR="${EMPIRES_DIR}/empires"
  log_info "Detected game directory at ${EMPIRES_DIR}"
fi

EMPIRES_DIR="$(cd "$EMPIRES_DIR" && pwd -P)"

if [[ "$ALLOW_NEW_DIR" -eq 0 && ! -f "${EMPIRES_DIR}/gameinfo.txt" && ! -d "${EMPIRES_DIR}/addons" ]]; then
  log_err "'${EMPIRES_DIR}' does not look like an Empires game directory (no gameinfo.txt or addons/)."
  log_err "Pass the 'empires/' folder (or use --allow-new-dir for a fresh staging folder)."
  exit 1
fi

if [[ ! -w "$EMPIRES_DIR" ]]; then
  log_err "Directory is not writable: ${EMPIRES_DIR}"
  exit 1
fi

# Acquire a non-blocking lock when modifying files so overlapping cron jobs cannot collide.
if [[ "$CHECK_ONLY" -eq 0 && "$ROLLBACK_TARGET" != "list" ]]; then
  mkdir -p "${EMPIRES_DIR}/addons/rcbot2"
  LOCK_FILE="${EMPIRES_DIR}/addons/rcbot2/.rcbot2-updater.lock"
  if have_cmd flock; then
    exec 9>"$LOCK_FILE"
    LOCK_FD=9
    if ! flock -n 9; then
      log_err "Another update_rcbot2.sh instance is already running for ${EMPIRES_DIR}."
      exit 1
    fi
  fi
fi

# Handle --rollback immediately.
if [[ -n "$ROLLBACK_TARGET" ]]; then
  do_rollback
  exit $?
fi

# Pre-flight glibc compatibility check.
check_glibc

STATE_FILE="${EMPIRES_DIR}/addons/rcbot2/.rcbot2-updater.state"
INSTALLED_SHA256="$(read_state_key "$STATE_FILE" "ASSET_SHA256")"
INSTALLED_COMMIT="$(read_state_key "$STATE_FILE" "RELEASE_COMMIT")"
INSTALLED_ASSET_ID="$(read_state_key "$STATE_FILE" "ASSET_ID")"
INSTALLED_ETAG="$(read_state_key "$STATE_FILE" "ASSET_ETAG")"
INSTALLED_UUID="$(read_state_key "$STATE_FILE" "ASSET_UUID")"
INSTALLED_TAG="$(read_state_key "$STATE_FILE" "TAG")"
INSTALLED_NAME="$(read_state_key "$STATE_FILE" "RELEASE_NAME")"

BINARIES_PRESENT=0
if [[ -f "${EMPIRES_DIR}/addons/rcbot2/bin/RCBot2Meta_i486.so" && -f "${EMPIRES_DIR}/addons/rcbot2/bin/rcbot.2.sdk2013.so" ]]; then
  BINARIES_PRESENT=1
fi

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/rcbot2-update.XXXXXX")"

REMOTE_NAME=""
REMOTE_COMMIT=""
REMOTE_PUBLISHED=""
REMOTE_ASSET_ID=""
REMOTE_ASSET_SIZE=""
REMOTE_SHA256=""
REMOTE_ETAG=""
REMOTE_UUID=""
DOWNLOAD_URL=""
ZIP_FILE="${TMP_DIR}/${ASSET_NAME}"

if [[ -n "$FROM_ZIP" ]]; then
  if [[ ! -f "$FROM_ZIP" ]]; then
    log_err "Local zip file not found: ${FROM_ZIP}"
    exit 1
  fi
  REMOTE_NAME="local:$(basename "$FROM_ZIP")"
  REMOTE_SHA256="$(compute_sha256 "$FROM_ZIP" || true)"
  cp "$FROM_ZIP" "$ZIP_FILE"
  TAG="local"
else
  API_URL="https://api.github.com/repos/${REPO}/releases/tags/${TAG}"
  DIRECT_URL="https://github.com/${REPO}/releases/download/${TAG}/${ASSET_NAME}"
  JSON_FILE="${TMP_DIR}/release.json"

  API_OK=0
  if http_download "$API_URL" "$JSON_FILE" "application/vnd.github+json" 2>/dev/null; then
    if parsed="$(parse_release_json "$JSON_FILE" "$ASSET_NAME")"; then
      IFS=$'\t' read -r REMOTE_NAME REMOTE_COMMIT REMOTE_PUBLISHED REMOTE_ASSET_ID REMOTE_ASSET_SIZE REMOTE_SHA256 DOWNLOAD_URL <<<"$parsed"
      [[ -z "$DOWNLOAD_URL" ]] && DOWNLOAD_URL="$DIRECT_URL"
      API_OK=1
    fi
  fi

  if [[ "$API_OK" -eq 0 ]]; then
    log_info "GitHub API unavailable or rate-limited; checking direct release headers instead."
    HEADERS_FILE="${TMP_DIR}/headers.txt"
    if ! http_head "$DIRECT_URL" "$HEADERS_FILE" 2>/dev/null; then
      log_err "Failed to query release '${TAG}' from ${REPO} (both API and direct URL failed)."
      exit 1
    fi
    DOWNLOAD_URL="$DIRECT_URL"
    REMOTE_NAME="${TAG}"
    REMOTE_ETAG="$(awk 'tolower($1) ~ /^etag:/ { sub(/^[^:]*:[ \t]*/, ""); gsub(/\r/, ""); sub(/[ \t]+$/, ""); v=$0 } END { print v }' "$HEADERS_FILE")"
    REMOTE_PUBLISHED="$(awk 'tolower($1) ~ /^last-modified:/ { sub(/^[^:]*:[ \t]*/, ""); gsub(/\r/, ""); sub(/[ \t]+$/, ""); v=$0 } END { print v }' "$HEADERS_FILE")"
    REMOTE_ASSET_SIZE="$(awk 'tolower($1) ~ /^content-length:/ { sub(/^[^:]*:[ \t]*/, ""); gsub(/\r/, ""); sub(/[ \t]+$/, ""); if ($0+0 > 0) v=$0 } END { print v }' "$HEADERS_FILE")"
    REMOTE_UUID="$(awk 'tolower($1) ~ /^location:/ {
      if (match($0, /[0-9a-fA-F]+-[0-9a-fA-F]+-[0-9a-fA-F]+-[0-9a-fA-F]+-[0-9a-fA-F]+/)) {
        v = substr($0, RSTART, RLENGTH)
      }
    } END { print v }' "$HEADERS_FILE")"
    if [[ -z "$REMOTE_ETAG" && -z "$REMOTE_UUID" && -z "$REMOTE_ASSET_SIZE" ]]; then
      log_err "Could not determine release identity from direct headers for ${DIRECT_URL}."
      exit 1
    fi
  fi
fi

# Determine whether we are already up to date.
UP_TO_DATE=0
if [[ "$FORCE" -eq 0 && "$BINARIES_PRESENT" -eq 1 && "$INSTALLED_TAG" == "$TAG" ]]; then
  if [[ -n "$REMOTE_SHA256" && -n "$INSTALLED_SHA256" && "$REMOTE_SHA256" == "$INSTALLED_SHA256" ]]; then
    UP_TO_DATE=1
  elif [[ -n "$REMOTE_ASSET_ID" && -n "$INSTALLED_ASSET_ID" && "$REMOTE_ASSET_ID" == "$INSTALLED_ASSET_ID" ]]; then
    UP_TO_DATE=1
  elif [[ -n "$REMOTE_COMMIT" && -n "$INSTALLED_COMMIT" && "$REMOTE_COMMIT" == "$INSTALLED_COMMIT" ]]; then
    UP_TO_DATE=1
  elif [[ -n "$REMOTE_UUID" && -n "$INSTALLED_UUID" && "$REMOTE_UUID" == "$INSTALLED_UUID" ]]; then
    UP_TO_DATE=1
  elif [[ -n "$REMOTE_ETAG" && -n "$INSTALLED_ETAG" && "$REMOTE_ETAG" == "$INSTALLED_ETAG" ]]; then
    UP_TO_DATE=1
  fi
fi

if [[ "$UP_TO_DATE" -eq 1 ]]; then
  log_info "Already up to date (${INSTALLED_NAME:-$TAG}, sha256=${INSTALLED_SHA256:0:12})."
  exit 0
fi

if [[ "$CHECK_ONLY" -eq 1 ]]; then
  if [[ "$BINARIES_PRESENT" -eq 0 ]]; then
    log_always "RCBot2 is not installed yet in ${EMPIRES_DIR}. Available: ${REMOTE_NAME:-$TAG} (${REMOTE_COMMIT:0:7})."
  else
    log_always "Update available: ${INSTALLED_NAME:-unknown} (${INSTALLED_COMMIT:0:7}) -> ${REMOTE_NAME:-$TAG} (${REMOTE_COMMIT:0:7})."
  fi
  exit 10
fi

# Check whether srcds_linux is currently running from this server directory.
RUNNING_PIDS=""
if RUNNING_PIDS="$(detect_running_srcds "$EMPIRES_DIR")"; then
  if [[ "$ONLY_IF_STOPPED" -eq 1 ]]; then
    log_always "Server is running (PID ${RUNNING_PIDS}); skipping update due to --only-if-stopped."
    exit 20
  fi
fi

# Warn if Metamod is not installed yet.
if [[ ! -d "${EMPIRES_DIR}/addons/metamod" ]]; then
  log_warn "Metamod:Source folder (${EMPIRES_DIR}/addons/metamod) not found. RCBot2 requires Metamod:Source 1.11, 1.12, or 2.0."
fi

# Download the release archive (unless --from-zip was given).
if [[ -z "$FROM_ZIP" ]]; then
  log_always "Downloading ${REMOTE_NAME:-$TAG} (${ASSET_NAME})..."
  if ! http_download "$DOWNLOAD_URL" "$ZIP_FILE"; then
    log_err "Download failed: ${DOWNLOAD_URL}"
    exit 1
  fi
fi

ACTUAL_SHA256="$(compute_sha256 "$ZIP_FILE" || true)"
if [[ -n "$REMOTE_SHA256" && -n "$ACTUAL_SHA256" && "$ACTUAL_SHA256" != "$REMOTE_SHA256" ]]; then
  log_err "SHA-256 mismatch! Expected ${REMOTE_SHA256}, got ${ACTUAL_SHA256}. Aborting without modifying server files."
  exit 1
fi
if [[ -n "$REMOTE_SHA256" && -n "$ACTUAL_SHA256" ]]; then
  log_info "SHA-256 verified (${ACTUAL_SHA256:0:16}...)."
fi

# Second-chance idempotency check (handles switching from API mode to HEAD fallback mode
# without restarting the server if the downloaded archive is identical to what is installed).
if [[ "$FORCE" -eq 0 && "$BINARIES_PRESENT" -eq 1 && "$INSTALLED_TAG" == "$TAG" && -n "$ACTUAL_SHA256" && "$ACTUAL_SHA256" == "$INSTALLED_SHA256" ]]; then
  STATE_TMP="${TMP_DIR}/state.refresh"
  {
    printf 'REPO=%s\n' "$REPO"
    printf 'TAG=%s\n' "$TAG"
    printf 'RELEASE_NAME=%s\n' "${INSTALLED_NAME:-${REMOTE_NAME:-$TAG}}"
    printf 'RELEASE_COMMIT=%s\n' "${INSTALLED_COMMIT:-$REMOTE_COMMIT}"
    printf 'RELEASE_PUBLISHED_AT=%s\n' "${REMOTE_PUBLISHED:-}"
    printf 'ASSET_NAME=%s\n' "$ASSET_NAME"
    printf 'ASSET_ID=%s\n' "${INSTALLED_ASSET_ID:-$REMOTE_ASSET_ID}"
    printf 'ASSET_SIZE=%s\n' "${REMOTE_ASSET_SIZE:-}"
    printf 'ASSET_SHA256=%s\n' "$ACTUAL_SHA256"
    printf 'ASSET_ETAG=%s\n' "${REMOTE_ETAG:-$INSTALLED_ETAG}"
    printf 'ASSET_UUID=%s\n' "${REMOTE_UUID:-$INSTALLED_UUID}"
    printf 'UPDATED_AT=%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
  } >"$STATE_TMP"
  atomic_copy "$STATE_TMP" "$STATE_FILE"
  log_info "Already up to date (${INSTALLED_NAME:-$TAG}, sha256=${ACTUAL_SHA256:0:12})."
  exit 0
fi

# Extract and validate archive into staging directory.
STAGE_DIR="${TMP_DIR}/stage"
mkdir -p "$STAGE_DIR"
validate_and_extract_zip "$ZIP_FILE" "$STAGE_DIR"

if [[ ! -f "${STAGE_DIR}/addons/rcbot2/bin/RCBot2Meta_i486.so" || ! -f "${STAGE_DIR}/addons/rcbot2/bin/rcbot.2.sdk2013.so" ]]; then
  log_err "Archive is missing expected Linux RCBot2 binaries under addons/rcbot2/bin/. Aborting."
  exit 1
fi

# Decide whether to install/update SourceMod files.
INSTALL_SM=0
case "$SOURCEMOD_MODE" in
  yes) INSTALL_SM=1 ;;
  no)  INSTALL_SM=0 ;;
  auto)
    if [[ -d "${EMPIRES_DIR}/addons/sourcemod" ]]; then
      INSTALL_SM=1
    else
      INSTALL_SM=0
    fi
    ;;
esac

# Run optional pre-hook right before modifying server files.
run_hook "pre-cmd" "$PRE_CMD"

# Prepare backup directory.
BACKUPS_ROOT="${EMPIRES_DIR}/addons/rcbot2/.updater-backups"
BACKUP_DIR=""
if (( KEEP_BACKUPS > 0 )); then
  BACKUP_ID="$(date -u +%Y%m%d-%H%M%S)"
  BACKUP_DIR="${BACKUPS_ROOT}/${BACKUP_ID}"
  if [[ -e "$BACKUP_DIR" ]]; then
    BACKUP_DIR="${BACKUP_DIR}-$$"
  fi
  mkdir -p "${BACKUP_DIR}/files"
  : >"${BACKUP_DIR}/added.list"
  if [[ -f "$STATE_FILE" ]]; then
    cp -p "$STATE_FILE" "${BACKUP_DIR}/state.prev"
  fi
  {
    printf 'from=%s (%s)\n' "${INSTALLED_NAME:-none}" "${INSTALLED_COMMIT:0:7}"
    printf 'to=%s (%s)\n' "${REMOTE_NAME:-$TAG}" "${REMOTE_COMMIT:0:7}"
    printf 'date_utc=%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
  } >"${BACKUP_DIR}/meta.txt"
fi

# Ensure empty runtime directories from the package exist without touching their contents.
mkdir -p \
  "${EMPIRES_DIR}/addons/metamod" \
  "${EMPIRES_DIR}/addons/rcbot2/aux_data" \
  "${EMPIRES_DIR}/addons/rcbot2/bin" \
  "${EMPIRES_DIR}/addons/rcbot2/config" \
  "${EMPIRES_DIR}/addons/rcbot2/profiles" \
  "${EMPIRES_DIR}/addons/rcbot2/waypoints"

UPDATED_COUNT=0
ADDED_COUNT=0
PRESERVED_COUNT=0
DEFAULT_NOTES=()

while IFS= read -r -d '' src_file; do
  rel="${src_file#${STAGE_DIR}/}"

  # Filter SourceMod files based on --sourcemod mode.
  if [[ "$rel" == addons/sourcemod/* && "$INSTALL_SM" -eq 0 ]]; then
    continue
  fi

  dst_file="${EMPIRES_DIR}/${rel}"

  if [[ -f "$dst_file" ]]; then
    # Skip identical files without unnecessary churn.
    if cmp -s "$src_file" "$dst_file"; then
      continue
    fi

    if is_protected_config "$rel"; then
      PRESERVED_COUNT=$((PRESERVED_COUNT + 1))
      default_copy="${dst_file}.default"
      if [[ ! -f "$default_copy" ]] || ! cmp -s "$src_file" "$default_copy"; then
        atomic_copy "$src_file" "$default_copy"
        DEFAULT_NOTES+=("${rel} -> new defaults saved to ${rel}.default")
      fi
      continue
    fi

    # Back up existing file before replacing it.
    if [[ -n "$BACKUP_DIR" ]]; then
      mkdir -p "$(dirname "${BACKUP_DIR}/files/${rel}")"
      cp -p "$dst_file" "${BACKUP_DIR}/files/${rel}"
    fi
    atomic_copy "$src_file" "$dst_file"
    UPDATED_COUNT=$((UPDATED_COUNT + 1))
  else
    atomic_copy "$src_file" "$dst_file"
    if [[ -n "$BACKUP_DIR" ]]; then
      printf '%s\n' "$rel" >>"${BACKUP_DIR}/added.list"
    fi
    ADDED_COUNT=$((ADDED_COUNT + 1))
  fi
done < <(find "${STAGE_DIR}/addons" -type f -print0 | sort -z)

# Record new updater state atomically.
STATE_TMP="${TMP_DIR}/state.new"
{
  printf 'REPO=%s\n' "$REPO"
  printf 'TAG=%s\n' "$TAG"
  printf 'RELEASE_NAME=%s\n' "${REMOTE_NAME:-$TAG}"
  printf 'RELEASE_COMMIT=%s\n' "${REMOTE_COMMIT:-}"
  printf 'RELEASE_PUBLISHED_AT=%s\n' "${REMOTE_PUBLISHED:-}"
  printf 'ASSET_NAME=%s\n' "$ASSET_NAME"
  printf 'ASSET_ID=%s\n' "${REMOTE_ASSET_ID:-}"
  printf 'ASSET_SIZE=%s\n' "${REMOTE_ASSET_SIZE:-}"
  printf 'ASSET_SHA256=%s\n' "${ACTUAL_SHA256:-$REMOTE_SHA256}"
  printf 'ASSET_ETAG=%s\n' "${REMOTE_ETAG:-}"
  printf 'ASSET_UUID=%s\n' "${REMOTE_UUID:-}"
  printf 'SOURCEMOD_INSTALLED=%s\n' "$INSTALL_SM"
  printf 'UPDATED_AT=%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
} >"$STATE_TMP"
atomic_copy "$STATE_TMP" "$STATE_FILE"

if [[ -n "$BACKUP_DIR" ]]; then
  prune_backups "$BACKUPS_ROOT" "$KEEP_BACKUPS"
fi

log_always "Updated RCBot2-Empires to ${REMOTE_NAME:-$TAG} (${UPDATED_COUNT} replaced, ${ADDED_COUNT} added, ${PRESERVED_COUNT} configs preserved)."
if [[ "$INSTALL_SM" -eq 0 && "$SOURCEMOD_MODE" == "auto" ]]; then
  log_info "SourceMod not detected — skipped addons/sourcemod/ (use --sourcemod yes to install anyway)."
fi
if (( ${#DEFAULT_NOTES[@]} > 0 )); then
  local_note=""
  for local_note in "${DEFAULT_NOTES[@]}"; do
    log_always "Config preserved: ${local_note}"
  done
fi
if [[ -n "$BACKUP_DIR" ]]; then
  log_info "Backup saved to ${BACKUP_DIR} (undo with: $0 --rollback \"${EMPIRES_DIR}\")."
fi

run_post_actions

if [[ -n "$RUNNING_PIDS" && -z "$POST_CMD" && -z "$SYSTEMD_UNIT" ]]; then
  log_always "Server is currently running (PID ${RUNNING_PIDS}). Restart the server to load the new RCBot2 binaries."
fi
