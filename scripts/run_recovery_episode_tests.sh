#!/usr/bin/env bash
set -euo pipefail

repo_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
CXX_BIN="${CXX:-c++}"
build_dir="$(mktemp -d "${TMPDIR:-/tmp}/rcbot2-recovery-episode-tests.XXXXXX")"
binary="${build_dir}/bot_recovery_episode_test"
active_binary="${build_dir}/bot_recovery_episode_active_test"

cleanup() {
	rm -rf "$build_dir"
}
trap cleanup EXIT

"$CXX_BIN" -std=c++17 -Wall -Wextra -Werror -pedantic -I"$repo_dir/utils/RCBot2_meta" \
	"$repo_dir/utils/RCBot2_meta/bot_recovery_episode_test.cpp" \
	-o "$binary"
"$binary"
"$CXX_BIN" -std=c++17 -Wall -Wextra -Werror -pedantic -I"$repo_dir/utils/RCBot2_meta" \
	"$repo_dir/utils/RCBot2_meta/bot_recovery_episode_active_test.cpp" \
	-o "$active_binary"
"$active_binary"
