# dovecot-jmap-plugin

[![CI](https://github.com/timlaing/dovecot-jmap-plugin/actions/workflows/ci.yml/badge.svg)](https://github.com/timlaing/dovecot-jmap-plugin/actions/workflows/ci.yml)
[![Docs](https://github.com/timlaing/dovecot-jmap-plugin/actions/workflows/docs.yml/badge.svg)](https://timlaing.github.io/dovecot-jmap-plugin/)

An open-source C plugin and HTTP worker adding [JMAP](https://jmap.io/)
(RFC 8620/8621) support to [Dovecot](https://www.dovecot.org/) 2.4 on a
self-hosted mail server.

> **Pre-release.** The plugin builds, passes CI and packages as a Debian/Ubuntu
> `.deb`, but has only been tested against synthetic fixtures in disposable
> containers. JMAP is disabled by default (`jmap_enabled = no`); review TLS,
> authentication and listener settings before enabling it, and do not deploy a
> development build on a real mail server.

## Project status

- Core JMAP session, mailbox, email, thread, blob, filter and submission
  methods are implemented, along with Dovecot auth-client authentication and
  file-backed state.
- Debian packaging is validated by CI (`lintian --fail-on error`) for amd64 and
  arm64; line coverage is above 90%.
- Release `2026.12.1` is prepared as an unpublished draft with attested
  `.deb` packages.

## Supported versions

| Item     | Support                                             |
| -------- | --------------------------------------------------- |
| Dovecot  | 2.4.2 and later in the 2.4 series                   |
| Language | C99                                                 |
| Build    | CMake 3.19+, GCC/Clang with `-Wall -Wextra -Werror` |
| CI OS    | Ubuntu 26.04 (`dovecot-dev`), amd64 and arm64       |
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
