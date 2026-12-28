# Configuration

`jmap.conf` is installed as `/etc/dovecot/conf.d/95-jmap.conf` and is a
Debian conffile (preserved on package upgrades).

In the scaffold, every directive is commented out:

```ini
# mail_plugins = $mail_plugins jmap
```

Custom Dovecot 2.4 settings are planned in roadmap R01 and are not registered
yet. Until then the module is a no-op and fails closed.

Never put credentials, real mailbox paths, or hostnames in configuration
committed to this repository. Use synthetic fixtures in the development
container only.
