# Testing

All implementation testing runs in a Docker container based on Ubuntu 26.04
with Dovecot 2.4.2+ development headers.

```sh
docker compose -f dev/compose.yml run --rm dev bash -lc '
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
  cmake --build build --parallel
  ctest --test-dir build --output-on-failure
  scripts/check.sh
'
```

## Test layers

| Layer              | Tool                                                      | Scope                                                |
| ------------------ | --------------------------------------------------------- | ---------------------------------------------------- |
| Unit tests         | CTest                                                     | Pure helpers, JSON framing, bounds, ABI symbols      |
| Config checks      | yamllint, markdownlint-cli2, actionlint, shellcheck       | Repository config and workflows                      |
| Package checks     | `cpack`, `lintian --fail-on error`, `dpkg-deb --contents` | Debian package correctness                           |
| Worker smoke       | `scripts/smoke-worker.sh` (container-only)                | Dovecot auth/userdb, Basic auth, bounds, fail-closed |
| Integration (R12+) | Synthetic Dovecot fixture + pytest in container           | HTTP worker, auth mock, maildir                      |

`scripts/check.sh` reports an explicit `SKIP` for tooling unavailable locally;
CI installs all required tooling and does not skip those checks.

Live verification against a real Dovecot server is a separate owner-run
activity and is deliberately excluded from the implementation plan.
