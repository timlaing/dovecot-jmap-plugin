# Changelog

All notable changes to this project are documented here.
Format based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/);
releases use CalVer `YYYY.MM.N` (year, month, patch counter within the month).

## [Unreleased]

### Added

- Initial repository scaffold: GitHub settings, pinned-action workflows,
  MkDocs documentation site, AI-agent rules, CMake build, Dovecot 2.4 module
  skeleton, CTest ABI test, and Debian packaging.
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

No release exists yet. Release entries are prepared by Release Drafter and
published only after owner authorization.
