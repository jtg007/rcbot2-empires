#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$(mktemp /tmp/bot_empires_vehicle_clearance_test.XXXXXX)"
trap 'rm -f "$OUT"' EXIT

g++ -std=c++17 -Wall -Wextra -Werror \
	-I"$ROOT/utils/RCBot2_meta" \
	"$ROOT/utils/RCBot2_meta/bot_empires_vehicle_clearance_test.cpp" \
	-o "$OUT"
"$OUT"
