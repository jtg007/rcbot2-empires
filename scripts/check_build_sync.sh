#!/usr/bin/env bash
# Verifies that C++/header build inputs match the last verified dev_build.sh
# output and pass MSVC-macro hygiene checks. If any build input changed since
# the last verified build (e.g. an accidental editor save after DEV_SKIP_BUILD=1),
# automatically runs an incremental build against the exact target tree and fails
# on any compile error or undefined Empires/NavMesh symbol.
#
# Usage:
#   scripts/check_build_sync.sh --hash-dir <dir>
#   scripts/check_build_sync.sh --staged         (for git pre-commit)
#   scripts/check_build_sync.sh --worktree <dir> (for publish_tree.sh)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
[[ -f "$ROOT/scripts/dev.local" ]] && source "$ROOT/scripts/dev.local"
MIRROR="${RCBOT_DEV_MIRROR:-$HOME/.cache/rcbot2-dev-build}"
SO="$MIRROR/post/package/addons/rcbot2/bin/rcbot.2.sdk2013.so"
HASH_FILE="$MIRROR/.last-good-build-hash"

hash_build_inputs() {
  python3 -I - "$1" <<'PY'
import hashlib, os, sys

root = os.path.abspath(sys.argv[1])
top_files = ("AMBuilder", "configure.py")
scan_dirs = ("utils/RCBot2_meta", "sm_ext", "loader", "compat", "versioning")
exts = (".cpp", ".c", ".cc", ".h", ".hpp", ".inc")

paths = []
for rel in top_files:
    full = os.path.join(root, rel)
    if os.path.isfile(full):
        paths.append(rel)

for sub in scan_dirs:
    base = os.path.join(root, sub)
    if not os.path.isdir(base):
        continue
    for dirpath, dirnames, filenames in os.walk(base):
        dirnames.sort()
        for fn in sorted(filenames):
            if fn.endswith("_test.cpp"):
                continue
            if fn == "AMBuilder" or fn.endswith(exts):
                full = os.path.join(dirpath, fn)
                rel = os.path.relpath(full, root).replace(os.sep, "/")
                paths.append(rel)

h = hashlib.sha256()
for rel in sorted(set(paths)):
    full = os.path.join(root, rel)
    h.update(rel.encode("utf-8"))
    h.update(b"\0")
    with open(full, "rb") as fp:
        while True:
            chunk = fp.read(65536)
            if not chunk:
                break
            h.update(chunk)
    h.update(b"\0")
print(h.hexdigest())
PY
}

check_msvc_hygiene() {
  python3 -I - "$1" <<'PY'
import glob, os, re, sys

root = os.path.abspath(sys.argv[1])
pat = re.compile(
    r'(?<!\()std::(min|max)\s*\('
    r'|std::snprintf\s*\('
    r'|(?<!\()std::numeric_limits<[^>]+>::(min|max)\s*\('
)
trunc_marker = "... [truncated for diff preview]"
trunc_hits = []
hits = []

for sub in ("utils/RCBot2_meta", "sm_ext", "loader", "compat", "versioning"):
    base = os.path.join(root, sub)
    if not os.path.isdir(base):
        continue
    for dirpath, dirnames, filenames in os.walk(base):
        dirnames.sort()
        for fn in sorted(filenames):
            if not fn.endswith((".cpp", ".c", ".cc", ".h", ".hpp", ".inc")):
                continue
            path = os.path.join(dirpath, fn)
            with open(path, encoding="utf-8", errors="ignore") as fp:
                data = fp.read()
            if trunc_marker in data:
                trunc_hits.append(os.path.relpath(path, root))

if trunc_hits:
    print("ERROR: IDE diff-preview truncation marker ('... [truncated for diff preview]') found in:", file=sys.stderr)
    for rel in trunc_hits:
        print(f"  - {rel}", file=sys.stderr)
    print("Refusing commit/publish to prevent committing a truncated file.", file=sys.stderr)
    sys.exit(1)

for sub in ("utils/RCBot2_meta", "sm_ext", "loader"):
    base = os.path.join(root, sub)
    if not os.path.isdir(base):
        continue
    for dirpath, dirnames, filenames in os.walk(base):
        dirnames.sort()
        for fn in sorted(filenames):
            if not fn.endswith((".cpp", ".c", ".cc", ".h", ".hpp")):
                continue
            path = os.path.join(dirpath, fn)
            sz = os.path.getsize(path)
            if sz > 480000:
                rel = os.path.relpath(path, root)
                print(f"WARNING: {rel} is {sz // 1024} KB (>480 KB; near IDE 512 KB diff-preview cliff — consider splitting).", file=sys.stderr)

pattern_globs = (
    os.path.join(root, "utils", "RCBot2_meta", "bot_empires*"),
    os.path.join(root, "utils", "RCBot2_meta", "bot_navmesh*"),
)
files = []
for g in pattern_globs:
    files.extend(glob.glob(g))
for path in sorted(set(files)):
    if not os.path.isfile(path) or path.endswith("_test.cpp"):
        continue
    with open(path, encoding="utf-8", errors="ignore") as fp:
        for ln, line in enumerate(fp, 1):
            code = line.split("//", 1)[0]
            if pat.search(code):
                rel = os.path.relpath(path, root)
                hits.append(f"  {rel}:{ln}: {line.strip()}")

if hits:
    print("MSVC hygiene check failed (wrap (std::min)/(std::max)/(std::numeric_limits<T>::max)() and use snprintf):", file=sys.stderr)
    for h in hits[:30]:
        print(h, file=sys.stderr)
    sys.exit(1)
PY
}

verify_tree() {
  local target_dir="$1"
  local use_checksum="$2"
  local label="$3"

  check_msvc_hygiene "$target_dir"

  local target_hash
  target_hash="$(hash_build_inputs "$target_dir")"
  local cached_hash=""
  if [[ -f "$HASH_FILE" && -f "$SO" ]]; then
    cached_hash="$(cat "$HASH_FILE" 2>/dev/null || true)"
  fi

  if [[ -n "$cached_hash" && "$target_hash" == "$cached_hash" ]]; then
    echo "check_build_sync ($label): OK (matches verified build ${target_hash:0:12})" >&2
    return 0
  fi

  echo "check_build_sync ($label): C++ inputs changed since last verified build — running incremental dev_build.sh..." >&2
  RCBOT_BUILD_SRC="$target_dir" RCBOT_BUILD_CHECKSUM="$use_checksum" \
    "$ROOT/scripts/dev_build.sh" >/dev/null
  echo "check_build_sync ($label): incremental build PASS (${target_hash:0:12})" >&2
}

MODE="${1:-}"
case "$MODE" in
  --hash-dir)
    [[ $# -eq 2 ]] || { echo "Usage: $0 --hash-dir <dir>" >&2; exit 2; }
    hash_build_inputs "$2"
    ;;

  --staged)
    if [[ "${RCBOT_SKIP_BUILD_HOOK:-0}" == "1" ]]; then
      exit 0
    fi
    # Skip immediately for doc/script-only commits (excluding build scripts/headers/sources).
    STAGED_BUILD_FILES="$(git -C "$ROOT" diff --cached --name-only --diff-filter=ACMRD | \
      grep -E '^(AMBuilder|configure\.py|(utils/RCBot2_meta|sm_ext|loader|compat|versioning)/.*\.(cpp|c|cc|h|hpp|inc))$' | \
      grep -v '_test\.cpp$' || true)"
    if [[ -z "$STAGED_BUILD_FILES" ]]; then
      exit 0
    fi

    # Check whether any build-input file has unstaged or untracked working-tree changes.
    UNSTAGED_BUILD_DIFF="$(git -C "$ROOT" status --porcelain -- \
      AMBuilder configure.py utils/RCBot2_meta sm_ext loader compat versioning 2>/dev/null | \
      grep -E '^(.[MD]|\?\?) ' | \
      grep -E '(AMBuilder|configure\.py|\.(cpp|c|cc|h|hpp|inc))$' | \
      grep -v '_test\.cpp$' || true)"

    if [[ -z "$UNSTAGED_BUILD_DIFF" ]]; then
      # Working tree build inputs == staged index; keep original mtimes for fast incremental build.
      verify_tree "$ROOT" "0" "pre-commit"
    else
      # Partially staged C++ edits: export exact staged tree so pre-commit verifies what will be committed.
      STAGE_TMP="$(mktemp -d)"
      trap 'rm -rf "$STAGE_TMP"' EXIT
      git -C "$ROOT" checkout-index --all --prefix="$STAGE_TMP/"
      verify_tree "$STAGE_TMP" "1" "pre-commit-staged"
    fi
    ;;

  --worktree)
    [[ $# -eq 2 ]] || { echo "Usage: $0 --worktree <dir>" >&2; exit 2; }
    verify_tree "$2" "1" "publish"
    ;;

  *)
    echo "Usage: $0 [--hash-dir <dir> | --staged | --worktree <dir>]" >&2
    exit 2
    ;;
esac
