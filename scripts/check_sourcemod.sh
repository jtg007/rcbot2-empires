#!/usr/bin/env bash
# Compiles scripting/rcbot2_empires.sp with SourceMod's spcomp64/spcomp to catch
# syntax/include regressions locally and in CI.
#
# Usage: scripts/check_sourcemod.sh [--require] [--out OUTPUT.smx]
#   --require      exit 1 if spcomp is not found (default: print SKIP and exit 0)
#   --out PATH     write compiled .smx to PATH instead of a temporary file
#   SPCOMP=...     explicit path to spcomp64 / spcomp binary
#   SM_INCLUDE_DIR explicit path to SourceMod scripting/include directory
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
cd "$ROOT"

REQUIRE=0
OUT_PATH=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --require)
      REQUIRE=1
      shift
      ;;
    --out)
      [[ $# -ge 2 ]] || { echo "Usage: $0 [--require] [--out OUTPUT.smx]" >&2; exit 2; }
      OUT_PATH="$2"
      shift 2
      ;;
    *)
      echo "Usage: $0 [--require] [--out OUTPUT.smx]" >&2
      exit 2
      ;;
  esac
done

if [[ -z "${EMPIRES_TEST_SERVER:-}" && -f "$ROOT/scripts/dev.local" ]]; then
  # shellcheck disable=SC1091
  source "$ROOT/scripts/dev.local"
fi

resolve_spcomp() {
  if [[ -n "${SPCOMP:-}" ]]; then
    [[ -x "$SPCOMP" ]] && { printf '%s\n' "$SPCOMP"; return 0; }
    return 1
  fi
  local cand
  if [[ -n "${EMPIRES_TEST_SERVER:-}" ]]; then
    for cand in \
      "$EMPIRES_TEST_SERVER/empires/addons/sourcemod/scripting/spcomp64" \
      "$EMPIRES_TEST_SERVER/empires/addons/sourcemod/scripting/spcomp"; do
      if [[ -x "$cand" ]]; then
        printf '%s\n' "$cand"
        return 0
      fi
    done
  fi
  for cand in spcomp64 spcomp; do
    if command -v "$cand" >/dev/null 2>&1; then
      command -v "$cand"
      return 0
    fi
  done
  return 1
}

SPCOMP_BIN="$(resolve_spcomp || true)"
if [[ -z "$SPCOMP_BIN" ]]; then
  if (( REQUIRE )); then
    echo "FAIL check_sourcemod: spcomp64/spcomp not found" >&2
    exit 1
  fi
  echo "SKIP check_sourcemod: spcomp64/spcomp not found"
  exit 0
fi

SM_INC="${SM_INCLUDE_DIR:-$(dirname "$SPCOMP_BIN")/include}"
if [[ ! -d "$SM_INC" ]]; then
  echo "FAIL check_sourcemod: SourceMod include dir missing: $SM_INC" >&2
  exit 1
fi

TMP_DIR=""
if [[ -z "$OUT_PATH" ]]; then
  TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/rcbot2-sm-check.XXXXXX")"
  trap 'rm -rf "$TMP_DIR"' EXIT
  OUT_PATH="$TMP_DIR/rcbot2_empires.smx"
else
  mkdir -p "$(dirname "$OUT_PATH")"
fi

"$SPCOMP_BIN" \
  -i"$SM_INC" \
  -i"$ROOT/scripting/include" \
  "$ROOT/scripting/rcbot2_empires.sp" \
  -o"$OUT_PATH"

echo "PASS check_sourcemod: $ROOT/scripting/rcbot2_empires.sp ($SPCOMP_BIN)"
