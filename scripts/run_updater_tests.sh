#!/usr/bin/env bash
# Offline (+ optional live) self-test suite for scripts/update_rcbot2.sh.
# Runs offline by default (included in scripts/run_unit_tests.sh and CI).
# Pass --live or set UPDATER_TEST_LIVE=1 to also run the live GitHub --check probe.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
UPDATER="${SCRIPT_DIR}/update_rcbot2.sh"
RUN_LIVE="${UPDATER_TEST_LIVE:-0}"
[[ "${1:-}" == "--live" ]] && RUN_LIVE=1

PASS=0
FAIL=0

assert_eq() {
  local label="$1" expected="$2" actual="$3"
  if [[ "$expected" == "$actual" ]]; then
    printf '  PASS: %s\n' "$label"
    PASS=$((PASS + 1))
  else
    printf '  FAIL: %s (expected=%q, actual=%q)\n' "$label" "$expected" "$actual" >&2
    FAIL=$((FAIL + 1))
  fi
}

assert_file_contains() {
  local label="$1" file="$2" needle="$3"
  if [[ -f "$file" ]] && grep -qF "$needle" "$file"; then
    printf '  PASS: %s\n' "$label"
    PASS=$((PASS + 1))
  else
    printf '  FAIL: %s (file %s missing %q)\n' "$label" "$file" "$needle" >&2
    FAIL=$((FAIL + 1))
  fi
}

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

make_mock_zip() {
  local out_zip="$1" ver="$2" extra_file="${3:-}"
  python3 - "$out_zip" "$ver" "$extra_file" <<'PY'
import sys, zipfile
out_zip, ver, extra = sys.argv[1], sys.argv[2], sys.argv[3]
with zipfile.ZipFile(out_zip, "w", zipfile.ZIP_DEFLATED) as zf:
    zf.writestr("addons/metamod/rcbot2.vdf", f'"Metamod Plugin" {{ "ver" "{ver}" }}\n')
    zf.writestr("addons/rcbot2/bin/RCBot2Meta_i486.so", f"META_BIN_{ver}\n")
    zf.writestr("addons/rcbot2/bin/rcbot.2.sdk2013.so", f"CORE_BIN_{ver}\n")
    zf.writestr("addons/rcbot2/config/config.ini", f"# upstream config {ver}\nrcbot_bots_enabled 1\n")
    zf.writestr("addons/rcbot2/config/bot_quota.ini", f'# upstream quota {ver}\nHumans "1" => Bots "9"\n')
    zf.writestr("addons/rcbot2/config/accessclients.ini", f"# access {ver}\n")
    zf.writestr("addons/rcbot2/config/weapons.ini", f"# weapons table {ver}\n")
    zf.writestr("addons/sourcemod/plugins/rcbot2_empires.smx", f"SMX_{ver}\n")
    zf.writestr("addons/sourcemod/scripting/rcbot2_empires.sp", f"// sp {ver}\n")
    zf.writestr("addons/sourcemod/scripting/include/rcbot2.inc", f"// inc {ver}\n")
    if extra:
        zf.writestr(extra, f"EXTRA_{ver}\n")
PY
}

echo "=== 1. Syntax check ==="
bash -n "$UPDATER"
assert_eq "bash -n clean" "0" "$?"

echo "=== 2. First install (without SourceMod, passing parent dir) ==="
SRV_PARENT="${WORK}/srv1"
SRV="${SRV_PARENT}/empires"
mkdir -p "${SRV}/addons/metamod" "${SRV}/maps" "${SRV}/cfg/sourcemod"
touch "${SRV}/gameinfo.txt"
printf 'NAVDATA\n' >"${SRV}/maps/emp_crossroads.nav"
printf 'custom_sm_cfg 1\n' >"${SRV}/cfg/sourcemod/rcbot2_empires.cfg"

ZIP_V1="${WORK}/v1.zip"
ZIP_V2="${WORK}/v2.zip"
make_mock_zip "$ZIP_V1" "v1"
make_mock_zip "$ZIP_V2" "v2" "addons/rcbot2/bin/extra_v2.so"

"$UPDATER" --from-zip "$ZIP_V1" "$SRV_PARENT" >/dev/null
assert_file_contains "v1 core binary installed" "${SRV}/addons/rcbot2/bin/rcbot.2.sdk2013.so" "CORE_BIN_v1"
assert_file_contains "v1 config.ini installed on fresh install" "${SRV}/addons/rcbot2/config/config.ini" "upstream config v1"
assert_eq "SourceMod auto-skipped when addons/sourcemod missing" "0" "$( [[ -e "${SRV}/addons/sourcemod" ]] && echo 1 || echo 0 )"
assert_file_contains "navmesh untouched" "${SRV}/maps/emp_crossroads.nav" "NAVDATA"

echo "=== 3. Idempotent re-run + --quiet + --check ==="
HOOK_LOG="${WORK}/hooks.log"
QUIET_OUT="$("$UPDATER" --quiet --pre-cmd "echo PRE >> '$HOOK_LOG'" --post-cmd "echo POST >> '$HOOK_LOG'" --from-zip "$ZIP_V1" "$SRV")"
assert_eq "quiet mode produces no output when up to date" "" "$QUIET_OUT"
assert_eq "hooks do not fire when up to date" "0" "$( [[ -f "$HOOK_LOG" ]] && echo 1 || echo 0 )"

rc=0; "$UPDATER" --check --from-zip "$ZIP_V1" "$SRV" >/dev/null || rc=$?
assert_eq "--check returns 0 when up to date" "0" "$rc"

rc=0; "$UPDATER" --check --from-zip "$ZIP_V2" "$SRV" >/dev/null || rc=$?
assert_eq "--check returns 10 when update available" "10" "$rc"

echo "=== 4. Owner config protection + SourceMod auto-detect + hooks on v2 ==="
printf 'rcbot_bots_enabled 0\n# my custom server setting\n' >"${SRV}/addons/rcbot2/config/config.ini"
printf 'Humans "1" => Bots "5"\n' >"${SRV}/addons/rcbot2/config/bot_quota.ini"
mkdir -p "${SRV}/addons/sourcemod/plugins"

"$UPDATER" --pre-cmd "echo PRE >> '$HOOK_LOG'" --post-cmd "echo POST >> '$HOOK_LOG'" --from-zip "$ZIP_V2" "$SRV" >/dev/null
assert_file_contains "v2 core binary updated" "${SRV}/addons/rcbot2/bin/rcbot.2.sdk2013.so" "CORE_BIN_v2"
assert_file_contains "v2 weapons.ini updated" "${SRV}/addons/rcbot2/config/weapons.ini" "weapons table v2"
assert_file_contains "v2 extra file added" "${SRV}/addons/rcbot2/bin/extra_v2.so" "EXTRA_v2"
assert_file_contains "owner config.ini preserved" "${SRV}/addons/rcbot2/config/config.ini" "my custom server setting"
assert_file_contains "new defaults written to config.ini.default" "${SRV}/addons/rcbot2/config/config.ini.default" "upstream config v2"
assert_file_contains "owner bot_quota.ini preserved" "${SRV}/addons/rcbot2/config/bot_quota.ini" 'Bots "5"'
assert_file_contains "SourceMod .smx installed once addons/sourcemod exists" "${SRV}/addons/sourcemod/plugins/rcbot2_empires.smx" "SMX_v2"
assert_file_contains "SourceMod cfg untouched" "${SRV}/cfg/sourcemod/rcbot2_empires.cfg" "custom_sm_cfg 1"
assert_file_contains "pre/post hooks executed on update" "$HOOK_LOG" "POST"

echo "=== 5. Rollback to v1 ==="
"$UPDATER" --rollback list "$SRV" >/dev/null
assert_eq "--rollback list succeeds" "0" "$?"
"$UPDATER" --rollback "$SRV" >/dev/null
assert_file_contains "rollback restored v1 core binary" "${SRV}/addons/rcbot2/bin/rcbot.2.sdk2013.so" "CORE_BIN_v1"
assert_file_contains "rollback restored v1 weapons.ini" "${SRV}/addons/rcbot2/config/weapons.ini" "weapons table v1"
assert_eq "rollback removed newly added v2 file" "0" "$( [[ -e "${SRV}/addons/rcbot2/bin/extra_v2.so" ]] && echo 1 || echo 0 )"
assert_file_contains "rollback kept owner config.ini" "${SRV}/addons/rcbot2/config/config.ini" "my custom server setting"

echo "=== 6. Zip-slip, symlink, corrupt & wrong-platform archive protection ==="
EVIL_ZIP="${WORK}/evil.zip"
SYM_ZIP="${WORK}/sym.zip"
WIN_ZIP="${WORK}/win.zip"
CORRUPT_ZIP="${WORK}/corrupt.zip"
python3 - "$EVIL_ZIP" "$SYM_ZIP" "$WIN_ZIP" <<'PY'
import stat, sys, zipfile
with zipfile.ZipFile(sys.argv[1], "w") as zf:
    zf.writestr("addons/../../pwned.txt", "bad\n")
with zipfile.ZipFile(sys.argv[2], "w") as zf:
    zf.writestr("addons/rcbot2/bin/RCBot2Meta_i486.so", "x\n")
    zf.writestr("addons/rcbot2/bin/rcbot.2.sdk2013.so", "y\n")
    zi = zipfile.ZipInfo("addons/rcbot2/evil_link")
    zi.create_system = 3
    zi.external_attr = (stat.S_IFLNK | 0o777) << 16
    zf.writestr(zi, "/etc/passwd")
with zipfile.ZipFile(sys.argv[3], "w") as zf:
    zf.writestr("addons/rcbot2/bin/RCBot2Meta.dll", "dll\n")
    zf.writestr("addons/rcbot2/bin/rcbot.2.sdk2013.dll", "dll\n")
PY
printf 'not a zip archive\n' >"$CORRUPT_ZIP"

rc=0; "$UPDATER" --from-zip "$EVIL_ZIP" "$SRV" >/dev/null 2>&1 || rc=$?
assert_eq "zip-slip archive rejected" "1" "$rc"
assert_eq "escaped file not created" "0" "$( [[ -e "${SRV}/../pwned.txt" ]] && echo 1 || echo 0 )"

rc=0; "$UPDATER" --from-zip "$SYM_ZIP" "$SRV" >/dev/null 2>&1 || rc=$?
assert_eq "symlink archive rejected" "1" "$rc"

rc=0; "$UPDATER" --from-zip "$CORRUPT_ZIP" "$SRV" >/dev/null 2>&1 || rc=$?
assert_eq "corrupt archive rejected" "1" "$rc"

rc=0; "$UPDATER" --from-zip "$WIN_ZIP" "$SRV" >/dev/null 2>&1 || rc=$?
assert_eq "wrong-platform (Windows) archive rejected" "1" "$rc"

echo "=== 7. Pure-awk JSON parser fallback (pretty, compact & hostile JSON) ==="
SAMPLE_JSON="${WORK}/sample_release.json"
COMPACT_JSON="${WORK}/compact_release.json"
HOSTILE_JSON="${WORK}/hostile_release.json"
cat >"$SAMPLE_JSON" <<'JSON'
{
  "url": "https://api.github.com/repos/jtg007/rcbot2-empires/releases/474430502",
  "id": 474430502,
  "author": {
    "login": "github-actions[bot]",
    "id": 41898282,
    "name": "wrong-author-name"
  },
  "tag_name": "latest",
  "target_commitish": "5f03fa3137efeb2228376a4251f869cdcc61cd39",
  "name": "Latest build (main, 5f03fa3)",
  "published_at": "2026-12-08T22:43:45Z",
  "assets": [
    {
      "id": 852636956,
      "name": "rcbot2-empires-linux-x86.zip",
      "uploader": {
        "login": "github-actions[bot]",
        "id": 41898282
      },
      "size": 3676838,
      "digest": "sha256:4731337565b3798195897bbce7744a19bad664220f4b2ae73b8612a344b2ca39",
      "browser_download_url": "https://github.com/jtg007/rcbot2-empires/releases/download/latest/rcbot2-empires-linux-x86.zip"
    },
    {
      "id": 852636957,
      "name": "rcbot2-empires-windows-x86.zip",
      "uploader": {
        "login": "github-actions[bot]",
        "id": 41898282
      },
      "size": 2189460,
      "digest": "sha256:3a60f01ebb4cbbffeb97912da31376cdeee39e427037eb7415c7b2687b280eb7",
      "browser_download_url": "https://github.com/jtg007/rcbot2-empires/releases/download/latest/rcbot2-empires-windows-x86.zip"
    },
    {
      "id": 852636958,
      "name": "update_rcbot2.sh",
      "uploader": {
        "login": "github-actions[bot]",
        "id": 41898282
      },
      "size": 19500,
      "digest": "sha256:1111111111111111111111111111111111111111111111111111111111111111",
      "browser_download_url": "https://github.com/jtg007/rcbot2-empires/releases/download/latest/update_rcbot2.sh"
    },
    {
      "id": 852636959,
      "name": "update_rcbot2.ps1",
      "uploader": {
        "login": "github-actions[bot]",
        "id": 41898282
      },
      "size": 16500,
      "digest": "sha256:2222222222222222222222222222222222222222222222222222222222222222",
      "browser_download_url": "https://github.com/jtg007/rcbot2-empires/releases/download/latest/update_rcbot2.ps1"
    }
  ],
  "body": "Some { release } notes"
}
JSON

python3 - "$SAMPLE_JSON" "$COMPACT_JSON" "$HOSTILE_JSON" <<'PY'
import json, sys
with open(sys.argv[1], "r", encoding="utf-8") as fh:
    data = json.load(fh)
with open(sys.argv[2], "w", encoding="utf-8") as fh:
    json.dump(data, fh, separators=(",", ":"))
hostile = {
    "tag_name": "v2.0.0",
    "name": "",
    "target_commitish": "deadbeef1234567890",
    "published_at": "2026-12-09T12:00:00Z",
    "author": {"id": 999, "name": "spoofed-author"},
    "body": 'Code: Where-Object { $_.name -eq "foo" } ${DIR} unbalanced {{{ ]]] "assets":[{"name":"fake"}]',
    "assets": [
        {
            "id": 100,
            "name": "update_rcbot2.sh",
            "uploader": {"id": 888, "name": "rcbot2-empires-linux-x86.zip"},
            "size": 1234,
            "digest": None,
            "browser_download_url": "https://example.invalid/update_rcbot2.sh",
        },
        {
            "id": 200,
            "name": "rcbot2-empires-linux-x86.zip",
            "uploader": {"id": 777, "size": 999999},
            "size": 555666,
            "digest": "SHA256:AABBCCDD00112233445566778899AABBCCDD00112233445566778899AABBCCDD",
            "browser_download_url": "https://example.invalid/rcbot2-empires-linux-x86.zip",
        },
    ],
}
with open(sys.argv[3], "w", encoding="utf-8") as fh:
    json.dump(hostile, fh, separators=(",", ":"))
PY

for pair in "pretty:$SAMPLE_JSON" "compact:$COMPACT_JSON" "hostile-compact:$HOSTILE_JSON"; do
  label="${pair%%:*}"
  jfile="${pair#*:}"
  PY_OUT="$(bash -c 'source <(sed -n "/^have_cmd()/,/^validate_and_extract_zip()/p" "$1" | sed "\$d"); parse_release_json "$2" "rcbot2-empires-linux-x86.zip"' _ "$UPDATER" "$jfile")"
  AWK_OUT="$(bash -c 'source <(sed -n "/^have_cmd()/,/^validate_and_extract_zip()/p" "$1" | sed "\$d"); have_cmd() { [[ "$1" != "python3" ]] && command -v "$1" >/dev/null 2>&1; }; parse_release_json "$2" "rcbot2-empires-linux-x86.zip"' _ "$UPDATER" "$jfile")"
  assert_eq "awk fallback matches python3 (${label} JSON)" "$PY_OUT" "$AWK_OUT"
done

echo "=== 8. Config modes, spaces in path, SourceMod flags, backup pruning & lock ==="
SPACE_SRV="${WORK}/my empires server/empires"
mkdir -p "${SPACE_SRV}/addons/metamod"
touch "${SPACE_SRV}/gameinfo.txt"
ZIP_V3="${WORK}/v3.zip"
make_mock_zip "$ZIP_V3" "v3"

"$UPDATER" --sourcemod yes --keep-backups 2 --from-zip "$ZIP_V1" "$SPACE_SRV" >/dev/null
assert_file_contains "spaces-in-path + --sourcemod yes installs smx" "${SPACE_SRV}/addons/sourcemod/plugins/rcbot2_empires.smx" "SMX_v1"

printf '# custom weapons\n' >"${SPACE_SRV}/addons/rcbot2/config/weapons.ini"
"$UPDATER" --keep-all-configs --sourcemod no --keep-backups 2 --from-zip "$ZIP_V2" "$SPACE_SRV" >/dev/null
assert_file_contains "--keep-all-configs preserves weapons.ini" "${SPACE_SRV}/addons/rcbot2/config/weapons.ini" "custom weapons"
assert_file_contains "--keep-all-configs writes weapons.ini.default" "${SPACE_SRV}/addons/rcbot2/config/weapons.ini.default" "weapons table v2"
assert_file_contains "--sourcemod no leaves smx untouched" "${SPACE_SRV}/addons/sourcemod/plugins/rcbot2_empires.smx" "SMX_v1"

printf '# owner cfg\n' >"${SPACE_SRV}/addons/rcbot2/config/config.ini"
"$UPDATER" --overwrite-configs --keep-backups 2 --from-zip "$ZIP_V3" "$SPACE_SRV" >/dev/null
assert_file_contains "--overwrite-configs replaces config.ini" "${SPACE_SRV}/addons/rcbot2/config/config.ini" "upstream config v3"

BACKUP_COUNT="$(find "${SPACE_SRV}/addons/rcbot2/.updater-backups" -mindepth 1 -maxdepth 1 -type d | wc -l)"
assert_eq "--keep-backups 2 prunes older backups" "2" "$BACKUP_COUNT"

FRESH_STAGE="${WORK}/fresh_stage"
rc=0; "$UPDATER" --from-zip "$ZIP_V1" "$FRESH_STAGE" >/dev/null 2>&1 || rc=$?
assert_eq "non-existent dir rejected without --allow-new-dir" "1" "$rc"
"$UPDATER" --allow-new-dir --keep-backups 0 --from-zip "$ZIP_V1" "$FRESH_STAGE" >/dev/null 2>&1
assert_eq "--allow-new-dir + --keep-backups 0 creates no backup dir" "0" "$( [[ -e "${FRESH_STAGE}/addons/rcbot2/.updater-backups" ]] && echo 1 || echo 0 )"

echo "=== 9. Windows PowerShell updater static parity & syntax check ==="
PS1_UPDATER="${SCRIPT_DIR}/update_rcbot2.ps1"
python3 - "$UPDATER" "$PS1_UPDATER" <<'PY'
import re, sys
sh = open(sys.argv[1], "r", encoding="utf-8").read()
ps = open(sys.argv[2], "r", encoding="utf-8").read()

ps_no_blk = re.sub(r'<#.*?#>', '', ps, flags=re.S)
tokens, i, n = [], 0, len(ps_no_blk)
in_sq = in_dq = False
while i < n:
    ch = ps_no_blk[i]
    if in_sq:
        if ch == "'":
            if i + 1 < n and ps_no_blk[i + 1] == "'":
                i += 2; continue
            in_sq = False
        i += 1; continue
    if in_dq:
        if ch == '`':
            i += 2; continue
        if ch == '"':
            in_dq = False
        i += 1; continue
    if ch == '#':
        while i < n and ps_no_blk[i] != '\n':
            i += 1
        continue
    if ch == "'":
        in_sq = True; i += 1; continue
    if ch == '"':
        in_dq = True; i += 1; continue
    if ch in '()[]{}':
        tokens.append(ch)
    i += 1
assert not in_sq and not in_dq, "Unclosed quote in update_rcbot2.ps1"
stack, pairs = [], {')': '(', ']': '[', '}': '{'}
for ch in tokens:
    if ch in '([{':
        stack.append(ch)
    else:
        assert stack and stack[-1] == pairs[ch], f"Mismatched {ch} in update_rcbot2.ps1"
        stack.pop()
assert not stack, f"Unclosed delimiters in update_rcbot2.ps1: {stack}"

sh_prot = re.findall(r'"(addons/[^"]+)"', sh.split("PROTECTED_CONFIGS=(")[1].split(")")[0])
ps_prot = re.findall(r'"(addons/[^"]+)"', ps.split("$ProtectedConfigs = @(")[1].split(")")[0])
assert sh_prot == ps_prot, f"Protected config drift: {sh_prot} != {ps_prot}"
assert '$AssetName = "rcbot2-empires-windows-x86.zip"' in ps
assert '"jtg007/rcbot2-empires"' in ps
# Guard against non-ASCII body chars that break OEM codepages on Windows PS 5.1
body = ps.lstrip("\ufeff")
bad_chars = [c for c in body if ord(c) > 127]
assert not bad_chars, f"Non-ASCII chars in update_rcbot2.ps1: {bad_chars[:5]}"
PY
assert_eq "update_rcbot2.ps1 static balance, ASCII-safe & config parity" "0" "$?"

if [[ "$RUN_LIVE" == "1" ]]; then
  echo "=== 10. Live read-only --check against GitHub jtg007/rcbot2-empires ==="
  LIVE_SRV="${WORK}/live_empires"
  mkdir -p "${LIVE_SRV}/addons/metamod"
  touch "${LIVE_SRV}/gameinfo.txt"
  rc=0; LIVE_OUT="$("$UPDATER" --check "$LIVE_SRV" 2>&1)" || rc=$?
  assert_eq "live GitHub --check detects update available (exit 10)" "10" "$rc"
  printf '  INFO: %s\n' "$LIVE_OUT"
fi

echo ""
printf 'Summary: %d passed, %d failed\n' "$PASS" "$FAIL"
(( FAIL == 0 ))
