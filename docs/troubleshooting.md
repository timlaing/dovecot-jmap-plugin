# Troubleshooting

## CMake cannot find Dovecot headers

Ensure `dovecot-dev` is installed and provides `dovecot/lib.h` and
`dovecot/config.h`. Prefer the [development container](development/testing.md)
(Ubuntu 26.04) over local macOS builds.

## ABI version mismatch

Dovecot checks `jmap_plugin_version` against `DOVECOT_ABI_VERSION`. Rebuild
against the headers of the target Dovecot 2.4 release; CI enforces
`dovecot-core >= 2.4.2`.

## `lintian` errors on the Debian package

Reproduce inside `dev/compose.yml` and fix the packaging metadata rather than
disabling the check. Never use `--no-verify` or bypass CI.
