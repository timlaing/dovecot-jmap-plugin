# Roadmap

The implementation is tracked as GitHub issues labelled `roadmap`, grouped into
milestones `0.1`, `0.2`, `0.3` and `1.0`. The authoritative detail is in
[Implementation plan](development/implementation-plan.md); this page is the
compact index. `scripts/bootstrap-roadmap.sh` seeds the issues idempotently and
`scripts/check-roadmap.py` verifies one issue per ID, the `roadmap` label, and
a cycle-free dependency graph.

| ID  | Issue | Milestone | Depends on | Summary                                           | Merged PR                  | Squash commit        |
| --- | ----- | --------- | ---------- | ------------------------------------------------- | -------------------------- | -------------------- |
| R00 | #1    | 0.1       | -          | Bootstrap repository scaffold and settings        | root exception (`50b73c6`) | `50b73c6`            |
| R01 | #2    | 0.1       | R00        | Dovecot 2.4 settings framework                    | #20                        | `7abd297`            |
| R02 | #3    | 0.1       | R01        | HTTP worker skeleton and Dovecot auth integration | #21                        | `bb5bcc9`            |
| R03 | #4    | 0.1       | R02        | RFC 8620 core request/response engine             | #22                        | `871cec7`            |
| R04 | #5    | 0.1       | R03        | Session endpoint and capability negotiation       | #23                        | `e68d412`            |
| R05 | #6    | 0.2       | R04        | Mailbox model over Dovecot storage                | #24                        | `9f41639`            |
| R06 | #7    | 0.2       | R05        | Email object model and blob/fetch                 | #25                        | `473a7ad`            |
| R07 | #8    | 0.2       | R06        | Read-only core mail methods                       | #26                        | `8f63f0b`            |
| R08 | #9    | 0.2       | R07        | Write methods: Email/set and Mailbox/set          | #27                        | `3cf643b`            |
| R09 | #10   | 0.2       | R08        | Email submission                                  | #28                        | `ecce3c1`            |
| R10 | #11   | 0.3       | R07        | Search and filter operators                       | #29                        | `d8ae6a8`            |
| R11 | #12   | 0.3       | R04        | Security hardening and abuse controls             | #30                        | `a417813`            |
| R12 | #13   | 0.3       | R04        | Synthetic Docker integration test suite           | #31                        | `98d334a`            |
| R13 | #14   | 1.0       | R01, R12   | Packaging and release engineering                 | #32                        | `cb2e783`            |
| R14 | #15   | 1.0       | R12, R13   | Quality gates and documentation completion        | #33, #35                   | `ea3a6ad`, `7aea69c` |
| R15 | #16   | 1.0       | R09-R14    | v1.0 release gate and publication                 | #34, #36-#39               | `9c0df88` and later  |

Issue numbers above are the verified mapping seeded by
`scripts/bootstrap-roadmap.sh` and checked by `scripts/check-roadmap.py`; see
the [bootstrap record](development/bootstrap-record.md) for details.

Docker verification evidence for every item is recorded in its PR and in
[Testing](development/testing.md). Release publication requires explicit owner
authorization; see [Releasing](development/releasing.md).
