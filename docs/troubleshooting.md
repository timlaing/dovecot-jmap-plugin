# Troubleshooting

## CMake cannot find Dovecot headers

Ensure `dovecot-dev` is installed and provides `dovecot/lib.h` and
`dovecot/config.h`. Prefer the [development container](development/testing.md)
(Ubuntu 26.04) over local macOS builds; macOS compilation never proves Dovecot
ABI compatibility.

## ABI version mismatch

Dovecot checks `jmap_plugin_version` and `jmap_settings_version` against
`DOVECOT_ABI_VERSION`. Rebuild against the headers of the target Dovecot 2.4
release; CI enforces `dovecot-core >= 2.4.2`.

## `lintian` errors on the Debian package

Reproduce inside `dev/compose.yml` with `scripts/check-package.sh` and fix the
packaging metadata rather than disabling the check. Never use `--no-verify` or
bypass CI.

## `doveconf -n` rejects JMAP settings

Confirm `lib25_jmap_settings.so` is installed in
`/usr/lib/dovecot/modules/settings` and matches the running Dovecot ABI.
Settings are validated with bounds checks before the worker starts; correct
out-of-range values in `/etc/dovecot/conf.d/95-jmap.conf`.

## HTTP 503 "Service Unavailable"

`jmap_enabled` defaults to `no`. Enable it explicitly in `95-jmap.conf` and
restart `dovecot-jmap-http`. A 503 with `authOutage` means the Dovecot
auth-client socket is unreachable; check `jmap_auth_socket` and the Dovecot
auth process.

## HTTP 401 on valid credentials

The worker verifies credentials through Dovecot passdb and resolves the
canonical user via userdb. Check `dovecot.conf` passdb/userdb entries, the
auth socket permissions, and the `jmap audit` log lines (request ID and
outcome only; credentials are never logged). Identity cannot be supplied by
`X-JMAP-User` or JSON fields.

## Worker refuses to start on a non-loopback listener

HTTP Basic credentials are accepted on `127.0.0.1`/`::1` by default. For any
other bind address, terminate TLS on a trusted proxy and set
`jmap_allow_plain_auth = yes` explicitly. See [Security](security.md).

## HTTP 429 or `cannotCalculateChanges`

429 indicates the global or per-account concurrency cap was reached; reduce
client parallelism or raise `jmap_max_concurrent_requests` within bounds.
`cannotCalculateChanges` means the requested `sinceState` snapshot is no longer
in the bounded per-account journal; fetch a fresh state and resynchronize.

## Integration or coverage failures in CI

Run the same commands inside the container:

```sh
scripts/check.sh
scripts/check-static-analysis.sh
scripts/check-package.sh
scripts/check-coverage.sh
python3 -m pytest -q tests/integration
```

Every check must execute with real inputs; never mark a skipped or stubbed
check as passing.
