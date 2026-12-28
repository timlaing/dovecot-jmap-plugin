# Usage

The JMAP HTTP worker (`dovecot-jmap-http`) is disabled by default. Set
`jmap_enabled = yes` in `/etc/dovecot/conf.d/95-jmap.conf` and start the
worker with a Dovecot configuration file:

```sh
/usr/lib/dovecot/dovecot-jmap-http -c /etc/dovecot/dovecot.conf
```

Authenticate with HTTP Basic credentials validated against Dovecot's
passdb/userdb. The account identity is never taken from HTTP headers or JSON
fields. Terminate TLS in front of the loopback listener.

## Session discovery

- `GET /.well-known/jmap` -> `302` redirect to the session resource.
- `GET /jmap/session` -> RFC 8620 Session object with server-wide
  `capabilities`, `accounts`, `primaryAccounts`, `apiUrl`, `downloadUrl`,
  `uploadUrl`, `eventSourceUrl`, `state` and `username`.
- `GET /jmap/eventsource/{accountId}` -> bounded Server-Sent Events stream
  emitting `state` events for the authenticated account (RFC 8620 §7.3).

Account IDs are opaque, stable hashes of the canonical userdb username; no
filesystem paths are exposed. Server-wide capabilities are kept separate from
account authorization. Mail and submission capabilities remain gated behind
`jmap_staged_features = no` until their RFC 8621 method conformance gates pass.

## RFC 8620 core

`POST /jmap/` accepts a JMAP request envelope with `using`, `methodCalls`,
and optional `createdIds`. Capabilities currently implemented:

| Capability                  | Methods                                                                                                                                                                               |
| --------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `urn:ietf:params:jmap:core` | `Core/echo`                                                                                                                                                                           |
| `urn:ietf:params:jmap:mail` | `Mailbox/get`, `Mailbox/changes`, `Mailbox/query`, `Mailbox/queryChanges`, `Email/get`, `Email/changes`, `Email/query`, `Email/queryChanges`, `Thread/get`, `Thread/changes` (staged) |

Mail (`urn:ietf:params:jmap:mail`) and submission
(`urn:ietf:params:jmap:submission`) capabilities are staged behind
`jmap_staged_features = yes` for synthetic conformance tests until their
RFC 8621 method gates pass. Mailbox IDs are derived from Dovecot mailbox GUIDs,
so they survive rename and restart without exposing filesystem paths.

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
