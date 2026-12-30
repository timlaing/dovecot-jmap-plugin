# Migration and upgrades

## Upgrading to 2026.12.1

Earlier builds installed only `lib25_jmap_plugin.so` and a commented
`95-jmap.conf`. Current packages also install:

- `lib25_jmap_settings.so` in `/usr/lib/dovecot/modules/settings`
- `dovecot-jmap-http` in `/usr/lib/dovecot`
- `/etc/dovecot/conf.d/95-jmap.conf` as a preserved Debian conffile

`/etc/dovecot/conf.d/95-jmap.conf` is declared in the package `conffiles` list,
so local edits survive upgrades. Packages also install a managed drop-in
`/etc/dovecot/conf.d/90-jmap-package-defaults.conf` that enables JMAP on the
loopback-only listener `127.0.0.1:8080` (`jmap_allow_plain_auth = no`); local
edits in `95-jmap.conf` load afterwards and win. Set `jmap_enabled = no`
explicitly in `95-jmap.conf` before upgrading if JMAP must remain disabled.
The settings module exports `jmap_settings_set_infos` and
`jmap_settings_version = DOVECOT_ABI_VERSION`, so `doveconf -n` validates
settings before the worker starts.

For a new installation, see [Installation](../installation.md) and
[Configuration](../configuration.md).
