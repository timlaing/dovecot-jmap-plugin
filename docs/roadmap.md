# Roadmap

The implementation is tracked as GitHub issues labelled `roadmap`, grouped into
milestones `0.1`, `0.2`, `0.3` and `1.0`. The authoritative detail is in
[Implementation plan](development/implementation-plan.md); this page is the
compact index. `scripts/bootstrap-roadmap.sh` seeds the issues idempotently and
`scripts/check-roadmap.py` verifies one issue per ID, the `roadmap` label, and
a cycle-free dependency graph.

| ID  | Issue | Milestone | Depends on | Summary                                           |
| --- | ----- | --------- | ---------- | ------------------------------------------------- |
| R00 | #1    | 0.1       | -          | Bootstrap repository scaffold and settings        |
| R01 | #2    | 0.1       | R00        | Dovecot 2.4 settings framework                    |
| R02 | #3    | 0.1       | R01        | HTTP worker skeleton and Dovecot auth integration |
| R03 | #4    | 0.1       | R02        | RFC 8620 core request/response engine             |
| R04 | #5    | 0.1       | R03        | Session endpoint and capability negotiation       |
| R05 | #6    | 0.2       | R04        | Mailbox model over Dovecot storage                |
| R06 | #7    | 0.2       | R05        | Email object model and blob/fetch                 |
| R07 | #8    | 0.2       | R06        | Read-only core mail methods                       |
| R08 | #9    | 0.2       | R07        | Write methods: Email/set and Mailbox/set          |
| R09 | #10   | 0.2       | R08        | Email submission                                  |
| R10 | #11   | 0.3       | R07        | Search and filter operators                       |
| R11 | #12   | 0.3       | R04        | Security hardening and abuse controls             |
| R12 | #13   | 0.3       | R04        | Synthetic Docker integration test suite           |
| R13 | #14   | 1.0       | R01, R12   | Packaging and release engineering                 |
| R14 | #15   | 1.0       | R12, R13   | Quality gates and documentation completion        |
| R15 | #16   | 1.0       | R09-R14    | v1.0 release gate and publication                 |

Issue numbers above are the verified mapping seeded by
`scripts/bootstrap-roadmap.sh` and checked by `scripts/check-roadmap.py`; see
the [bootstrap record](development/bootstrap-record.md) for details.
