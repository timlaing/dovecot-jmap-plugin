#!/usr/bin/env bash
# Verify the installed Dovecot settings module accepts valid JMAP settings
# and rejects out-of-range settings. Requires doveconf and 95-jmap.conf.
set -euo pipefail

cd "$(dirname "$0")/.."

if ! command -v doveconf >/dev/null 2>&1; then
  printf 'SKIP doveconf (not installed)\n'
  exit 0
fi
if [[ ! -f /usr/lib/dovecot/modules/settings/lib25_jmap_settings.so ]]; then
  printf 'SKIP doveconf (settings module not installed)\n'
  exit 0
fi
if [[ ! -f /etc/dovecot/conf.d/95-jmap.conf ]]; then
  printf 'SKIP doveconf (95-jmap.conf not installed)\n'
  exit 0
fi

enabled_out="$(mktemp)"
invalid_out="$(mktemp)"
trap 'rm -f "$enabled_out" "$invalid_out"' EXIT

printf 'RUN  doveconf settings validation\n'
doveconf -n -c tests/fixtures/jmap-enabled.conf > "$enabled_out"
grep -q '^jmap_enabled = yes$' "$enabled_out"
grep -q '^jmap_max_calls_per_request = 32$' "$enabled_out"

if doveconf -n -c tests/fixtures/jmap-invalid.conf > "$invalid_out" 2>&1; then
  printf 'FAIL doveconf accepted invalid jmap_max_calls_per_request\n' >&2
  exit 1
fi
grep -q 'jmap_max_calls_per_request out of range' "$invalid_out"
printf 'PASS doveconf settings validation\n'
