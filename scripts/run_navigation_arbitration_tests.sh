#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
CXX_BIN="${CXX:-c++}"
TEMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/rcbot2-nav-arbitration-tests.XXXXXX")"
TEST_BINARY="$TEMP_DIR/bot_navigation_arbitration_test"

cleanup() {
	rm -rf "$TEMP_DIR"
}
trap cleanup EXIT

"$CXX_BIN" \
	-std=c++17 \
	-Wall \
	-Wextra \
	-Werror \
	-pedantic \
	-I"$ROOT_DIR/scripts/test_stubs" \
	-I"$ROOT_DIR/utils/RCBot2_meta" \
	"$ROOT_DIR/utils/RCBot2_meta/bot_navigation_attempt.cpp" \
	"$ROOT_DIR/utils/RCBot2_meta/bot_navigation_arbitration.cpp" \
	"$ROOT_DIR/utils/RCBot2_meta/bot_navigation_arbitration_test.cpp" \
	-o "$TEST_BINARY"

"$TEST_BINARY"
