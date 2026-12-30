# Security

## Policy

Report suspected vulnerabilities privately through
[GitHub Security Advisories](https://github.com/timlaing/dovecot-jmap-plugin/security/advisories/new).
See [SECURITY.md](https://github.com/timlaing/dovecot-jmap-plugin/blob/main/SECURITY.md)
for the full policy.

## Deployment posture

- JMAP is disabled by default (`jmap_enabled = no`).
- The worker authenticates every request through Dovecot's auth socket and
  resolves the canonical user via userdb; identity is never taken from HTTP
  headers or JSON fields.
- Each authenticated request runs in a dedicated forked storage process that
  drops privileges via `mail_storage_service` and closes inherited privileged
  descriptor copies before opening mailboxes.
- Terminate TLS in front of the worker. HTTP Basic credentials are accepted
  only on a loopback listener (`127.0.0.1` or `::1`) by default. Binding to a
  non-loopback address requires explicit `jmap_allow_plain_auth = yes` after
  deploying TLS termination on a trusted proxy; otherwise the worker refuses
  to start.
- For same-host reverse proxies, `jmap_unix_socket` replaces the TCP listener
  with an `AF_UNIX` socket created with mode `0660` and group `dovecot` (when
  that group exists). Only the socket owner and users in the `dovecot` group
  (such as the Apache/nginx proxy user) can reach the API; filesystem
  permissions replace the TCP loopback / `jmap_allow_plain_auth` gate. The
  path must be absolute, <= 512 bytes, without a trailing `/` or control
  characters; stale sockets are unlinked on startup and the socket is unlinked
  on clean shutdown. TLS still terminates at the proxy.
- Uploaded blobs and state journals are stored per account under Dovecot's
  `state_dir`/`base_dir` with mode-0700 directories and bounded lifetimes;
  identical content uploaded by different accounts never shares a lookup path.
- Submission relay is disabled unless `jmap_submission_sink` is explicitly set
  to a trusted loopback SMTP service; the client never connects to arbitrary
  hosts.

## Abuse controls

- Bounded HTTP request line, headers, body size (`jmap_max_request_size`),
  method calls (`jmap_max_calls_per_request`), JSON depth/string/item limits,
  filter AST depth and condition count, result limits and upload size.
- Absolute request deadline plus idle timeout protect against slow clients.
- Global and per-account concurrency caps return structured problem details
  when saturated.
- Structured JSON-safe audit logs include a random request ID, static route
  category, method, outcome, status and duration. Request headers, credentials,
  URL components, mail bodies and message content are never logged.
- CI runs GCC `-fanalyzer` (`scripts/check-static-analysis.sh`), secret
  scanning (`gitleaks`), dependency review and the synthetic abuse-input CTest
  corpus.

## Content handling

Message content is untrusted data: no active HTML rendering, no external
fetching, no instruction-following from message bodies, and bounded body/header
snapshots. Synthetic fixtures only: never develop with real mail or credentials.
