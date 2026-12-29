# Dovecot JMAP Plugin

An open-source C99 JMAP (RFC 8620/8621) plugin and HTTP worker for Dovecot 2.4
on a self-hosted mail server.

!!! warning "Pre-release"
The plugin builds, passes CI and packages as Debian/Ubuntu `.deb` packages for
amd64 and arm64, but has been tested only against synthetic fixtures in
disposable containers. JMAP is disabled by default (`jmap_enabled = no`);
review TLS, authentication and listener settings before enabling it, and do not
deploy a development build onto a real mail server.

## Status

| Area                                   | State                                              |
| -------------------------------------- | -------------------------------------------------- |
| Repository settings, ruleset, CI, docs | Configured                                         |
| Dovecot 2.4 module and settings ABI    | Builds and passes CTest                            |
| JMAP protocol implementation           | Session, mail, blob, filter and submission methods |
| Synthetic Docker verification          | 13 CTest + 48 pytest cases, >90% line coverage     |
| Debian packaging                       | amd64/arm64 `.deb`, lintian clean, build attested  |

## Start here

- [Installation](installation.md) - build, package layout and prerequisites
- [Configuration](configuration.md) - disabled-by-default config file
- [Usage](usage.md) - starting the worker and exercising JMAP methods
- [Architecture](development/architecture.md) - design and boundaries
- [Roadmap](roadmap.md) - milestone and issue map
