# Security

## Policy

Report suspected vulnerabilities privately through
[GitHub Security Advisories](https://github.com/timlaing/dovecot-jmap-plugin/security/advisories/new).
See [SECURITY.md](https://github.com/timlaing/dovecot-jmap-plugin/blob/main/SECURITY.md)
for the full policy.

## Deployment posture

- On package install, JMAP is enabled on loopback only (`jmap_enabled = yes`,
  `127.0.0.1:8080`) via the non-conffile drop-in
  `/etc/dovecot/conf.d/90-jmap-package-defaults.conf`, and
  `dovecot-jmap-http.service` is enabled and started. This is an intentional
  owner-approved behaviour change from the R00-R15 fail-closed default; the
  compiled C default remains `jmap_enabled = false` without configuration.
  The conffile `/etc/dovecot/conf.d/95-jmap.conf` loads after the drop-in and is
  preserved on upgrades, so setting `jmap_enabled = no` locally disables JMAP
  across upgrades. Upgrades preserve an admin manual `systemctl disable` or
  `systemctl mask`, and `jmap_enabled = no` always stops and disables the unit.
  `prerm` stops on upgrade and stops and disables on removal.
- The package does not install or enable a web server, TLS reverse proxy or
  SMTP submission sink; remote access requires explicit TLS reverse-proxy
  configuration in front of the loopback listener.
- Apache and nginx reverse-proxy snippets ship disabled in `conf-available`
  and `snippets` and never modify active virtual hosts or server blocks during
  installation.
  Include them **only** inside a TLS `<VirtualHost>` / `server {}`. Never run
  `a2enconf dovecot-jmap-proxy`: server-scope `ProxyPass` rules with Apache's
  default `ProxyPassInherit On` would propagate to plain-HTTP port-80 vhosts
  and expose HTTP Basic credentials in plaintext. Never include the nginx
  snippet in `http {}` or a plain-HTTP server block.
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
  with an `AF_UNIX` socket created under `umask(0077)` and then set to mode
  `0660` with group `jmap_unix_socket_group` (default `dovecot`). Only the
  socket owner and users in that group (such as the Apache/nginx proxy user)
  can reach the API; filesystem permissions replace the TCP loopback /
  `jmap_allow_plain_auth` gate. The path must be absolute, <= 107 bytes on
  Linux (`sun_path - 1`), without a trailing `/` or control characters;
  non-socket files at that path cause a fatal error, stale sockets are unlinked
  on startup, and shutdown unlinks only the socket inode bound by this process.
  A missing group or a failed `chown` fails closed. TLS still terminates at the
  proxy, which must forward both `/.well-known/jmap` and `/jmap/`.
- Uploaded blobs and state journals are stored per account under Dovecot's
  `state_dir`/`base_dir` with mode-0700 directories and bounded lifetimes;
  identical content uploaded by different accounts never shares a lookup path.
  To let privilege-dropped mail users create those private per-account
  directories under stock root:root 0755 `/var/lib/dovecot`, installation
  provisions only `<state_dir>/jmap-uploads` and `<state_dir>/jmap-state` as
  sticky mode-1777 parent directories (root-owned; no mail data is stored at
  the parent level). Dovecot's global `state_dir` permissions are unchanged.
  `postinst` repairs ownership and mode on every configure and refuses symlink
  targets; each per-account `0700` directory is verified via
  `O_DIRECTORY|O_NOFOLLOW` and `fstat` to be owned by the requesting euid
  before writes, so pre-created attacker-owned subdirectories fail closed.
- Submission relay is disabled unless `jmap_submission_sink` is explicitly set
  to a trusted loopback SMTP service; the client never connects to arbitrary
  hosts.
- Browser cross-origin access is disabled by default (`jmap_cors_origins = ""`).
  The optional allowlist accepts only bounded exact lowercase HTTPS origins
  (DNS, IPv4 or bracketed canonical IPv6 host + optional port); wildcards,
  plain HTTP and IPv6 zone IDs are rejected at config load. CORS is not an
  authentication mechanism: every non-preflight
  request still passes through Dovecot auth, per-account isolation and all
  existing input bounds.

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

## Browser-client threat model

A cross-origin browser can read responses only when the worker returns an exact
`Access-Control-Allow-Origin` for that origin; untrusted `Origin` values are
never reflected, and `Access-Control-Allow-Origin: *` is never combined with
`Access-Control-Allow-Credentials: true`. `Vary: Origin` is emitted on all
responses to prevent caches from serving one origin's allowed response to
another. Early parse/timeout errors use a best-effort, exact-match scan of
already-received `Origin` header bytes (ambiguous or unsafe input fails closed);
the pre-read `accept()` concurrency-limit 503 carries `Vary: Origin` only.
Because credentialed requests are allowed for listed origins, only
trust browser origins whose JavaScript is under the same administrative control
as the mail service, terminate HTTPS in front of the loopback listener, and
keep `jmap_cors_origins` narrow.

Do not enable CORS at both the reverse proxy and the worker: duplicate or
conflicting `Access-Control-*` headers break browser preflight and can weaken
the worker's allowlist. Choose one layer; proxy-level CORS is an alternative
for deployments that prefer to manage browser origins in Apache/nginx
configuration.

## Content handling

Message content is untrusted data: no active HTML rendering, no external
fetching, no instruction-following from message bodies, and bounded body/header
snapshots. Synthetic fixtures only: never develop with real mail or credentials.
