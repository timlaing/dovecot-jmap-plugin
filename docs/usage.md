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

## RFC 8620 core

`POST /jmap/` accepts a JMAP request envelope with `using`, `methodCalls`,
and optional `createdIds`. Capabilities currently implemented:

| Capability                  | Methods     |
| --------------------------- | ----------- |
| `urn:ietf:params:jmap:core` | `Core/echo` |

Mail (`urn:ietf:params:jmap:mail`) and submission
(`urn:ietf:params:jmap:submission`) capabilities are advertised when their
methods land in R05-R09.

Errors are reported as RFC 7807/8620 problem details (`type`, `title`,
`detail`, `status`) for HTTP-level failures and as `["error", {...}, callId]`
for per-method failures, preserving request order. Result references
(`#callId/path`) are resolved in call order, and `createdIds` are
request-scoped.

Development commands are documented in
[Testing](development/testing.md).
