# Contributing

Thanks for your interest. This is a pre-release scaffold; the project is built
issue by issue from the [roadmap](docs/roadmap.md).

Before contributing, read:

- [AGENTS.md](AGENTS.md) - branch/PR/test rules
- [Architecture](docs/development/architecture.md)
- [Development guide](docs/development/contributing.md)

## Quick rules

- One issue per branch and PR, squash merge only.
- Never connect development or CI to a real mailbox; use synthetic fixtures.
- No secrets, credentials, real mail, hostnames, or organization identities in
  code, issues, PRs, examples, artifacts, or documentation.
- Implement independently from public JMAP and Dovecot specifications.
- Keep changes small, tested, documented, and within the linked issue's scope.

## Review

Every PR needs independent review on the current head. CodeRabbit and GitHub
Copilot reviews are optional before v1.0 and mandatory from the v1.0 release
gate.

## Licence

By contributing you agree your changes are licensed under the repository's MIT
licence (see [LICENSE](LICENSE)).
