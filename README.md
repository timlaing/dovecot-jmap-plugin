# dovecot-jmap-plugin

[![CI](https://github.com/timlaing/dovecot-jmap-plugin/actions/workflows/ci.yml/badge.svg)](https://github.com/timlaing/dovecot-jmap-plugin/actions/workflows/ci.yml)
[![Docs](https://github.com/timlaing/dovecot-jmap-plugin/actions/workflows/docs.yml/badge.svg)](https://timlaing.github.io/dovecot-jmap-plugin/)

An open-source C plugin and HTTP worker adding [JMAP](https://jmap.io/)
(RFC 8620/8621) support to [Dovecot](https://www.dovecot.org/) 2.4 on a
self-hosted mail server.

Installing the `.deb` enables JMAP on a loopback-only listener
(`jmap_enabled = yes`, `127.0.0.1:8080`) via a package-managed drop-in and
enables/starts `dovecot-jmap-http.service` on systemd hosts. This is an intentional
owner-approved change from the R00-R15 fail-closed default; configure a TLS
reverse proxy in front of the loopback listener for remote access. No web server
or SMTP sink is installed or enabled automatically.

## Project status

- Core JMAP session, mailbox, email, thread, blob, filter and submission
  methods are implemented, along with Dovecot auth-client authentication and
  file-backed state.
- Debian packaging is validated by CI (`lintian --fail-on error`) for amd64 and
  arm64; line coverage is above 90%.
- Release `2026.12.1` (`v2026.12.1`) provides attested amd64 and arm64 `.deb` packages.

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
