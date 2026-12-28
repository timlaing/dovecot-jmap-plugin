# AGENTS.md - execution rules for AI coding agents

Read this before working in this repository.

## Sources of truth

1. The [Implementation plan](docs/development/implementation-plan.md)
   (authoritative working copy: `.opencode/plans/dovecot-jmap-plugin-implementation-plan.md`),
   [Architecture](docs/development/architecture.md) and
   [Roadmap](docs/roadmap.md).
2. This file, `.github/copilot-instructions.md` and `.coderabbit.yaml` for
   contribution, review and safety rules.

## Rules

- One issue per branch and PR (`roadmap/rNN-short-name`) from current `main`.
- No direct commits to `main` after bootstrap. The single root-commit exception
  is recorded in [docs/development/bootstrap-record.md](docs/development/bootstrap-record.md).
- Use a separate worktree for concurrent tasks; never edit the same shared file
  from two concurrent branches.
- Keep scope to the linked issue. Dovecot 2.4 APIs and existing dependencies
  first; no speculative frameworks or services.
- Every placeholder must fail closed and name its roadmap ID. Never leave fake
  working code, invented action SHAs, fake locks, or a check that appears to
  pass without running.
- Tests: run `scripts/check.sh` plus the CMake/CTest build before opening a PR.
  Never imply macOS compilation proves Dovecot compatibility; Ubuntu 26.04 with
  Dovecot 2.4.2+ is authoritative.
- Reviews: independent review evidence on the current head. CodeRabbit/Copilot
  are optional before v1 and mandatory from the v1.0 release gate.
- No secrets, real mail, credentials, hostnames, or organization identities in
  code, issues, PRs, examples, CI artifacts, or docs.
- Never use or migrate a real mailbox; never deploy a development build onto a
  real Dovecot server.
- Ask the owner only for decisions that materially change implementation or need
  account permission, secret, or release authorization.

## Commands

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure
scripts/check.sh        # aggregate local baseline
```

## Merge policy

- Squash merge only, after review and required checks; auto-merge is allowed.
- Never bypass checks or protection (`--admin`, `--no-verify`).
- Ask before pushing unless the owner already approved that push.
