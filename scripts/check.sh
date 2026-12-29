#!/usr/bin/env bash
# Aggregate local baseline checks. Unsupported tooling is reported as an
# explicit SKIP rather than silently passing.
set -euo pipefail

cd "$(dirname "$0")/.."
status=0

run_check() {
  local name="$1"
  local cmd
  shift
  cmd="$1"
  if ! command -v "$cmd" >/dev/null 2>&1; then
    printf 'SKIP %s (%s not installed)\n' "$name" "$cmd"
    return
  fi
  printf 'RUN  %s\n' "$name"
  if "$@"; then
    printf 'PASS %s\n' "$name"
  else
    printf 'FAIL %s\n' "$name" >&2
    status=1
  fi
}

run_check yamllint yamllint .
run_check markdownlint markdownlint-cli2
run_check actionlint actionlint
run_check shellcheck shellcheck scripts/*.sh
run_check doveconf scripts/check-doveconf.sh

if command -v cmake >/dev/null 2>&1 && \
   [[ -n "$(find /usr/include /opt/homebrew/include -path '*/dovecot/lib.h' -print -quit 2>/dev/null)" ]]; then
  printf 'RUN  cmake + ctest\n'
  if cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug >/dev/null && \
     cmake --build build --parallel >/dev/null && \
     ctest --test-dir build --output-on-failure; then
    printf 'PASS cmake + ctest\n'
  else
    printf 'FAIL cmake + ctest\n' >&2
    status=1
  fi
else
  printf 'SKIP cmake + ctest (Dovecot 2.4 development headers not installed)\n'
fi

exit "$status"
