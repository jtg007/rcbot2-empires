#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
BIN="$(mktemp "${TMPDIR:-/tmp}/rcbot2-commander-vote-test.XXXXXX")"
trap 'rm -f "$BIN"' EXIT
g++ -std=c++17 -O2 -Wall -Wextra -Werror \
  -I"$ROOT/utils/RCBot2_meta" \
  "$ROOT/utils/RCBot2_meta/bot_empires_commander_vote_test.cpp" \
  -o "$BIN"
"$BIN"
