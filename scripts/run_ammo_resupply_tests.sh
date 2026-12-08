#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$(mktemp /tmp/bot_empires_ammo_resupply_test.XXXXXX)"
trap 'rm -f "$OUT"' EXIT
g++ -std=c++17 -O2 -Wall -Wextra -Werror \
  "$ROOT/utils/RCBot2_meta/bot_empires_ammo_resupply_test.cpp" \
  -o "$OUT"
"$OUT"
