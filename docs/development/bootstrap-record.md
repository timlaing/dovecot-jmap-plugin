# Bootstrap record

Verification record for [R00 - Bootstrap repository scaffold and settings](https://github.com/timlaing/dovecot-jmap-plugin/issues/1).

| Item                 | Value                                                      |
| -------------------- | ---------------------------------------------------------- |
| Repository           | <https://github.com/timlaing/dovecot-jmap-plugin> (public) |
| Owner                | `timlaing`                                                 |
| Git author           | Tim Laing `<11019084+timlaing@users.noreply.github.com>`   |
| Scaffold root commit | direct-main exception, recorded on R00                     |
| Default branch       | `main`                                                     |

## Issue map

`scripts/bootstrap-roadmap.sh` seeds `R00`-`R15` idempotently across milestones
`0.1`, `0.2`, `0.3` and `1.0`. `scripts/check-roadmap.py` verifies one issue per
ID, the `roadmap` label, the milestone and a cycle-free dependency graph. The
seeded map is:

| ID  | Issue                                                            | Milestone | Depends on |
| --- | ---------------------------------------------------------------- | --------- | ---------- |
| R00 | [#1](https://github.com/timlaing/dovecot-jmap-plugin/issues/1)   | 0.1       | -          |
| R01 | [#2](https://github.com/timlaing/dovecot-jmap-plugin/issues/2)   | 0.1       | R00        |
| R02 | [#3](https://github.com/timlaing/dovecot-jmap-plugin/issues/3)   | 0.1       | R01        |
| R03 | [#4](https://github.com/timlaing/dovecot-jmap-plugin/issues/4)   | 0.1       | R02        |
| R04 | [#5](https://github.com/timlaing/dovecot-jmap-plugin/issues/5)   | 0.1       | R03        |
| R05 | [#6](https://github.com/timlaing/dovecot-jmap-plugin/issues/6)   | 0.2       | R04        |
| R06 | [#7](https://github.com/timlaing/dovecot-jmap-plugin/issues/7)   | 0.2       | R05        |
| R07 | [#8](https://github.com/timlaing/dovecot-jmap-plugin/issues/8)   | 0.2       | R06        |
| R08 | [#9](https://github.com/timlaing/dovecot-jmap-plugin/issues/9)   | 0.2       | R07        |
| R09 | [#10](https://github.com/timlaing/dovecot-jmap-plugin/issues/10) | 0.2       | R08        |
| R10 | [#11](https://github.com/timlaing/dovecot-jmap-plugin/issues/11) | 0.3       | R07        |
| R11 | [#12](https://github.com/timlaing/dovecot-jmap-plugin/issues/12) | 0.3       | R04        |
| R12 | [#13](https://github.com/timlaing/dovecot-jmap-plugin/issues/13) | 0.3       | R04        |
| R13 | [#14](https://github.com/timlaing/dovecot-jmap-plugin/issues/14) | 1.0       | R01, R12   |
| R14 | [#15](https://github.com/timlaing/dovecot-jmap-plugin/issues/15) | 1.0       | R12, R13   |
| R15 | [#16](https://github.com/timlaing/dovecot-jmap-plugin/issues/16) | 1.0       | R09-R14    |

## Repository settings

| Setting                              | State                                                                                                                               |
| ------------------------------------ | ----------------------------------------------------------------------------------------------------------------------------------- |
| Visibility / default branch          | Public / `main`                                                                                                                     |
| Issues / Projects / Wiki             | Enabled / Enabled / Disabled                                                                                                        |
| Merge methods                        | Squash only; auto-merge enabled; merged branches deleted automatically                                                              |
| Topics                               | dovecot, dovecot-plugin, jmap, email, imap, c, self-hosted                                                                          |
| Secret scanning + push protection    | Enabled                                                                                                                             |
| Dependabot alerts + security updates | Enabled                                                                                                                             |
| Private vulnerability reporting      | Enabled                                                                                                                             |
| Actions workflow permissions         | Default read-only; Actions cannot create/approve PRs                                                                                |
| Ruleset `main protection`            | Active: PR required, `CI / gate` required, strict up-to-date, review-thread resolution, no force push, no deletion, 0 bypass actors |

## CI and checks

- Required status check on `main`: `CI / gate` only.
- All GitHub Actions references are pinned to full commit SHAs.
- Docker verification (Ubuntu 26.04 / Dovecot 2.4.2): CMake Debug build,
  CTest `module-abi`, CPack DEB build and `lintian --fail-on error` passed.

## Local tooling baseline

- `shellcheck scripts/*.sh`, `actionlint`, `yamllint .`,
  `markdownlint-cli2`, `uv run --locked --no-build mkdocs build --strict`: pass.
- `.opencode/` copied and adapted from `~/Repos/pyicloud`, secrets stripped,
  kept local and gitignored.

## Not configured yet

Codecov, SonarQube Cloud, Scorecard, Release Drafter, dependency review and
CodeRabbit/Copilot reviews are skeletons or unconfigured until owner
authorization (R14). No check above is marked working before it passes on
GitHub.
