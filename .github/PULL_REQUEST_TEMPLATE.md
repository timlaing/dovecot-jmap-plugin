# Pull request

## Linked issue

Closes #

Roadmap ID: R

## Scope

What this PR changes and what it deliberately does not.

## Tests

Commands and actual results (Docker/synthetic environment only):

- [ ] `cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug` + `cmake --build build --parallel`
- [ ] `ctest --test-dir build --output-on-failure`
- [ ] `scripts/check.sh` passes (explicit SKIPs only for unavailable tooling)
- [ ] CI `CI / gate` passes

## Security / disclosure impact

Authentication, authorization, mailbox isolation, secrets - or "none".

## Documentation and release label

- [ ] Docs updated (or not applicable)
- [ ] Release Drafter label set (`breaking` / `feature` / `fix` / `internal` / `skip-changelog`)

## Review checklist

- [ ] Independent review evidence recorded on the current head
- [ ] Acceptance checklist from the linked issue satisfied
- [ ] No secrets, real mail, hostnames or organization identities
- [ ] No fake checks or placeholders claimed as working

## Current commit

Head SHA:
