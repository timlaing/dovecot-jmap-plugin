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

## Identity and blob persistence (Maildir backend)

- Mailbox IDs are derived from Dovecot's 128-bit mailbox GUID
  (`MAILBOX_METADATA_GUID`), which persists across rename and worker restart;
  deleting and recreating a mailbox produces a distinct GUID.
- Email IDs and `blobId`s are SHA-256 prefixes of Dovecot's per-message GUID
  (`MAIL_FETCH_GUID`, Maildir file identity). On backends without a stored
  message GUID, the deterministic fallback is `<mailbox GUID>:<UID>`;
  UIDVALIDITY reset or index rebuild recovery therefore depends on Dovecot's
  native GUID/UID persistence, and no separate ID database is maintained.
- Uploaded blobs are stored in an account-scoped, mode-0700 directory under
  Dovecot's `state_dir` / `base_dir`, hashed by opaque account ID, and expire
  after one hour. Identical bytes uploaded by different accounts never share
  a directory or blob lookup path.

Thread counts are currently approximated 1:1 with messages and MIME body
values are bounded text snapshots; active HTML is never rendered or fetched.
