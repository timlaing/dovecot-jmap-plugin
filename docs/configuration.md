# Configuration

`jmap.conf` is installed as `/etc/dovecot/conf.d/95-jmap.conf` and is a
Debian conffile (preserved on package upgrades). Custom settings are registered
by `lib25_jmap_settings.so` in `/usr/lib/dovecot/modules/settings` using
Dovecot's 2.4 settings parser framework and `jmap_settings_set_infos[]`.

All JMAP behaviour is disabled by default (`jmap_enabled = no`). The HTTP
worker refuses to serve requests unless `jmap_enabled = yes` is set explicitly.

## Settings

| Setting                        | Type    | Default        | Range / validation                                                                                      | Purpose                                                          |
| ------------------------------ | ------- | -------------- | ------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------- |
| `jmap_enabled`                 | bool    | `no`           | `yes` / `no`                                                                                            | Global kill switch; fail closed                                  |
| `jmap_url_prefix`              | string  | `/jmap/`       | starts and ends with `/`, no `..`, `?`, `#`, <= 128 B                                                   | Base path for session/API endpoints                              |
| `jmap_max_request_size`        | size    | `10485760`     | `1024`..`104857600`                                                                                     | Maximum HTTP request body in bytes                               |
| `jmap_max_calls_per_request`   | uint    | `64`           | `1`..`1024`                                                                                             | Maximum method calls per request                                 |
| `jmap_max_concurrent_requests` | uint    | `16`           | `1`..`256`                                                                                              | Per-worker concurrency cap                                       |
| `jmap_auth_socket`             | string  | `""` (default) | <= 512 B                                                                                                | Auth client socket path override                                 |
| `jmap_listen`                  | string  | `127.0.0.1`    | non-empty, <= 128 B                                                                                     | Loopback/listener bind address                                   |
| `jmap_port`                    | in_port | `8080`         | `1`..`65535`                                                                                            | TCP listener port                                                |
| `jmap_unix_socket`             | string  | `""`           | empty = TCP mode; else absolute path, <= 107 B (Linux `sun_path - 1`), no trailing `/` or control chars | Local Unix domain socket listener path                           |
| `jmap_unix_socket_group`       | string  | `dovecot`      | non-empty name, <= 32 B                                                                                 | Group set on the Unix socket (mode `0660`)                       |
| `jmap_submission_sink`         | string  | `""`           | <= 512 B                                                                                                | Container-local SMTP sink for synthetic tests                    |
| `jmap_io_timeout_msecs`        | uint    | `30000`        | `1000`..`300000`                                                                                        | HTTP read/write timeout                                          |
| `jmap_audit_log`               | bool    | `yes`          | `yes` / `no`                                                                                            | Structured audit logging                                         |
| `jmap_allow_plain_auth`        | bool    | `no`           | `yes` / `no`                                                                                            | Permit non-loopback listener only behind trusted TLS termination |

Invalid values are rejected at configuration load time by `doveconf`, before
the worker starts.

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
