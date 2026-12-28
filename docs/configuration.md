# Configuration

`jmap.conf` is installed as `/etc/dovecot/conf.d/95-jmap.conf` and is a
Debian conffile (preserved on package upgrades). Custom settings are registered
by `lib25_jmap_settings.so` in `/usr/lib/dovecot/modules/settings` using
Dovecot's 2.4 settings parser framework and `jmap_settings_set_infos[]`.

All JMAP behaviour is disabled by default (`jmap_enabled = no`). The HTTP
worker refuses to serve requests unless `jmap_enabled = yes` is set explicitly.

## Settings

| Setting                        | Type    | Default        | Range / validation                                    | Purpose                                                                 |
| ------------------------------ | ------- | -------------- | ----------------------------------------------------- | ----------------------------------------------------------------------- |
| `jmap_enabled`                 | bool    | `no`           | `yes` / `no`                                          | Global kill switch; fail closed                                         |
| `jmap_url_prefix`              | string  | `/jmap/`       | starts and ends with `/`, no `..`, `?`, `#`, <= 128 B | Base path for session/API endpoints                                     |
| `jmap_max_request_size`        | size    | `10485760`     | `1024`..`104857600`                                   | Maximum HTTP request body in bytes                                      |
| `jmap_max_calls_per_request`   | uint    | `64`           | `1`..`1024`                                           | Maximum method calls per request                                        |
| `jmap_max_concurrent_requests` | uint    | `16`           | `1`..`256`                                            | Per-worker concurrency cap                                              |
| `jmap_auth_socket`             | string  | `""` (default) | <= 512 B                                              | Auth client socket path override                                        |
| `jmap_listen`                  | string  | `127.0.0.1`    | non-empty, <= 128 B                                   | Loopback/listener bind address                                          |
| `jmap_port`                    | in_port | `8080`         | `1`..`65535`                                          | Listener port                                                           |
| `jmap_submission_sink`         | string  | `""`           | <= 512 B                                              | Container-local SMTP sink for synthetic tests                           |
| `jmap_io_timeout_msecs`        | uint    | `30000`        | `1000`..`300000`                                      | HTTP read/write timeout                                                 |
| `jmap_audit_log`               | bool    | `yes`          | `yes` / `no`                                          | Structured audit logging                                                |
| `jmap_staged_features`         | bool    | `no`           | `yes` / `no`                                          | Stage mail/submission capabilities for synthetic conformance tests only |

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
