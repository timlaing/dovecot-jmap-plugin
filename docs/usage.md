# Usage

Installing the package enables and starts `dovecot-jmap-http.service`, which
runs the JMAP HTTP worker (`dovecot-jmap-http`) using the package-managed
drop-in `/etc/dovecot/conf.d/90-jmap-package-defaults.conf` (`jmap_enabled =
yes`, loopback `127.0.0.1:8080`), overridable in
`/etc/dovecot/conf.d/95-jmap.conf`. Check its status with:

```sh
systemctl status dovecot-jmap-http.service
```

For standalone runs without systemd or without the packaged drop-in, the
compiled C default is `jmap_enabled = false`; set `jmap_enabled = yes` in your
Dovecot configuration and start the worker explicitly:

```sh
/usr/lib/dovecot/dovecot-jmap-http -c /etc/dovecot/dovecot.conf
```

Authenticate with HTTP Basic credentials validated against Dovecot's
passdb/userdb. The account identity is never taken from HTTP headers or JSON
fields. Terminate TLS in front of the worker using the reusable Apache or nginx
include described in [Installation](installation.md); both snippets are opt-in
and expose only `/.well-known/jmap` and `/jmap/` on the TLS vhost/server that
includes them.

The worker supports either a loopback TCP listener (`jmap_listen`/`jmap_port`)
or a local Unix socket (`jmap_unix_socket`). With
`jmap_unix_socket = /run/dovecot/jmap.sock`, the worker listens on `AF_UNIX`
instead of TCP; add the proxy user to the `jmap_unix_socket_group` (default
`dovecot`) to access the `0660` socket. Forward both `/.well-known/jmap` and
`/jmap/` to the Unix upstream: Apache with
`ProxyPass "/.well-known/jmap" "unix:/run/dovecot/jmap.sock|http://127.0.0.1/.well-known/jmap"`
and `ProxyPass "/jmap/" "unix:/run/dovecot/jmap.sock|http://127.0.0.1/jmap/"`, or
nginx with `location = /.well-known/jmap { proxy_pass http://unix:/run/dovecot/jmap.sock; }`
and `location /jmap/ { proxy_pass http://unix:/run/dovecot/jmap.sock:/jmap/; }`.
See [Configuration](configuration.md) for the full listener options.

## Browser clients and CORS

CORS is disabled unless `jmap_cors_origins` lists exact HTTPS origins:

```ini
jmap_cors_origins = https://client.example.invalid
```

With an allowlist configured, a browser `OPTIONS` preflight for
`/.well-known/jmap` or `/jmap/*` from a listed origin returns `204` with the
required `Access-Control-Allow-*` headers and `Vary: Origin`; authenticated and
error responses from that origin carry the same CORS allow headers so error
problem details are readable. Preflight from any other or missing `Origin` gets
no `Access-Control-*` headers and fails with 405. Preflight never bypasses
authentication for actual requests. Configure CORS either at the worker or at
the reverse proxy, never both.

The package does not install or enable a reverse proxy.

## Session discovery

- `GET /.well-known/jmap` -> `302` redirect to the session resource.
- `GET /jmap/session` -> RFC 8620 Session object with server-wide
  `capabilities`, `accounts`, `primaryAccounts`, `apiUrl`, `downloadUrl`,
  `uploadUrl`, `eventSourceUrl`, `state` and `username`.
- `GET /jmap/eventsource/{accountId}` -> bounded Server-Sent Events stream
  emitting `state` events for the authenticated account (RFC 8620 §7.3). The
  shipped proxy snippets disable response buffering and caching on this route
  so events arrive without proxy-side delays.

Account IDs are opaque, stable hashes of the canonical userdb username; no
filesystem paths are exposed. Server-wide capabilities are kept separate from
account authorization.

## RFC 8620 core and RFC 8621 mail/submission

`POST /jmap/` accepts a JMAP request envelope with `using`, `methodCalls`,
and optional `createdIds`. All advertised capabilities have passed the RFC 8621
conformance checkpoint:

| Capability                        | Methods                                                                                                                                                                                                                         |
| --------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `urn:ietf:params:jmap:core`       | `Core/echo`                                                                                                                                                                                                                     |
| `urn:ietf:params:jmap:mail`       | `Mailbox/get`, `Mailbox/changes`, `Mailbox/query`, `Mailbox/queryChanges`, `Email/get`, `Email/changes`, `Email/query`, `Email/queryChanges`, `Email/import`, `Email/copy`, `Thread/get`, `Thread/changes`, `SearchSnippet/get` |
| `urn:ietf:params:jmap:submission` | `Identity/get`, `EmailSubmission/get`, `EmailSubmission/changes`, `EmailSubmission/query`, `EmailSubmission/queryChanges`, `EmailSubmission/set`                                                                                |

Filters support RFC 8621 `FilterCondition` and `FilterOperator` ASTs with
bounded depth and condition counts, and the comparators used by `Email/query`,
`Mailbox/query` and `SearchSnippet/get`. Mailbox IDs are derived from Dovecot
mailbox GUIDs, so they survive rename and restart without exposing paths.

Write methods (`Mailbox/set`, `Email/set`, `Email/import`, `Email/copy`) return
per-object outcomes (`created`, `updated`, `destroyed` and corresponding
`not*` maps), honor `ifInState` against storage-derived state, and return
request-scoped `createdIds` per RFC 8620. Cross-account copies fail closed.

Submission methods (`Identity/get`, `EmailSubmission/get`,
`EmailSubmission/changes`, `EmailSubmission/query`,
`EmailSubmission/queryChanges`, `EmailSubmission/set`) validate the authorized
sender identity and envelope separately from message headers. Relay is disabled
unless `jmap_submission_sink` points to a trusted SMTP service; in synthetic
tests it points to the container-only mock sink (`tests/fixtures/smtp-sink.c`)
that captures messages locally and never relays mail.

Errors are reported as RFC 7807/8620 problem details (`type`, `title`,
`detail`, `status`) for HTTP-level failures and as `["error", {...}, callId]`
for per-method failures, preserving request order. Result references
(`#callId/path`) are resolved in call order, and `createdIds` are
request-scoped.

Development commands are documented in
[Testing](development/testing.md).
