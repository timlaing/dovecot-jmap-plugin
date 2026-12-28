# Dovecot JMAP Plugin

A pre-release scaffold for an open-source C99 Dovecot 2.4 plugin intended to
implement JMAP on a self-hosted mail server.

!!! warning "Pre-release scaffold"
The module builds and packages cleanly but registers no JMAP endpoints,
hooks or settings. Do not load it on a production mail server.

## Status

| Area                                   | State                            |
| -------------------------------------- | -------------------------------- |
| Repository settings, ruleset, CI, docs | Configured                       |
| Dovecot 2.4 module ABI skeleton        | Builds and passes CTest          |
| Debian packaging                       | Built and checked with `lintian` |
| JMAP protocol implementation           | Not started                      |

## Start here

- [Installation](installation.md) - build and package layout (no active endpoints)
- [Configuration](configuration.md) - disabled-by-default config file
- [Architecture](development/architecture.md) - planned design and boundaries
- [Roadmap](roadmap.md) - milestone and issue map
