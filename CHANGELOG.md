# Changelog

All notable changes to this project are documented here.
Format based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/);
releases use CalVer `YYYY.MM.N` (year, month, patch counter within the month).

## [Unreleased]

## [2026.12.1] - 2026-12-30

### Changed

- **Breaking (owner-approved):** `.deb` installation now ships
  `/etc/dovecot/conf.d/95-jmap.conf` with `jmap_enabled = yes` on a loopback-only
  listener (`127.0.0.1:8080`, `jmap_allow_plain_auth = no`) and enables/starts
  `dovecot-jmap-http.service` via maintainer scripts on systemd hosts. The
  compiled C default remains `jmap_enabled = false` without configuration; the
  conffile is preserved on upgrades so local `jmap_enabled = no` still disables
  JMAP. Remote access still requires explicit TLS reverse-proxy configuration,
  and no web server or SMTP sink is installed or enabled automatically.
- Provision sticky mode-1777 root-owned JMAP upload/state parent directories
  under Dovecot's `state_dir` on every configure (plus `tmpfiles.d` for the
  default `/var/lib/dovecot`), repairing wrong ownership/mode on upgrades and
  refusing symlink targets; per-account contents remain mode-0700 and are
  verified via `O_DIRECTORY|O_NOFOLLOW` + `fstat` against the requesting euid
  to fail closed on pre-created attacker-owned subdirectories.
- Enable JMAP on install via a package-managed non-conffile drop-in
  `/etc/dovecot/conf.d/90-jmap-package-defaults.conf`, keeping
  `/etc/dovecot/conf.d/95-jmap.conf` a clean conffile with all plugin settings
  commented out so maintainer scripts never modify it; `prerm` removes the
  drop-in before `dovecot-core` restart triggers on removal and `postinst`
  recreates it on install. Local conffile edits load after the drop-in and are
  preserved by normal dpkg conffile handling.
- Check submission journal directories and append targets with
  `jmap_private_dir_ensure()`, `O_NOFOLLOW` and `fstat` ownership/mode checks.
- Add a systemd PID 1 CI job (with `JMAP_REQUIRE_SYSTEMD=1`) exercising
  install, upgrade, admin-edited conffile reinstall, `--force-confnew`,
  remove, purge, policy-rc.d and state-dir repairs.
- Manage `dovecot-jmap-http.service` with `deb-systemd-helper` and
  `deb-systemd-invoke`: enable only on fresh install, check `doveconf
jmap_enabled`, preserve admin disable/mask state, stop on disable, restart
  on upgrade, honour policy-rc.d and avoid fatal daemon-reload in `postrm`.
- Updated package description, installation/configuration/security/usage docs
  and `scripts/check-package.sh` for the new enabled-on-install default,
  systemd wiring and state-dir provisioning.
- Publish releases under `vYYYY.MM.N` tags with `YYYY.MM.N` as the release
  name; updated `.github/workflows/release.yml`, `.github/release-drafter.yml`
  and the releasing guide accordingly.

### Fixed

- Align JMAP core and session responses with RFC 8620/8621: structured session
  capabilities, account-scoped method errors with `sessionState` and result
  references, `ids` on query methods, empty `using`, bounded request bodies
  and idempotent content-addressed uploads.

## [2026.12.0] - 2026-12-29

### Added

- Dovecot 2.4 settings module (`lib25_jmap_settings.so`) with fail-closed defaults.
- HTTP worker (`dovecot-jmap-http`) authenticating via Dovecot auth/userdb with
  per-request privilege drop and bounded HTTP framing.
- RFC 8620 core engine, session discovery, capability negotiation and bounded
  Server-Sent Events state stream.
- RFC 8621 Mailbox model over Dovecot storage with stable GUID-derived IDs,
  special-use roles, counts and `Mailbox/get`.
- RFC 8621 Email model, bounded MIME/header serialization, `Email/get`, and
  account-scoped Core upload/download endpoints with expiring blob storage.
- Read-only Mail, Email and Thread methods (`get`, `changes`, `query`,
  `queryChanges`) with account-scoped state tokens and a bounded change journal.
- Write methods (`Mailbox/set`, `Email/set`, `Email/import`, `Email/copy`) with
  per-object outcomes, `ifInState` checks and request-scoped `createdIds`.
- Identity and EmailSubmission methods with authorized envelope validation and
  a container-only mock SMTP sink for synthetic tests (relay disabled by default).
- RFC 8621 FilterCondition/FilterOperator AST evaluation, comparators,
  `SearchSnippet/get`, and capability advertisement after the conformance gate.
- Hardened HTTP deadlines, per-account concurrency caps, structured audit logs,
  loopback/plain-auth enforcement and GCC static analysis in CI.
- Synthetic Docker pytest integration suite in `CI / gate`, CalVer release
  validation, conffile upgrade checks and artifact attestation.
- Real gcov coverage and GCC static-analysis quality gates, completed user,
  configuration, troubleshooting and migration documentation.
- Codecov OIDC upload, SonarQube Cloud issue fixes, and enabled CodeRabbit and
  Copilot automatic review policy.
- Raised line coverage above 90% with expanded C and synthetic integration
  tests, fixed SIGPIPE and JSON response-array bugs found by those tests, and
  enforced a 90% coverage floor.
- Built and attested amd64 and arm64 Debian packages and refreshed the MkDocs
  documentation site.
