# dovecot-jmap-plugin

[![CI](https://github.com/timlaing/dovecot-jmap-plugin/actions/workflows/ci.yml/badge.svg)](https://github.com/timlaing/dovecot-jmap-plugin/actions/workflows/ci.yml)
[![Docs](https://github.com/timlaing/dovecot-jmap-plugin/actions/workflows/docs.yml/badge.svg)](https://timlaing.github.io/dovecot-jmap-plugin/)

An open-source C plugin scaffold for [Dovecot](https://www.dovecot.org/) 2.4
intended to implement [JMAP](https://jmap.io/) support on a self-hosted mail
server.

> **Pre-release scaffold.** Nothing is installable as a working JMAP
> implementation yet. The module builds and packages cleanly, but registers no
> endpoints, hooks or settings and fails closed. Do not load it on a production
> mail server.

## Project status

- Repository settings, CI, documentation site, release automation and
  AI-agent rules are initialised.
- `src/jmap-plugin.c` is a Dovecot 2.4 module skeleton exporting the ABI
  symbols; no JMAP protocol code exists yet.
- Debian packaging is validated by CI (`lintian --fail-on error`).
- Supported versions below are **targets**, not verified feature claims.

## Targets (not yet verified)

| Item     | Target                                              |
| -------- | --------------------------------------------------- |
| Dovecot  | 2.4.2 and later in the 2.4 series                   |
| Language | C99                                                 |
| Build    | CMake 3.19+, GCC/Clang with `-Wall -Wextra -Werror` |
| CI OS    | Ubuntu 26.04 (`dovecot-dev`)                        |
| Package  | Debian/Ubuntu `.deb` via CPack                      |

## Development

- [Documentation](https://timlaing.github.io/dovecot-jmap-plugin/)
- [Architecture](docs/development/architecture.md) · [Roadmap](docs/roadmap.md)
- [Contributing](CONTRIBUTING.md) · [Testing](docs/development/testing.md)
- [Security policy](SECURITY.md) · [Support](SUPPORT.md)

Never develop or test against real mailboxes, credentials or server data. Use
synthetic fixtures only.

## Licence

MIT for this plugin's own code; see [LICENSE](LICENSE) and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Dovecot is licensed
separately by its own project.
