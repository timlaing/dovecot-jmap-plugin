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
cors_conf="$(mktemp)"
cors_out="$(mktemp)"
trap 'rm -f "$enabled_out" "$invalid_out" "$cors_conf" "$cors_out"' EXIT

printf 'RUN  doveconf settings validation\n'
doveconf -n -c tests/fixtures/jmap-enabled.conf > "$enabled_out"
grep -q '^jmap_enabled = yes$' "$enabled_out"
grep -q '^jmap_max_calls_per_request = 32$' "$enabled_out"

if doveconf -n -c tests/fixtures/jmap-invalid.conf > "$invalid_out" 2>&1; then
  printf 'FAIL doveconf accepted invalid jmap_max_calls_per_request\n' >&2
  exit 1
fi
grep -q 'jmap_max_calls_per_request out of range' "$invalid_out"

cat > "$cors_conf" <<'EOF'
dovecot_config_version = 2.4.0
dovecot_storage_version = 2.4.0
jmap_cors_origins = https://client.example.invalid, https://app.example.invalid:8443, https://[::1]:8443
EOF
doveconf -n -c "$cors_conf" > "$cors_out"
grep -q '^jmap_cors_origins = https://client.example.invalid, https://app.example.invalid:8443, https://\[::1\]:8443$' \
  "$cors_out"

for bad_origin in \
  '*' \
  'https://*.example.invalid' \
  'http://client.example.invalid' \
  'https://client.example.invalid/path' \
  'https://[fe80::1%eth0]' \
  'https://[::ffff:192.0.2.1]' \
  'https://[::192.0.2.1]' \
  'https://[0:0:0:0:0:0:0:1]' \
  'https://[::1/' \
  'https://client.example.invalid,https://other.example.invalid,https://third.example.invalid,https://fourth.example.invalid,https://fifth.example.invalid,https://sixth.example.invalid,https://seventh.example.invalid,https://eighth.example.invalid,https://ninth.example.invalid,https://tenth.example.invalid,https://eleventh.example.invalid,https://twelfth.example.invalid,https://thirteenth.example.invalid,https://fourteenth.example.invalid,https://fifteenth.example.invalid,https://sixteenth.example.invalid,https://seventeenth.example.invalid'
do
  printf 'dovecot_config_version = 2.4.0\ndovecot_storage_version = 2.4.0\njmap_cors_origins = %s\n' \
    "$bad_origin" > "$cors_conf"
  if doveconf -n -c "$cors_conf" > "$cors_out" 2>&1; then
    printf 'FAIL doveconf accepted invalid jmap_cors_origins: %s\n' "$bad_origin" >&2
    exit 1
  fi
  grep -q 'jmap_cors_origins' "$cors_out"
done
printf 'PASS doveconf settings validation\n'
