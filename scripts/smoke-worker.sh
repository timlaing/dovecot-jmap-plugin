#!/usr/bin/env bash
# Synthetic, container-only smoke test for dovecot-jmap-http.
# Starts a disposable Dovecot auth instance and the built worker, exercises
# disabled/unauthenticated/bad-auth/authenticated paths, then tears everything
# down. Never uses real mailboxes, credentials or hostnames.
set -euo pipefail

cd "$(dirname "$0")/.."

TMPDIR="$(mktemp -d /tmp/jmap-worker-smoke.XXXXXX)"
WORKER=""
SINK=""
DOVECOT_STARTED=0
trap cleanup EXIT

cleanup() {
  if [[ -n "$SINK" ]]; then
    kill "$SINK" 2>/dev/null || true
    wait "$SINK" 2>/dev/null || true
  fi
  if [[ -n "$WORKER" ]]; then
    kill -TERM "$WORKER" 2>/dev/null || true
    if ! wait "$WORKER" 2>/dev/null; then
      printf 'FAIL worker did not shut down cleanly:\n' >&2
      cat "$TMPDIR/worker.log" >&2
      exit 1
    fi
  fi
  if [[ "$DOVECOT_STARTED" -eq 1 ]]; then
    doveadm -c "$TMPDIR/dovecot.conf" stop >/dev/null 2>&1 || true
  fi
  if [[ "${JMAP_KEEP_TMP:-0}" == "1" ]]; then
    printf 'kept synthetic fixture at %s\n' "$TMPDIR" >&2
  else
    rm -rf "$TMPDIR"
  fi
}

cmake --install build --prefix /usr >/dev/null
install -m 0644 build/lib25_jmap_settings.so /usr/lib/dovecot/modules/settings/
install -m 0644 build/lib25_jmap_plugin.so /usr/lib/dovecot/modules/
install -m 0644 jmap.conf /etc/dovecot/conf.d/95-jmap.conf
WORKER_BIN=/usr/lib/dovecot/dovecot-jmap-http

chmod 0755 "$TMPDIR"
mkdir -p "$TMPDIR/run" "$TMPDIR/mail/alice" "$TMPDIR/mail/bob" "$TMPDIR/mail/carl"
if [[ "${JMAP_MAIL_CHECKS:-0}" == "1" || \
      "${JMAP_FILTER_CHECKS:-0}" == "1" || \
      "${JMAP_READ_CHECKS:-0}" == "1" || \
      "${JMAP_SUBMISSION_CHECKS:-0}" == "1" ]]; then
  mkdir -p "$TMPDIR/mail/alice/"{new,cur,tmp}
  for box in '.Sent' '.Drafts' '.Archive' '.Archive.Sub'; do
    mkdir -p "$TMPDIR/mail/alice/$box/"{new,cur,tmp}
  done
  cat > "$TMPDIR/mail/alice/new/synthetic-1" <<'EOF'
From: synthetic@example.invalid
To: alice@example.invalid
Subject: Synthetic fixture message
Message-ID: <synthetic-1@example.invalid>
Date: Mon, 28 Dec 2026 12:00:00 +0000

Synthetic body for container-only tests.
EOF
fi
chown -R 1000:1000 "$TMPDIR/mail/alice"
chown -R 1001:1001 "$TMPDIR/mail/bob"
chown -R 1000:1000 "$TMPDIR/mail/carl"
cat > "$TMPDIR/passdb" <<'EOF'
alice:{PLAIN}alice-pass
bob:{PLAIN}bob-pass
carl:{PLAIN}carl-pass
EOF
cat > "$TMPDIR/userdb" <<'EOF'
alice:x:1000:1000::TMP_MAIL/alice
bob:x:1001:1001::TMP_MAIL/bob
carl:x:1000:1000::TMP_MAIL/carl
EOF
sed -i "s|TMP_MAIL|$TMPDIR/mail|g" "$TMPDIR/userdb"

SUBMISSION_SINK=""
if [[ "${JMAP_SUBMISSION_CHECKS:-0}" == "1" ]]; then
  SUBMISSION_SINK="127.0.0.1:2525"
  build/smtp-sink 2525 "$TMPDIR/captured.eml" > "$TMPDIR/sink.log" 2>&1 &
  SINK=$!
fi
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
jmap_submission_sink = $SUBMISSION_SINK
jmap_max_request_size = 4096
jmap_auth_socket = $TMPDIR/run/auth-client
jmap_listen = 127.0.0.1
jmap_port = 18080
EOF

dovecot -c "$TMPDIR/dovecot.conf"
DOVECOT_STARTED=1
# Synthetic container fixture: allow the isolated mail UIDs to create
# expiring upload blobs under the worker's state directory.
mkdir -p "$TMPDIR/run/jmap-uploads"
chmod 0777 "$TMPDIR/run" "$TMPDIR/run/jmap-uploads"
for _ in $(seq 1 30); do
  if [[ -S "$TMPDIR/run/auth-client" ]]; then
    break
  fi
  sleep 0.1
done
[[ -S "$TMPDIR/run/auth-client" ]]

"$WORKER_BIN" -c "$TMPDIR/dovecot.conf" > "$TMPDIR/worker.log" 2>&1 &
WORKER=$!
STARTED=0
for _ in $(seq 1 30); do
  if ! kill -0 "$WORKER" 2>/dev/null; then
    printf 'FAIL worker exited during startup:\n' >&2
    cat "$TMPDIR/worker.log" >&2
    exit 1
  fi
  if curl -s -o /dev/null http://127.0.0.1:18080/jmap/; then
    STARTED=1
    break
  fi
  sleep 0.1
done
if [[ "$STARTED" -ne 1 ]]; then
  printf 'FAIL worker did not start:\n' >&2
  cat "$TMPDIR/worker.log" >&2
  exit 1
fi

check_status() {
  local expected="$1" auth_user="$2" auth_pass="$3"
  shift 3
  local actual cfg=()
  if [[ -n "$auth_user" ]]; then
    printf 'machine 127.0.0.1\n  login %s\n  password %s\n' \
      "$auth_user" "$auth_pass" > "$TMPDIR/curl-netrc"
    cfg=(--netrc-file "$TMPDIR/curl-netrc")
  fi
  actual="$(timeout 15 curl --basic "${cfg[@]}" -s -o "$TMPDIR/response" \
    -w '%{http_code}' "$@" || true)"
  if [[ "$actual" != "$expected" ]]; then
    printf 'FAIL expected HTTP %s, got %s\n' "$expected" "$actual" >&2
    cat "$TMPDIR/response" >&2
    cat "$TMPDIR/worker.log" >&2
    cat "$TMPDIR/dovecot.log" >&2 || true
    exit 1
  fi
}

GET_EXPECT=501
if [[ "${JMAP_CORE_CHECKS:-0}" == "1" || \
      "${JMAP_SESSION_CHECKS:-0}" == "1" || \
      "${JMAP_FILTER_CHECKS:-0}" == "1" ]]; then
  GET_EXPECT=404
fi
check_status 401 "" "" http://127.0.0.1:18080/jmap/
check_status 401 alice wrong http://127.0.0.1:18080/jmap/
check_status "$GET_EXPECT" alice alice-pass http://127.0.0.1:18080/jmap/
check_status "$GET_EXPECT" bob bob-pass http://127.0.0.1:18080/jmap/
# Two different accounts sharing the same service UID (alice and carl).
check_status "$GET_EXPECT" carl carl-pass http://127.0.0.1:18080/jmap/
# Identity cannot be spoofed by request headers.
check_status 401 alice wrong -H 'X-JMAP-User: alice' \
  http://127.0.0.1:18080/jmap/
# Oversized body is rejected before storage access.
check_status 413 alice alice-pass -H 'Content-Type: application/json' \
  --data-binary "$(head -c 20000 /dev/zero | tr '\0' 'x')" \
  http://127.0.0.1:18080/jmap/

# Disabled worker fails closed without touching auth or storage.
cat > "$TMPDIR/disabled.conf" <<EOF
$(grep -v '^jmap_enabled' "$TMPDIR/dovecot.conf")
jmap_enabled = no
jmap_port = 18081
EOF
"$WORKER_BIN" -c "$TMPDIR/disabled.conf" > "$TMPDIR/worker-disabled.log" 2>&1 &
DISABLED_WORKER=$!
for _ in $(seq 1 30); do
  if curl -s -o /dev/null http://127.0.0.1:18081/jmap/; then
    break
  fi
  sleep 0.1
done
check_status 503 alice alice-pass http://127.0.0.1:18081/jmap/
kill "$DISABLED_WORKER" 2>/dev/null || true
wait "$DISABLED_WORKER" 2>/dev/null || true

if [[ "${JMAP_CORE_CHECKS:-0}" == "1" || \
      "${JMAP_MAIL_CHECKS:-0}" == "1" || \
      "${JMAP_BLOB_CHECKS:-0}" == "1" || \
      "${JMAP_READ_CHECKS:-0}" == "1" || \
      "${JMAP_WRITE_CHECKS:-0}" == "1" || \
      "${JMAP_SUBMISSION_CHECKS:-0}" == "1" || \
      "${JMAP_FILTER_CHECKS:-0}" == "1" ]]; then
  printf 'machine 127.0.0.1\n  login alice\n  password alice-pass\n' \
    > "$TMPDIR/curl-netrc"
  netrc=(--netrc-file "$TMPDIR/curl-netrc")
  curl --basic --netrc-file "$TMPDIR/curl-netrc" -s \
    http://127.0.0.1:18080/jmap/session > "$TMPDIR/session"
  account_id="$(grep -o 'acc_[a-f0-9]*' "$TMPDIR/session" | head -1)"
  [[ -n "$account_id" ]]
  post_check() {
    local expected="$1" auth_user="$2" auth_pass="$3" body="$4" expect_text="$5"
    local actual
    printf 'machine 127.0.0.1\n  login %s\n  password %s\n' \
      "$auth_user" "$auth_pass" > "$TMPDIR/curl-netrc"
    actual="$(timeout 15 curl --basic --netrc-file "$TMPDIR/curl-netrc" -s \
      -o "$TMPDIR/response" -w '%{http_code}' \
      -H 'Content-Type: application/json' --data-binary "$body" \
      http://127.0.0.1:18080/jmap/ || true)"
    if [[ "$actual" != "$expected" ]] || \
       ! grep -qF "$expect_text" "$TMPDIR/response"; then
      printf 'FAIL POST expected %s and %s, got %s\n' \
        "$expected" "$expect_text" "$actual" >&2
      cat "$TMPDIR/response" >&2
      cat "$TMPDIR/worker.log" >&2
      cat "$TMPDIR/sink.log" >&2 || true
      exit 1
    fi
  }
  post_check 200 alice alice-pass \
    '{"using":["urn:ietf:params:jmap:core"],"methodCalls":[["Core/echo",{"hello":"world"},"c1"]]}' \
    '"hello":"world"'
  post_check 400 alice alice-pass '{bad' 'invalidRequest'
  post_check 200 alice alice-pass \
    '{"using":["urn:ietf:params:jmap:core"],"methodCalls":[["No/such",{},"c1"]]}' \
    'unknownMethod'
fi

if [[ "${JMAP_SESSION_CHECKS:-0}" == "1" ]]; then
  printf 'machine 127.0.0.1\n  login alice\n  password alice-pass\n' \
    > "$TMPDIR/curl-netrc"
  netrc=(--netrc-file "$TMPDIR/curl-netrc")
  check_status 401 "" "" http://127.0.0.1:18080/.well-known/jmap
  loc="$(timeout 15 curl --basic "${netrc[@]}" -s -D - -o /dev/null \
    http://127.0.0.1:18080/.well-known/jmap || true)"
  if ! grep -qi '^HTTP/1.1 302 ' <<< "$loc" || \
     ! grep -qi '^Location: /jmap/session' <<< "$loc"; then
    printf 'FAIL well-known redirect:\n%s\n' "$loc" >&2
    exit 1
  fi
  check_status 200 alice alice-pass http://127.0.0.1:18080/jmap/session
  for field in '"capabilities"' '"accounts"' '"primaryAccounts"' \
               '"apiUrl"' '"downloadUrl"' '"uploadUrl"' \
               '"eventSourceUrl"' '"state"' '"username":"alice"'; do
    grep -qF "$field" "$TMPDIR/response" || {
      printf 'FAIL session missing %s: %s\n' "$field" \
        "$(cat "$TMPDIR/response")" >&2
      exit 1
    }
  done
  account_id="$(grep -o 'acc_[a-f0-9]*' "$TMPDIR/response" | head -1)"
  [[ -n "$account_id" ]]
  check_status 200 alice alice-pass \
    "http://127.0.0.1:18080/jmap/eventsource/$account_id"
  grep -qF 'event: state' "$TMPDIR/response"
  check_status 404 alice alice-pass \
    http://127.0.0.1:18080/jmap/eventsource/acc_unknown
fi

if [[ "${JMAP_MAIL_CHECKS:-0}" == "1" ]]; then
  post_check 200 alice alice-pass \
    "{\"using\":[\"urn:ietf:params:jmap:core\",\"urn:ietf:params:jmap:mail\"],\"methodCalls\":[[\"Mailbox/get\",{\"accountId\":\"$account_id\"},\"c1\"]]}" \
    '"totalEmails":1'
  for field in '"role":"inbox"' '"name":"INBOX"' '"myRights"' '"parentId"' \
               '"state"'; do
    grep -qF "$field" "$TMPDIR/response" || {
      printf 'FAIL Mailbox/get missing %s: %s\n' "$field" \
        "$(cat "$TMPDIR/response")" >&2
      exit 1
    }
  done
  if grep -qF "$TMPDIR" "$TMPDIR/response"; then
    printf 'FAIL Mailbox/get leaked filesystem path\n' >&2
    exit 1
  fi
fi

if [[ "${JMAP_BLOB_CHECKS:-0}" == "1" ]]; then
  post_check 200 alice alice-pass \
    "{\"using\":[\"urn:ietf:params:jmap:core\",\"urn:ietf:params:jmap:mail\"],\"methodCalls\":[[\"Email/get\",{\"accountId\":\"$account_id\"},\"c1\"]]}" \
    '"subject":"Synthetic fixture message"'
  for field in '"bodyStructure"' '"bodyValues"' '"hasAttachment":false' \
               '"mailboxIds"' '"blobId":"bl_'; do
    grep -qF "$field" "$TMPDIR/response" || {
      printf 'FAIL Email/get missing %s: %s\n' "$field" \
        "$(cat "$TMPDIR/response")" >&2
      exit 1
    }
  done
  email_blob="$(grep -o '"blobId":"bl_[a-f0-9]*"' "$TMPDIR/response" | head -1 | cut -d'"' -f4)"
  [[ -n "$email_blob" ]]
  check_status 200 alice alice-pass "http://127.0.0.1:18080/jmap/download/$account_id/$email_blob/message.eml?accept=text/plain"
  grep -qF 'Subject: Synthetic fixture message' "$TMPDIR/response"
  check_status 404 bob bob-pass "http://127.0.0.1:18080/jmap/download/$account_id/$email_blob/message.eml"
  check_status 404 alice alice-pass "http://127.0.0.1:18080/jmap/download/$account_id/up_bad/../secret"

  up_code="$(timeout 15 curl --basic --netrc-file "$TMPDIR/curl-netrc" -s \
    -o "$TMPDIR/upload-response" -w '%{http_code}' \
    -H 'Content-Type: text/plain' --data-binary 'synthetic-blob-payload' \
    "http://127.0.0.1:18080/jmap/upload/$account_id/" || true)"
  if [[ "$up_code" != "201" ]] || \
     ! grep -qF '"blobId":"up_' "$TMPDIR/upload-response"; then
    printf 'FAIL upload expected 201: %s %s\n' "$up_code" \
      "$(cat "$TMPDIR/upload-response")" >&2
    exit 1
  fi
  up_blob="$(grep -o '"blobId":"up_[a-f0-9]*"' "$TMPDIR/upload-response" | head -1 | cut -d'"' -f4)"
  check_status 200 alice alice-pass "http://127.0.0.1:18080/jmap/download/$account_id/$up_blob/note.txt"
  grep -qF 'synthetic-blob-payload' "$TMPDIR/response"
  check_status 404 bob bob-pass "http://127.0.0.1:18080/jmap/download/$account_id/$up_blob/note.txt"
fi

if [[ "${JMAP_READ_CHECKS:-0}" == "1" ]]; then
  local_caps='["urn:ietf:params:jmap:core","urn:ietf:params:jmap:mail"]'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Mailbox/query\",{\"accountId\":\"$account_id\",\"accountId\":\"$account_id\"},\"c1\"],[\"Email/query\",{\"accountId\":\"$account_id\",\"accountId\":\"$account_id\"},\"c2\"],[\"Thread/get\",{\"accountId\":\"$account_id\",\"accountId\":\"$account_id\"},\"c3\"]]}" \
    '"ids"'
  for field in '"total":1' '"emailIds"' '"state":"mb:' '"state":"em:'; do
    grep -qF "$field" "$TMPDIR/response" || {
      printf 'FAIL read query missing %s: %s\n' "$field" \
        "$(cat "$TMPDIR/response")" >&2
      exit 1
    }
  done
  mb_state="$(grep -o '"state":"mb:[a-f0-9]*"' "$TMPDIR/response" | head -1 | cut -d'"' -f4)"
  [[ -n "$mb_state" ]]
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Mailbox/changes\",{\"accountId\":\"$account_id\",\"sinceState\":\"$mb_state\"},\"c1\"],[\"Mailbox/queryChanges\",{\"accountId\":\"$account_id\",\"sinceQueryState\":\"$mb_state\"},\"c2\"]]}" \
    '"hasMoreChanges":false'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Email/changes\",{\"accountId\":\"$account_id\",\"sinceState\":\"em:deadbeef\"},\"c1\"],[\"Thread/changes\",{\"accountId\":\"$account_id\",\"sinceState\":\"th:deadbeef\"},\"c2\"]]}" \
    'cannotCalculateChanges'
fi

if [[ "${JMAP_WRITE_CHECKS:-0}" == "1" ]]; then
  local_caps='["urn:ietf:params:jmap:core","urn:ietf:params:jmap:mail"]'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Mailbox/set\",{\"accountId\":\"$account_id\",\"create\":{\"c1\":{\"name\":\"JmapCreated\"}}},\"c1\"]]}" \
    '"createdIds":{"c1":"mb_'
  mb_id="$(sed -n 's/.*"createdIds":{"c1":"\([^"]*\)".*/\1/p' "$TMPDIR/response")"
  [[ -n "$mb_id" ]]
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Mailbox/get\",{\"accountId\":\"$account_id\",\"ids\":[\"$mb_id\"]},\"c1\"]]}" \
    '"name":"JmapCreated"'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Mailbox/set\",{\"accountId\":\"$account_id\",\"ifInState\":\"mb:deadbeef\",\"create\":{\"c1\":{\"name\":\"Nope\"}}},\"c1\"]]}" \
    'stateMismatch'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Email/set\",{\"accountId\":\"$account_id\",\"create\":{\"e1\":{\"mailboxIds\":{\"$mb_id\":true},\"subject\":\"Created via JMAP\",\"bodyValues\":{\"p1\":{\"value\":\"Synthetic created body\"}}}}},\"c1\"]]}" \
    '"createdIds":{"e1":"em_'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Email/get\",{\"accountId\":\"$account_id\",\"accountId\":\"$account_id\"},\"c1\"]]}" \
    '"subject":"Created via JMAP"'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Email/copy\",{\"accountId\":\"$account_id\",\"fromAccountId\":\"acc_other\",\"toAccountId\":\"$account_id\",\"create\":{\"x\":{}}},\"c1\"]]}" \
    'authorizationFail'
fi

if [[ "${JMAP_SUBMISSION_CHECKS:-0}" == "1" ]]; then
  local_caps='["urn:ietf:params:jmap:core","urn:ietf:params:jmap:mail","urn:ietf:params:jmap:submission"]'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Identity/get\",{\"accountId\":\"$account_id\",\"accountId\":\"$account_id\"},\"c1\"]]}" \
    '"id":"id_'
  identity_id="$(sed -n 's/.*"id":"\(id_[a-f0-9]*\)".*/\1/p' "$TMPDIR/response")"
  [[ -n "$identity_id" ]]
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Email/get\",{\"accountId\":\"$account_id\",\"accountId\":\"$account_id\"},\"c1\"]]}" \
    '"id":"em_'
  email_id="$(sed -n 's/.*"id":"\(em_[a-f0-9]*\)".*/\1/p' "$TMPDIR/response")"
  [[ -n "$email_id" ]]
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"EmailSubmission/set\",{\"accountId\":\"$account_id\",\"create\":{\"s1\":{\"emailId\":\"$email_id\",\"identityId\":\"$identity_id\",\"envelope\":{\"mailFrom\":\"alice@example.invalid\",\"rcptTo\":[\"bob@example.invalid\"]}}}},\"c1\"]]}" \
    '"createdIds":{"s1":"sub_'
  grep -qF 'Subject: Synthetic fixture message' "$TMPDIR/captured.eml"
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"EmailSubmission/get\",{\"accountId\":\"$account_id\",\"accountId\":\"$account_id\"},\"c1\"],[\"EmailSubmission/query\",{\"accountId\":\"$account_id\",\"accountId\":\"$account_id\"},\"c2\"]]}" \
    '"status":"submitted"'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"EmailSubmission/set\",{\"accountId\":\"$account_id\",\"create\":{\"s2\":{\"emailId\":\"$email_id\",\"identityId\":\"$identity_id\",\"envelope\":{\"mailFrom\":\"alice@example.invalid\",\"rcptTo\":[\"reject@example.invalid\"]}}}},\"c1\"]]}" \
    'Submission rejected by sink'
fi

if [[ "${JMAP_FILTER_CHECKS:-0}" == "1" ]]; then
  local_caps='["urn:ietf:params:jmap:core","urn:ietf:params:jmap:mail"]'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Email/query\",{\"accountId\":\"$account_id\",\"filter\":{\"operator\":\"and\",\"conditions\":[{\"field\":\"subject\",\"operator\":\"contains\",\"value\":\"Fixture\"},{\"field\":\"size\",\"operator\":\"gt\",\"value\":\"0\"}]}},\"c1\"]]}" \
    '"total":1'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Email/query\",{\"accountId\":\"$account_id\",\"filter\":{\"field\":\"subject\",\"operator\":\"contains\",\"value\":\"nonexistent\"}},\"c1\"]]}" \
    '"total":0'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Mailbox/query\",{\"accountId\":\"$account_id\",\"filter\":{\"field\":\"role\",\"operator\":\"eq\",\"value\":\"inbox\"}},\"c1\"]]}" \
    '"total":1'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"SearchSnippet/get\",{\"accountId\":\"$account_id\",\"filter\":{\"field\":\"subject\",\"operator\":\"contains\",\"value\":\"Fixture\"}},\"c1\"]]}" \
    '"subject"'
  post_check 200 alice alice-pass \
    "{\"using\":$local_caps,\"methodCalls\":[[\"Email/query\",{\"accountId\":\"$account_id\",\"filter\":{\"operator\":\"and\",\"conditions\":[{\"field\":\"size\",\"operator\":\"gt\",\"value\":\"0\"}]}},\"c1\"]]}" \
    'invalid FilterOperator'
fi

printf 'PASS worker smoke: disabled/unauthenticated/auth-failure/two-accounts/oversized-body%s%s%s%s%s%s%s%s\n' \
  "${JMAP_CORE_CHECKS:+ /core-engine}" \
  "${JMAP_SESSION_CHECKS:+ /session}" \
  "${JMAP_MAIL_CHECKS:+ /mailbox-model}" \
  "${JMAP_BLOB_CHECKS:+ /email-blob}" \
  "${JMAP_READ_CHECKS:+ /read-methods}" \
  "${JMAP_WRITE_CHECKS:+ /write-methods}" \
  "${JMAP_SUBMISSION_CHECKS:+ /submission}" \
  "${JMAP_FILTER_CHECKS:+ /filter}"
