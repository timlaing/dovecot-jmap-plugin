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
| `/usr/lib/systemd/system/dovecot-jmap-http.service`        | Opt-in systemd unit for the worker     |
| `/etc/apache2/conf-available/dovecot-jmap-proxy.conf`      | Disabled-by-default Apache TLS include |
| `/etc/nginx/snippets/dovecot-jmap-proxy.conf`              | Disabled-by-default nginx TLS include  |
| `/usr/share/lintian/overrides/dovecot-jmap-plugin`         | Lintian overrides                      |
| `/usr/share/doc/dovecot-jmap-plugin/`                      | Copyright and changelogs               |

## Enabling the systemd unit

`dovecot-jmap-http.service` runs the standalone worker with
`/usr/lib/dovecot/dovecot-jmap-http -c /etc/dovecot/dovecot.conf`, ordered
`After=dovecot.service` with `Wants=dovecot.service` and `Restart=on-failure`.

Unit enablement follows `doveconf jmap_enabled` on fresh install and preserves
an administrator's manual `systemctl disable` or `systemctl mask` on upgrades:

- Fresh install (`jmap_enabled = no`): the unit stays disabled and stopped.
- Fresh install (`jmap_enabled = yes`): `postinst` enables and starts the unit.
- Upgrade or `dpkg-reconfigure`: an enabled unit with `jmap_enabled = yes` is
  restarted so binary upgrades and configuration changes take effect. A unit
  that `jmap_enabled = no` disabled by policy is re-enabled and started when
  `jmap_enabled` is set to `yes`; a genuine manual `systemctl disable` or
  `systemctl mask` is preserved.
- Any configure with `jmap_enabled = no`: `postinst` stops and disables the
  unit regardless of prior enablement.

On removal, `prerm` stops and disables the unit; `postrm` clears the
`deb-systemd-helper` state only on `purge`, so ordinary removal retains that
state. To enable JMAP after a manual `systemctl disable`, enable it explicitly:

```sh
systemctl enable --now dovecot-jmap-http.service
```

## Reverse-proxy includes

Remote TLS termination is required because HTTP Basic credentials are accepted
only on the loopback listener by default. The package ships reusable snippets
that are **disabled by default**; installing `apache2` or `nginx` does not
change any active vhost or server block.

### Apache

```sh
a2enmod proxy proxy_http headers
apache2ctl configtest
```

Include the file inside the chosen TLS `<VirtualHost>` only:

```apache
<VirtualHost *:443>
    ServerName jmap.example.invalid
    SSLEngine on
    # ... TLS certificate and other site directives ...
    Include conf-available/dovecot-jmap-proxy.conf
</VirtualHost>

<VirtualHost *:80>
    ServerName jmap.example.invalid
    # Deliberately no JMAP include: never proxy Basic auth over plaintext.
</VirtualHost>
```

Do **not** run `a2enconf dovecot-jmap-proxy`. `conf-enabled/*.conf` is loaded
at server scope and Apache's default `ProxyPassInherit On` propagates
`ProxyPass` rules to plain-HTTP port-80 vhosts, leaking Basic credentials. The
snippet sets `ProxyPassInherit Off` inside the including vhost, forwards
`Host`/`X-Forwarded-For`/`X-Forwarded-Proto`, and disables compression on the
SSE route.

### nginx

Include the file inside the chosen TLS `server {}` only:

```nginx
server {
    listen 443 ssl;
    server_name jmap.example.invalid;
    # ... TLS certificate and other site directives ...
    include snippets/dovecot-jmap-proxy.conf;
}

server {
    listen 80;
    server_name jmap.example.invalid;
    # Deliberately no JMAP include; redirect to HTTPS instead.
    return 301 https://$host$request_uri;
}
```

Do **not** include it in `http {}` (nginx rejects `location` blocks there) or
in a plain-HTTP `server` block. The snippet forwards `Host`, `X-Real-IP`,
`X-Forwarded-For` and `X-Forwarded-Proto`, uses HTTP/1.1, and disables
buffering, caching and the `Connection` header on `/jmap/eventsource/` so SSE
streams. Both proxy timeouts exceed the maximum `jmap_io_timeout_msecs`.

Both snippets assume `jmap_url_prefix = /jmap/` (the compiled default). If you
set a custom `jmap_url_prefix`, keep the `/.well-known/jmap` discovery mapping
and its Apache backend target unchanged (the worker always serves that fixed
path and redirects to `${jmap_url_prefix}session`), and update only the
prefix-dependent paths in your copy of the snippet:

- Apache: the `/jmap/` `ProxyPass`/`ProxyPassReverse` mapping and the
  `<Location /jmap/eventsource/>` mapping (and its target URL).
- nginx: `location /jmap/` and `location /jmap/eventsource/`.

The nginx `/jmap/` location sets `client_max_body_size 10m;` to match the
worker's default `jmap_max_request_size` (10 MiB). When you raise
`jmap_max_request_size`, raise `client_max_body_size` to the same value so
uploads reach the worker instead of being rejected with 413 by nginx.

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
