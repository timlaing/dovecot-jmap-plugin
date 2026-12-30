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

| Layer          | Tool                                                                                                            | Scope                                                                   |
| -------------- | --------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------- |
| Unit tests     | CTest                                                                                                           | Pure helpers, JSON framing, bounds, ABI symbols                         |
| Config checks  | yamllint, markdownlint-cli2, actionlint, shellcheck                                                             | Repository config and workflows                                         |
| Package checks | `cpack`, `lintian --fail-on error`, `dpkg-deb --contents`, `scripts/check-package.sh` under systemd PID 1 in CI | Debian package correctness and maintainer scripts                       |
| Worker smoke   | `scripts/smoke-worker.sh` (container-only)                                                                      | Dovecot auth/userdb, Basic auth, bounds, fail-closed                    |
| Integration    | `python3 -m pytest -q tests/integration` (container-only)                                                       | Dovecot auth/userdb, synthetic Maildir, mock SMTP sink, full JMAP flows |

`scripts/check.sh` reports an explicit `SKIP` for tooling unavailable locally;
CI installs all required tooling and does not skip those checks.

Quality integrations enabled after v1.0: `scripts/check-coverage.sh` builds
with gcov instrumentation (including counter flushes from forked request
children via `-DJMAP_GCOV_CHILD=ON`), runs CTest and the synthetic integration
suite, enforces a 90% line-coverage floor and generates Cobertura XML with
`gcovr`; the `Code quality` workflow uploads that XML to Codecov with OIDC
(`codecov/codecov-action`, `use_oidc: true`). SonarQube Cloud analyses
`src/` on push/PR using `sonar-project.properties`, and automatic
CodeRabbit/Copilot reviews run on pull requests.

The integration suite starts a disposable Dovecot instance, the built worker
and the container-only mock SMTP sink against synthetic users, Maildir fixtures
and passdb/userdb files under a temporary directory. It exercises session
discovery, authentication, fail-closed behavior, Mailbox/Email/Thread models,
read/write/filter methods, upload/download scoping and submission capture.
All processes and temporary directories are torn down after the run. The
`integration` job is part of `CI / gate` and uses no external network or real
mail data.

Live verification against a real Dovecot server is a separate owner-run
activity and is deliberately excluded from the implementation plan.
