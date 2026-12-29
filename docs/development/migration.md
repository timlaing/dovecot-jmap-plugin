# Migration and upgrades

## From the pre-release scaffold (R00)

Earlier builds installed only `lib25_jmap_plugin.so` and a commented
`95-jmap.conf`. Current packages also install:

- `lib25_jmap_settings.so` in `/usr/lib/dovecot/modules/settings`
- `dovecot-jmap-http` in `/usr/lib/dovecot`
- `/etc/dovecot/conf.d/95-jmap.conf` as a preserved Debian conffile

Enable JMAP explicitly with `jmap_enabled = yes`; it remains disabled by
default. The settings module exports `jmap_settings_set_infos` and
`jmap_settings_version = DOVECOT_ABI_VERSION`, so `doveconf -n` validates
settings before the worker starts.

## Debian package upgrades

`95-jmap.conf` is listed in `packaging/conffiles` and is preserved across
package upgrades. `scripts/check-package.sh` verifies this in a disposable
container by editing the conffile and installing the next package version.

No mailboxes, UIDs or credentials are migrated or rewritten. Mailbox IDs derive
from Dovecot's mailbox GUIDs and Email/blob IDs derive from Dovecot message
GUIDs, so identities survive a worker restart. Account-scoped state journals
and expiring upload blobs under Dovecot's `state_dir` are bounded and rebuilt
on demand; old `sinceState` tokens whose snapshots are no longer retained
return `cannotCalculateChanges` per RFC 8621.

## Operational checklist

1. Back up `/etc/dovecot/conf.d/95-jmap.conf` and confirm TLS termination on
   a trusted proxy before enabling a non-loopback listener.
2. Install the new package and run `doveconf -n` to validate settings.
3. Restart `dovecot-jmap-http`; verify `GET /.well-known/jmap` and
   `GET /jmap/session` with a synthetic test account before enabling clients.
4. Confirm audit logs contain request IDs and outcomes but no message bodies
   or credentials.
