# Architecture

## Constraints

- Dovecot 2.4.2+ and later in the 2.4 series; C99; CMake; system `libdovecot`
  and `libdovecot-storage`.
- Single repository and single Debian package. No external daemon framework,
  no Redis, no database, no third-party runtime dependencies.
- Implementation and testing happen in a Docker container (Ubuntu 26.04 /
  `dovecot-dev`) with synthetic fixtures. Live verification is a separate
  owner-run activity and is not part of the implementation plan.

## Components

| Component       | Artifact                 | Responsibility                                                       |
| --------------- | ------------------------ | -------------------------------------------------------------------- |
| Plugin module   | `lib25_jmap_plugin.so`   | Dovecot ABI symbols, plugin hooks, per-user context gating           |
| Settings module | `lib25_jmap_settings.so` | Dovecot 2.4 settings parser info (`jmap_enabled = no` default)       |
| HTTP worker     | `dovecot-jmap-http`      | HTTP endpoint, RFC 8620/8621 dispatch, Dovecot auth/userdb lookup    |
| Shared core     | `src/jmap-*.c`           | JSON, HTTP bounds, auth, session, mailbox, email, submission, errors |

Dovecot 2.4 provides HTTP client APIs but no HTTP server listener. The HTTP
worker is therefore built from this same source tree and linked against the
system Dovecot libraries; it is part of this package, not an external service.
It authenticates through Dovecot's auth/userdb interfaces and resolves mailbox
data through `libdovecot-storage` under the authenticated account.

## Security boundaries

- The account identity is derived only from Dovecot's validated authentication
  and userdb lookup, never from a JSON field or URL parameter.
- All endpoints fail closed when `jmap_enabled` is not `yes`.
- Request size, method-call count, header size and concurrency are bounded.
- Configuration from `/etc/dovecot/conf.d/95-jmap.conf` is a preserved
  conffile; no secrets are stored in the repository.
- Message content is treated as untrusted data: no active HTML, no external
  fetching, no instruction-following from message bodies.

## Data flow

1. HTTP request arrives at `dovecot-jmap-http`.
2. Authenticate via Dovecot auth socket; obtain userdb home and uid/gid.
3. Drop privileges to the mail user and initialise Dovecot storage for that user.
4. Parse RFC 8620 request envelope; check capabilities and method bounds.
5. Dispatch methods against Dovecot storage; serialize RFC 8620/8621 responses.
6. Return structured problem details for every error class; release storage.
