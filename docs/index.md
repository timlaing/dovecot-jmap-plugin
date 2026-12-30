# Dovecot JMAP Plugin

An open-source C99 JMAP (RFC 8620/8621) plugin and HTTP worker for Dovecot 2.4
on a self-hosted mail server.

!!! note "Enabled on install, loopback only"
The `.deb` writes a non-conffile drop-in
(`/etc/dovecot/conf.d/90-jmap-package-defaults.conf`) with `jmap_enabled = yes`
and `127.0.0.1:8080`, and enables/starts `dovecot-jmap-http.service` on systemd
hosts. This is an intentional owner-approved behaviour change from the
R00-R15 fail-closed default. Remote access requires an explicit TLS reverse
proxy; no web server or SMTP sink is enabled automatically. The compiled C
default remains `jmap_enabled = false` without configuration.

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
- [Configuration](configuration.md) - enabled loopback conffile and settings
- [Usage](usage.md) - running the worker and exercising JMAP methods
- [Architecture](development/architecture.md) - design and boundaries
- [Roadmap](roadmap.md) - milestone and issue map
