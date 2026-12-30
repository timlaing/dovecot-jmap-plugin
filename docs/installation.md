# Installation

!!! note "Disabled by default"
Installing this package does not enable JMAP. Review TLS, authentication and
listener settings in `/etc/dovecot/conf.d/95-jmap.conf` before setting
`jmap_enabled = yes`.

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
both `amd64` and `arm64` in CI. It suggests `apache2` and `nginx`
as optional TLS-terminating reverse proxies: neither web server is installed,
enabled, or configured by the package. The administrator must explicitly choose
and configure one reverse proxy with TLS before exposing JMAP on a non-loopback
listener (`jmap_allow_plain_auth = no` restricts HTTP Basic credentials to
loopback).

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

## Local Unix socket proxy setup

To avoid a TCP listener on the same host, set
`jmap_unix_socket = /run/dovecot/jmap.sock` in `95-jmap.conf` and add the
Apache/nginx proxy user to `jmap_unix_socket_group` (default `dovecot`) so it
can use the `0660` socket. The named group must exist and the worker must be
able to set it (`CAP_CHOWN` or membership); otherwise the worker refuses to
start. Terminate TLS at the proxy and forward both `/.well-known/jmap` and
`/jmap/` to the Unix upstream, e.g. Apache
`ProxyPass "/.well-known/jmap" "unix:/run/dovecot/jmap.sock|http://127.0.0.1/.well-known/jmap"`
and `ProxyPass "/jmap/" "unix:/run/dovecot/jmap.sock|http://127.0.0.1/jmap/"`, or
nginx `location = /.well-known/jmap { proxy_pass http://unix:/run/dovecot/jmap.sock; }`
and `location /jmap/ { proxy_pass http://unix:/run/dovecot/jmap.sock:/jmap/; }`.
Leaving `jmap_unix_socket` empty keeps the default TCP listener
(`jmap_listen = 127.0.0.1`, `jmap_port = 8080`).
