# Configuration

`jmap.conf` is installed as `/etc/dovecot/conf.d/95-jmap.conf` and is a
Debian conffile (preserved on package upgrades). Custom settings are registered
by `lib25_jmap_settings.so` in `/usr/lib/dovecot/modules/settings` using
Dovecot's 2.4 settings parser framework and `jmap_settings_set_infos[]`.

On package install, `postinst` writes the non-conffile drop-in
`/etc/dovecot/conf.d/90-jmap-package-defaults.conf` with `jmap_enabled = yes`
on loopback `127.0.0.1:8080`, `jmap_allow_plain_auth = no`, autodetected
`jmap_auth_socket` and unset `jmap_submission_sink`; `prerm` removes it before
`dovecot-core` restart triggers on removal. The Debian conffile
`/etc/dovecot/conf.d/95-jmap.conf` ships with all plugin directives commented
out and is never modified by maintainer scripts. Because Dovecot loads `95-`
after `90-`, local edits to `95-jmap.conf` override the drop-in: setting
`jmap_enabled = no` locally disables JMAP across upgrades. This is an
intentional owner-approved behaviour change from the R00-R15 fail-closed
default; the compiled C default remains `jmap_enabled = false` for standalone
worker runs without configuration. The HTTP worker refuses to serve requests
unless `jmap_enabled = yes` is set explicitly.
Maintainer scripts check `doveconf jmap_enabled` before enabling or starting
the unit, preserve admin disable/mask state on upgrades, and honour
policy-rc.d. Installation provisions sticky mode-1777 JMAP upload/state
parent dirs under Dovecot's `state_dir` so privilege-dropped mail users can
create mode-0700 per-account subdirectories.

## Settings

| Setting                        | Type    | Default        | Range / validation                                                                                      | Purpose                                                            |
| ------------------------------ | ------- | -------------- | ------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------ |
| `jmap_enabled`                 | bool    | `no`           | `yes` / `no`                                                                                            | Global kill switch; `yes` in the packaged drop-in on fresh install |
| `jmap_url_prefix`              | string  | `/jmap/`       | starts and ends with `/`, no `..`, `?`, `#`, <= 128 B                                                   | Base path for session/API endpoints                                |
| `jmap_max_request_size`        | size    | `10485760`     | `1024`..`104857600`                                                                                     | Maximum HTTP request body in bytes                                 |
| `jmap_max_calls_per_request`   | uint    | `64`           | `1`..`1024`                                                                                             | Maximum method calls per request                                   |
| `jmap_max_concurrent_requests` | uint    | `16`           | `1`..`256`                                                                                              | Per-worker concurrency cap                                         |
| `jmap_auth_socket`             | string  | `""` (default) | <= 512 B                                                                                                | Auth client socket path override                                   |
| `jmap_listen`                  | string  | `127.0.0.1`    | non-empty, <= 128 B                                                                                     | Loopback/listener bind address                                     |
| `jmap_port`                    | in_port | `8080`         | `1`..`65535`                                                                                            | TCP listener port                                                  |
| `jmap_unix_socket`             | string  | `""`           | empty = TCP mode; else absolute path, <= 107 B (Linux `sun_path - 1`), no trailing `/` or control chars | Local Unix domain socket listener path                             |
| `jmap_unix_socket_group`       | string  | `dovecot`      | non-empty name, <= 32 B                                                                                 | Group set on the Unix socket (mode `0660`)                         |
| `jmap_submission_sink`         | string  | `""`           | <= 512 B                                                                                                | Container-local SMTP sink for synthetic tests                      |
| `jmap_io_timeout_msecs`        | uint    | `30000`        | `1000`..`300000`                                                                                        | HTTP read/write timeout                                            |
| `jmap_audit_log`               | bool    | `yes`          | `yes` / `no`                                                                                            | Structured audit logging                                           |
| `jmap_allow_plain_auth`        | bool    | `no`           | `yes` / `no`                                                                                            | Permit non-loopback listener only behind trusted TLS termination   |
| `jmap_cors_origins`            | string  | `""`           | empty or <= 16 comma-separated exact HTTPS origins                                                      | Browser CORS allowlist; empty disables CORS (fail closed)          |

Invalid values are rejected at configuration load time by `doveconf`, before
the worker starts.

## CORS origin allowlist (`jmap_cors_origins`)

CORS is disabled by default (`jmap_cors_origins = ""`): the worker emits no
`Access-Control-*` headers and rejects `OPTIONS` preflight. To allow a
browser-based client on another origin, set a comma-separated list of exact
lowercase HTTPS origins (scheme, host and optional port, no path, query,
fragment, userinfo or wildcard). Hosts may be DNS names, IPv4 literals or
bracketed canonical IPv6 literals such as `https://[::1]:8443`, for example:

```ini
jmap_cors_origins = https://client.example.invalid, https://app.example.invalid:8443, https://[::1]:8443
```

Limits: at most 16 origins, 267 bytes per origin and 4096 bytes for the whole
value; duplicates and wildcards (`*`, `https://*.example.invalid`) are rejected.
Only an exact `Origin` header match is accepted; `http://` origins, IPv6 zone
IDs and non-canonical IPv6 spellings are rejected, and browsers send lowercase
canonical origins (a configured port must therefore match what the browser
sends, e.g. omit `:443`).

When configured, an allowed-origin `OPTIONS` preflight for `/.well-known/jmap`
or `/jmap/*` returns `204 No Content` with `Access-Control-Allow-Origin:
<origin>`, `Access-Control-Allow-Methods: GET, POST, OPTIONS`,
`Access-Control-Allow-Headers: Authorization, Content-Type`,
`Access-Control-Allow-Credentials: true`, `Access-Control-Max-Age: 600` and
`Vary: Origin`. All responses for allowed origins (including 401, 400, 429,
503 and SSE) carry `Vary: Origin`, `Access-Control-Allow-Origin` and
`Access-Control-Allow-Credentials`. For early parse/timeout errors (400, 408, 413) emitted before full parsing succeeds, the worker performs a best-effort
scan of already-received header bytes for a single allowed `Origin` and emits
the same CORS headers when one is found; disallowed, missing or ambiguous
origins receive no `Access-Control-*` headers and preflight fails with 405.
Exception: the concurrency-limit 503 at `accept()` is written before any
request bytes are read, so it emits `Vary: Origin` only (browsers surface that
saturation case as a CORS network error).

Proxy-level CORS must not duplicate or conflict with worker-level CORS: enable
CORS in one place only, so a proxy cannot append a second `Access-Control-*`
header set or reflect origins the worker rejected.

## Worker service and proxy alignment

The Debian package installs `dovecot-jmap-http.service`, which starts
`/usr/lib/dovecot/dovecot-jmap-http -c /etc/dovecot/dovecot.conf` after
`dovecot.service`. Its `postinst` script enables/starts the unit on fresh
install when `doveconf jmap_enabled` reports `yes`, restarts an enabled unit on
upgrades/reconfigure while preserving an admin `systemctl disable`/`mask`, and
always stops and disables the unit when `jmap_enabled = no`; `prerm` stops on
upgrade and stops/disables on removal.

The Apache and nginx snippets are Debian conffiles installed disabled in
`/etc/apache2/conf-available/dovecot-jmap-proxy.conf` and
`/etc/nginx/snippets/dovecot-jmap-proxy.conf`. Both target
`http://127.0.0.1:8080` and assume `jmap_url_prefix = /jmap/`; include them
only inside a TLS `<VirtualHost>` / `server {}`; see
[Installation](installation.md). If you override `jmap_listen`, `jmap_port` or
`jmap_url_prefix`, update your included proxy target and proxied paths to match
(the `/.well-known/jmap` redirect points to `${jmap_url_prefix}session`).
Keep `jmap_allow_plain_auth = no` unless a trusted TLS proxy terminates
connections for a non-loopback listener.

`jmap_io_timeout_msecs` defaults to `30000` ms (maximum `300000` ms). The
shipped proxy snippets use `ProxyTimeout 3600` / `timeout=3600` for Apache and
`proxy_read_timeout 3600s` for nginx, so SSE streams are not cut off by the
proxy before the worker's own timeout.

`jmap_max_request_size` defaults to `10485760` (10 MiB). The nginx snippet sets
`client_max_body_size 10m;` in its `/jmap/` location to match; raise both
together if larger uploads are configured, otherwise nginx returns 413 before
the request reaches the worker.

## Synthetic example

```ini
dovecot_config_version = 2.4.0
dovecot_storage_version = 2.4.0
mail_plugins = $mail_plugins jmap
jmap_enabled = yes
jmap_listen = 127.0.0.1
jmap_port = 8080
```

Terminate TLS in front of the loopback listener; never expose plain
credentials over an untrusted network. Never put credentials, real mailbox
paths or hostnames in configuration committed to this repository.

## Unix domain socket listener

For a reverse proxy on the same host, set `jmap_unix_socket` to an absolute
path of at most 107 bytes on Linux (`sun_path` is 108 bytes including the
terminating NUL). When set, the worker binds this Unix socket instead of TCP
(`jmap_listen`/`jmap_port` are ignored for binding), refuses to start if a
non-socket file already exists at that path, unlinks a stale socket on startup,
creates it with mode `0660` and the group named by `jmap_unix_socket_group`
(default `dovecot`), and unlinks only that socket inode on clean shutdown. The
TCP loopback / `jmap_allow_plain_auth` gate does not apply because filesystem
permissions are the local access control.

The worker must be able to set the socket group (via `CAP_CHOWN` or by running
in that group) and the named group must exist; otherwise it refuses to start
rather than silently leaving a root-owned socket. A restrictive `umask(0077)`
is used around the bind so there is no group/world-accessible window before
permissions are applied. Non-root deployments can set
`jmap_unix_socket_group` to a group the worker belongs to.

Add the proxy user (for example `www-data` or `nginx`) to the configured group
so it can connect to the socket, and terminate TLS at the proxy. Forward both
RFC 8620 discovery (`/.well-known/jmap`) and the API prefix (`/jmap/`):

```ini
jmap_enabled = yes
jmap_unix_socket = /run/dovecot/jmap.sock
jmap_unix_socket_group = dovecot
```

Apache (`mod_proxy`, TLS terminated by Apache):

```apache
ProxyPass "/.well-known/jmap" "unix:/run/dovecot/jmap.sock|http://127.0.0.1/.well-known/jmap"
ProxyPassReverse "/.well-known/jmap" "unix:/run/dovecot/jmap.sock|http://127.0.0.1/.well-known/jmap"
ProxyPass "/jmap/" "unix:/run/dovecot/jmap.sock|http://127.0.0.1/jmap/"
ProxyPassReverse "/jmap/" "unix:/run/dovecot/jmap.sock|http://127.0.0.1/jmap/"
```

nginx (`proxy_pass` to the Unix upstream, TLS terminated by nginx; the exact
location uses the URI-preserving form):

```nginx
location = /.well-known/jmap {
    proxy_pass http://unix:/run/dovecot/jmap.sock;
}

location /jmap/ {
    proxy_pass http://unix:/run/dovecot/jmap.sock:/jmap/;
}
```

TCP mode remains the default when `jmap_unix_socket` is empty; keep
`jmap_listen = 127.0.0.1` and `jmap_port = 8080` (or another loopback port) as
the documented TCP alternative.
