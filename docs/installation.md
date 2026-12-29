# Installation

!!! warning "Pre-release"
Installing this package does not enable JMAP. JMAP is disabled by default
(`jmap_enabled = no`); the worker has been verified only against synthetic
fixtures in disposable containers. Do not deploy a development build onto a
real mail server.

## Prerequisites

- Ubuntu 26.04 (or equivalent) with Dovecot 2.4.2+
- `build-essential`, `cmake`, `dovecot-core`, `dovecot-dev`, `lintian`, `gzip`

## Build from source

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cpack --config build/CPackConfig.cmake -G DEB -B dist
lintian --fail-on error dist/*.deb
```

The package depends on `dovecot-core (>= 2.4.2)` and `libc6`, and is built for
both `amd64` and `arm64` in CI.

## Package contents

| Path                                                       | Purpose                                |
| ---------------------------------------------------------- | -------------------------------------- |
| `/usr/lib/dovecot/modules/lib25_jmap_plugin.so`            | Dovecot 2.4 plugin module              |
| `/usr/lib/dovecot/modules/settings/lib25_jmap_settings.so` | Settings module (`doveconf` parser)    |
| `/usr/lib/dovecot/dovecot-jmap-http`                       | HTTP worker (RPATH `/usr/lib/dovecot`) |
| `/etc/dovecot/conf.d/95-jmap.conf`                         | Disabled-by-default Debian conffile    |
| `/usr/share/lintian/overrides/dovecot-jmap-plugin`         | Lintian RUNPATH override               |
| `/usr/share/doc/dovecot-jmap-plugin/`                      | Copyright and changelogs               |

Use the [development container](development/testing.md) for all build and test
work. Configure the listener, TLS termination and authentication before setting
`jmap_enabled = yes` in `/etc/dovecot/conf.d/95-jmap.conf`.
