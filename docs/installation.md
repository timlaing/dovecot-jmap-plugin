# Installation

!!! warning "Scaffold only"
Installing this package does not enable any JMAP endpoint. It is intended
for development and CI verification in a synthetic container.

## Prerequisites

- Ubuntu 26.04 (or equivalent) with Dovecot 2.4.2+
- `build-essential`, `cmake`, `dovecot-core`, `dovecot-dev`, `lintian`

## Build from source

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cpack --config build/CPackConfig.cmake -G DEB -B dist
lintian --fail-on error dist/*.deb
```

## Package contents

| Path                                            | Purpose                      |
| ----------------------------------------------- | ---------------------------- |
| `/usr/lib/dovecot/modules/lib25_jmap_plugin.so` | Dovecot 2.4 module skeleton  |
| `/etc/dovecot/conf.d/95-jmap.conf`              | Disabled-by-default conffile |

Use the [development container](development/testing.md) for all build and test
work; do not install development builds onto a real mail server.
