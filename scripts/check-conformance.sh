#!/usr/bin/env bash
# Synthetic, container-only RFC 8620/8621 conformance checks using
# jmapio/jmap-test-suite. Never uses real mailboxes, credentials or servers.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

SUITE_DIR="${JMAP_TEST_SUITE_DIR:-$ROOT/conformance-suite}"
PORT="${JMAP_CONFORMANCE_PORT:-18080}"
BUILD_DIR="$ROOT/build-conformance"

if [[ ! -d "$SUITE_DIR" ]]; then
  printf 'SKIP conformance (jmap-test-suite not available)\n'
  exit 0
fi

for cmd in node npm cmake curl dovecot python3; do
  if ! command -v "$cmd" >/dev/null 2>&1; then
    printf 'SKIP conformance (%s not installed)\n' "$cmd"
    exit 0
  fi
done

TMPDIR="$(mktemp -d /tmp/jmap-conformance.XXXXXX)"
WORKER=""
DOVECOT_STARTED=0
cleanup() {
  if [[ -n "$WORKER" ]]; then
    kill -TERM "$WORKER" 2>/dev/null || true
    wait "$WORKER" 2>/dev/null || true
  fi
  if [[ "$DOVECOT_STARTED" -eq 1 ]]; then
    doveadm -c "$TMPDIR/dovecot.conf" stop >/dev/null 2>&1 || true
  fi
  rm -rf "$TMPDIR"
}
trap cleanup EXIT

mkdir -p "$TMPDIR/run"
chmod 0755 "$TMPDIR"
for user in alice:1000 bob:1001; do
  name="${user%%:*}"
  uid="${user##*:}"
  mkdir -p "$TMPDIR/mail/$name/"{new,cur,tmp}
  chown -R "$uid:$uid" "$TMPDIR/mail/$name"
done
cat > "$TMPDIR/passdb" <<'EOF'
alice:{PLAIN}alice-pass
bob:{PLAIN}bob-pass
EOF
cat > "$TMPDIR/userdb" <<EOF
alice:x:1000:1000::$TMPDIR/mail/alice
bob:x:1001:1001::$TMPDIR/mail/bob
EOF

cmake -S . -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Debug >/dev/null
cmake --build "$BUILD_DIR" --parallel >/dev/null
install -m 0644 "$BUILD_DIR/lib25_jmap_settings.so" /usr/lib/dovecot/modules/settings/
install -m 0644 "$BUILD_DIR/lib25_jmap_plugin.so" /usr/lib/dovecot/modules/
install -m 0644 jmap.conf /etc/dovecot/conf.d/95-jmap.conf

(
  cd "$SUITE_DIR"
  npm install --no-audit --no-fund --ignore-scripts >/dev/null
  npm run build >/dev/null
)

cat > "$TMPDIR/config.json" <<EOF
{
  "sessionUrl": "http://127.0.0.1:$PORT/.well-known/jmap",
  "serverInfo": "dovecot-jmap-plugin (synthetic conformance fixture)",
  "users": {
    "primary": { "username": "alice", "password": "alice-pass" },
    "secondary": { "username": "bob", "password": "bob-pass" }
  },
  "authMethod": "basic",
  "timeout": 10000,
  "verbose": false
}
EOF

start_fixture() {
  DOVECOT_STARTED=0
  rm -rf "${TMPDIR:?}/run" "${TMPDIR:?}/mail"
  mkdir -p "$TMPDIR/run"
  for user in alice:1000 bob:1001; do
    name="${user%%:*}"
    uid="${user##*:}"
    mkdir -p "$TMPDIR/mail/$name/"{new,cur,tmp}
    chown -R "$uid:$uid" "$TMPDIR/mail/$name"
  done
  cat > "$TMPDIR/dovecot.conf" <<EOF
dovecot_config_version = 2.4.0
dovecot_storage_version = 2.4.0
base_dir = $TMPDIR/run
state_dir = $TMPDIR/run
log_path = $TMPDIR/dovecot.log
info_log_path = $TMPDIR/dovecot-info.log
debug_log_path = $TMPDIR/dovecot-debug.log
protocols =
passdb passwd-file {
  passwd_file_path = $TMPDIR/passdb
}
userdb passwd-file {
  passwd_file_path = $TMPDIR/userdb
}
service auth {
  unix_listener auth-client {
    mode = 0666
  }
}
mail_driver = maildir
mail_path = $TMPDIR/mail/%{user}
namespace inbox {
  inbox = yes
  mailbox Drafts {
    special_use = \\Drafts
  }
  mailbox Sent {
    special_use = \\Sent
  }
  mailbox Archive {
    special_use = \\Archive
  }
}
!include /etc/dovecot/conf.d/95-jmap.conf
jmap_enabled = yes
jmap_submission_sink = 127.0.0.1:2525
jmap_max_request_size = 10485760
jmap_auth_socket = $TMPDIR/run/auth-client
jmap_listen = 127.0.0.1
jmap_port = $PORT
EOF
  "$BUILD_DIR/smtp-sink" 2525 "$TMPDIR/captured.eml" > "$TMPDIR/sink.log" 2>&1 &
  SINK=$!
  dovecot -c "$TMPDIR/dovecot.conf"
  DOVECOT_STARTED=1
  mkdir -p "$TMPDIR/run/jmap-uploads"
  chmod 0777 "$TMPDIR/run" "$TMPDIR/run/jmap-uploads"
  for _ in $(seq 1 50); do
    [[ -S "$TMPDIR/run/auth-client" ]] && break
    sleep 0.1
  done
  [[ -S "$TMPDIR/run/auth-client" ]]
  "$BUILD_DIR/dovecot-jmap-http" -c "$TMPDIR/dovecot.conf" \
    > "$TMPDIR/worker.log" 2>&1 &
  WORKER=$!
  for _ in $(seq 1 50); do
    if curl -s -o /dev/null \
      "http://127.0.0.1:$PORT/.well-known/jmap"; then
      return 0
    fi
    sleep 0.1
  done
  cat "$TMPDIR/worker.log" >&2
  return 1
}

stop_fixture() {
  if [[ -n "$WORKER" ]]; then
    kill -TERM "$WORKER" 2>/dev/null || true
    wait "$WORKER" 2>/dev/null || true
    WORKER=""
  fi
  if [[ -n "${SINK:-}" ]]; then
    kill -TERM "$SINK" 2>/dev/null || true
    wait "$SINK" 2>/dev/null || true
    SINK=""
  fi
  if [[ "$DOVECOT_STARTED" -eq 1 ]]; then
    doveadm -c "$TMPDIR/dovecot.conf" stop >/dev/null 2>&1 || true
    DOVECOT_STARTED=0
  fi
}

# category:minimum-passing-tests
CATEGORIES=(
  "core:38"
  "binary:10"
  "mailbox:45"
  "email:144"
  "thread:9"
  "identity:13"
  "submission:13"
  "search-snippet:5"
  "vacation:0"
)

for entry in "${CATEGORIES[@]}"; do
  category="${entry%%:*}"
  floor="${entry##*:}"
  start_fixture
  report="$TMPDIR/report-$category.json"
  set +e
  (cd "$SUITE_DIR" && node dist/cli.js -c "$TMPDIR/config.json" -f \
    --filter "$category/*" -o "$report") > "$TMPDIR/stdout-$category.log" \
    2> "$TMPDIR/stderr-$category.log"
  status=$?
  set -e
  if ! passed="$(python3 - "$report" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as report_file:
    report = json.load(report_file)
for result in report["results"]:
    status = result["status"]
    if status in ("fail", "skip"):
        reason = " ".join((result.get("error") or "").split())
        print(f"  {status.upper()} {result['testId']}: {reason}", file=sys.stderr)
print(report["summary"]["passed"])
PY
  )"; then
    printf 'FAIL conformance %s (missing or invalid suite report)\n' "$category" >&2
    tail -20 "$TMPDIR/stderr-$category.log" >&2
    stop_fixture
    exit 1
  fi
  printf 'conformance %-15s passed=%s floor=%s exit=%s\n' \
    "$category" "$passed" "$floor" "$status"
  if (( passed < floor )); then
    printf 'FAIL conformance %s (passed=%s < floor=%s)\n' \
      "$category" "$passed" "$floor" >&2
    tail -20 "$TMPDIR/stderr-$category.log" >&2
    stop_fixture
    exit 1
  fi
  stop_fixture
done

printf 'PASS conformance (RFC 8620/8621 suites)\n'
