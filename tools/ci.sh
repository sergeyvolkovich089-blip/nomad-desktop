#!/usr/bin/env bash
# Local CI for GiraffaDesktop.
#
#   tools/ci.sh          fast: incremental build in build/ + ctest
#   tools/ci.sh --full   fast + clean ASan/UBSan build in build-asan/ + ctest
#
# The pre-commit hook (tools/git-hooks/pre-commit) runs the fast mode.
# Enable hooks once per clone:  git config core.hooksPath tools/git-hooks
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
JOBS="$(nproc 2>/dev/null || echo 4)"
FULL=0

for arg in "$@"; do
  case "$arg" in
    --full) FULL=1 ;;
    -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
    *) echo "ci.sh: unknown argument: $arg" >&2; exit 2 ;;
  esac
done

step() { printf '\n\033[1;34m==> %s\033[0m\n' "$*"; }

run_suite() { # <build-dir> [extra cmake args...]
  local dir="$1"; shift
  if [[ ! -f "$dir/CMakeCache.txt" ]]; then
    step "Configure $dir"
    cmake -S "$ROOT" -B "$dir" -DGIRAFFA_BUILD_TESTS=ON "$@" >/dev/null
  fi
  step "Build $dir"
  cmake --build "$dir" -j"$JOBS"
  step "Test $dir"
  ctest --test-dir "$dir" --output-on-failure -j"$JOBS"
}

if [[ ! -f "$ROOT/extern/harfbuzz/CMakeLists.txt" ]]; then
  echo "ci.sh: submodules missing, run: git submodule update --init" >&2
  exit 1
fi

run_suite "$ROOT/build"

if [[ "$FULL" == 1 ]]; then
  # Fail early with a hint instead of hundreds of linker errors.
  probe="$(mktemp -d)"
  echo 'int main(){return 0;}' > "$probe/t.cc"
  if ! "${CXX:-c++}" -fsanitize=address,undefined "$probe/t.cc" -o "$probe/t" 2>/dev/null; then
    rm -rf "$probe"
    echo "ci.sh: sanitizer runtime not found (ASan/UBSan)." >&2
    echo "       Fedora: sudo dnf install libasan libubsan" >&2
    exit 1
  fi
  rm -rf "$probe"
  export ASAN_OPTIONS="detect_leaks=1:abort_on_error=1"
  export UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1"
  run_suite "$ROOT/build-asan" -DCMAKE_BUILD_TYPE=Debug -DGIRAFFA_SANITIZE=ON
fi

step "CI passed"
