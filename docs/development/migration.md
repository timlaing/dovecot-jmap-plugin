# Migration and upgrades

## Upgrading to 2026.12.0

Earlier builds installed only `lib25_jmap_plugin.so` and a commented
`95-jmap.conf`. Current packages also install:

- `lib25_jmap_settings.so` in `/usr/lib/dovecot/modules/settings`
- `dovecot-jmap-http` in `/usr/lib/dovecot`
- `/etc/dovecot/conf.d/95-jmap.conf` as a preserved Debian conffile

`/etc/dovecot/conf.d/95-jmap.conf` is declared in the package `conffiles` list,
so local edits survive upgrades. Enable JMAP explicitly with
`jmap_enabled = yes`; it remains disabled by default. The settings module
exports `jmap_settings_set_infos` and
`jmap_settings_version = DOVECOT_ABI_VERSION`, so `doveconf -n` validates
settings before the worker starts.

For a new installation, see [Installation](../installation.md) and
[Configuration](../configuration.md).
