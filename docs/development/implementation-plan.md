# Implementation plan - dovecot-jmap-plugin

Status: **R00-R15 implemented**; draft `2026.12.1` prepared, unpublished.
Mirrored at `docs/development/implementation-plan.md` for the published docs;
Section 11 records execution decisions and corrections to carry into the
corresponding roadmap PRs.
Owner: `timlaing`. Repository: `https://github.com/timlaing/dovecot-jmap-plugin`.

## 1. Purpose and scope

This plan defines how `dovecot-jmap-plugin` is built from a repository scaffold
into a usable, security-reviewed C99 JMAP implementation for Dovecot 2.4.

It covers:

- architecture, module boundaries and security model;
- the complete roadmap (`R00`-`R15`) across milestones `0.1`, `0.2`, `0.3`, `1.0`;
- **creation of GitHub milestones, labels and issues** for each roadmap item and
  feature;
- **creation, review and squash-merge of pull requests** for each roadmap item;
- **Docker-container-based implementation and testing** (synthetic fixtures,
  CTest, linting, packaging checks and CI).

### Explicitly out of scope

- **No live verification is included in this plan.** Connecting to a real
  Dovecot server, real mailboxes, real credentials or real hostnames is a
  separate owner-run activity performed after implementation. Nothing in a
  roadmap issue, PR or acceptance criterion may depend on live verification.
- No external hosted services, no second repository/service framework, no
  Redis, no database, no third-party runtime dependencies beyond system
  Dovecot libraries.

## 2. Constraints and non-goals

| Constraint                | Detail                                                                                 |
| ------------------------- | -------------------------------------------------------------------------------------- |
| Language                  | C99, `-Wall -Wextra -Werror`                                                           |
| Target                    | Dovecot 2.4.2+ (2.4 series only)                                                       |
| Build                     | CMake 3.19+, GCC/Clang, `libdovecot`, `libdovecot-storage`                             |
| Authoritative environment | Ubuntu 26.04 container (`dev/Dockerfile`, `dev/compose.yml`)                           |
| Licence                   | MIT for this project's own code                                                        |
| Merge policy              | Squash only; PR required; `CI / gate` required; 0 bypass actors                        |
| Commits                   | Conventional commits; never `--no-verify`; no direct commits to `main` after bootstrap |
| Secrets                   | No real mail, credentials, tokens, hostnames or organization identities anywhere       |

Non-goals for v1.0: IMAP protocol extensions, CalDAV/CalDAV server
replacement, full-text search engine integration, clustering/multi-node
state, and native WebSocket transport (may be a post-1.0 roadmap item).

## 3. Target architecture

### 3.1 Components

| Component       | Artifact                         | Responsibility                                                                                                         |
| --------------- | -------------------------------- | ---------------------------------------------------------------------------------------------------------------------- |
| Dovecot plugin  | `lib25_jmap_plugin.so`           | Exports `jmap_plugin_version`, `jmap_plugin_init`, `jmap_plugin_deinit`; per-user context gating and hook registration |
| Settings module | `lib25_jmap_settings.so`         | Dovecot 2.4 settings parser info; defaults to disabled (`jmap_enabled = no`)                                           |
| HTTP worker     | `dovecot-jmap-http`              | Listens on a loopback/local HTTP port, authenticates through Dovecot auth/userdb, dispatches RFC 8620/8621 methods     |
| Shared core     | `src/jmap-*.c`, `src/jmap-*.h`   | JSON framing, HTTP bounds, auth adapter, session, mailbox, email, submission, error handling                           |
| Packaging       | `packaging/conffiles`, CPack DEB | Preserved `/etc/dovecot/conf.d/95-jmap.conf`, module paths, dependency floor                                           |

Dovecot 2.4 supplies HTTP client APIs but no HTTP server listener. The HTTP
worker is therefore compiled from this repository and linked against the system
`libdovecot`/`libdovecot-storage`; it is part of the single package, not an
external service. It authenticates using Dovecot's auth socket and userdb,
drops privileges to the resolved mail user, and accesses storage through
Dovecot's own APIs.

### 3.2 Settings (Dovecot 2.4 framework)

| Setting                        | Type   | Default         | Purpose                             |
| ------------------------------ | ------ | --------------- | ----------------------------------- |
| `jmap_enabled`                 | bool   | `no`            | Global kill switch; fail closed     |
| `jmap_url_prefix`              | string | `/jmap/`        | Base path for session/API endpoints |
| `jmap_max_request_size`        | size   | `10485760`      | Maximum HTTP request body (bytes)   |
| `jmap_max_calls_per_request`   | uint   | `64`            | Maximum method calls per request    |
| `jmap_max_concurrent_requests` | uint   | `16`            | Per-worker concurrency cap          |
| `jmap_auth_socket`             | string | Dovecot default | Auth client socket path             |

Every setting is registered through `jmap_settings_set_infos[]` and verified by
`doveconf -n` inside the development container.

### 3.3 HTTP and protocol surface

- `GET /.well-known/jmap` -> `302` redirect to session resource.
- `GET /jmap/session` -> RFC 8620 session object (capabilities, accounts,
  primary accounts, API URLs, download/upload URLs, state).
- `POST /jmap/` -> RFC 8620 request envelope (`using`, `methodCalls`,
  `createdIds`), returns `methodResponses` or problem details.
- `GET /jmap/download/{accountId}/{blobId}/{name}?accept={type}` -> bounded blob read.
- `POST /jmap/upload/{accountId}/` -> bounded attachment upload.

Capabilities advertised once implemented (each gated by its roadmap ID):

| Capability                        | Roadmap      |
| --------------------------------- | ------------ |
| `urn:ietf:params:jmap:core`       | R03, R04     |
| `urn:ietf:params:jmap:mail`       | R05–R08, R10 |
| `urn:ietf:params:jmap:submission` | R09          |

### 3.4 Security model

1. **Identity**: account ID and mail user are derived solely from Dovecot
   authentication + userdb lookup. Never from JSON fields or URL parameters.
2. **Fail closed**: unauthenticated, disabled (`jmap_enabled = no`),
   unsupported capability, or malformed request returns a structured error
   without touching storage.
3. **Isolation**: every mailbox/email lookup is scoped to the authenticated
   user's storage namespace; no cross-account access, no path traversal.
4. **Bounds**: request body, method-call count, header/field size, result
   limits and concurrency are enforced before parsing or storage access.
5. **Content handling**: message content is untrusted data. No active HTML, no
   external fetching, no instruction-following from message bodies.
6. **Audit**: JSON-safe structured logs with request ID and outcome; never
   log mail bodies, credentials, tokens or hostnames.

### 3.5 Data-flow

1. HTTP request arrives at `dovecot-jmap-http`.
2. Authenticate via Dovecot auth socket; obtain userdb home and uid/gid.
3. Drop privileges to mail user; initialise Dovecot storage for that user.
4. Parse RFC 8620 envelope; validate capabilities, `using`, bounds and
   `createdIds`.
5. Dispatch each method call against Dovecot storage; build
   `methodResponses` in order.
6. Emit RFC 8620 problem details (`urn:ietf:params:jmap:error:*`) for every
   error class; release storage and connection state.

## 4. Milestone overview

| Milestone | Version line | Goal                                                  | Issues  |
| --------- | ------------ | ----------------------------------------------------- | ------- |
| `0.1`     | pre-release  | Scaffold, settings, HTTP auth, core engine, session   | R00-R04 |
| `0.2`     | 0.2.x        | Read/write mail model and submission                  | R05-R09 |
| `0.3`     | 0.3.x        | Search/filter, hardening, synthetic integration suite | R10-R12 |
| `1.0`     | YYYY.MM.N    | Packaging, quality gates, v1.0 release gate           | R13-R15 |

CalVer `YYYY.MM.N` is used for published releases; milestone numbers are
planning labels only.

## 5. Roadmap issue map and dependencies

`R00` is seeded by the bootstrap root commit; subsequent items are created by
`scripts/bootstrap-roadmap.sh` (idempotent) with the `roadmap` label, milestone
and dependency list recorded in each body. `scripts/check-roadmap.py` verifies
one issue per ID, the label, and a cycle-free dependency graph.

| ID  | Milestone | Depends on | Branch                              | Release label |
| --- | --------- | ---------- | ----------------------------------- | ------------- |
| R00 | 0.1       | -          | direct-main exception               | `internal`    |
| R01 | 0.1       | R00        | `roadmap/r01-dovecot-settings`      | `feature`     |
| R02 | 0.1       | R01        | `roadmap/r02-http-auth-worker`      | `feature`     |
| R03 | 0.1       | R02        | `roadmap/r03-core-engine`           | `feature`     |
| R04 | 0.1       | R03        | `roadmap/r04-session-capabilities`  | `feature`     |
| R05 | 0.2       | R04        | `roadmap/r05-mailbox-model`         | `feature`     |
| R06 | 0.2       | R05        | `roadmap/r06-email-blob-model`      | `feature`     |
| R07 | 0.2       | R06        | `roadmap/r07-read-mail-methods`     | `feature`     |
| R08 | 0.2       | R07        | `roadmap/r08-write-mail-methods`    | `feature`     |
| R09 | 0.2       | R08        | `roadmap/r09-submission`            | `feature`     |
| R10 | 0.3       | R07        | `roadmap/r10-search-filter`         | `feature`     |
| R11 | 0.3       | R04        | `roadmap/r11-security-hardening`    | `feature`     |
| R12 | 0.3       | R04        | `roadmap/r12-synthetic-integration` | `internal`    |
| R13 | 1.0       | R01, R12   | `roadmap/r13-packaging-release`     | `internal`    |
| R14 | 1.0       | R12, R13   | `roadmap/r14-quality-docs`          | `internal`    |
| R15 | 1.0       | R09-R14    | `roadmap/r15-v1-release-gate`       | `breaking`    |

Dependency rule: open a PR only when all `Depends on` issues are merged into
`main`. Do not stack dependent PRs unless explicitly sequenced by the owner.

## 6. Detailed work packages

Every work package below follows the same GitHub lifecycle (section 7):
issue -> branch from current `main` -> Docker implementation/tests -> PR from
template -> CI and independent review -> squash merge -> branch deletion.

Common Docker verification baseline (run inside `dev/compose.yml` unless a
package specifies more):

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure
scripts/check.sh
```

### R00 - Bootstrap repository scaffold and settings

- **Milestone**: `0.1` · **Depends on**: none · **Label**: `internal`
- **Issue title**: `R00: Bootstrap repository scaffold and settings`
- **Objective**: Public repository, matching owner settings/ruleset, pinned CI,
  docs site, Docker dev environment, AI-agent rules, C99 module skeleton,
  CTest ABI test and Debian packaging.
- **Scope**: Root metadata, `.github/`, `docs/`, `dev/`, `.devcontainer/`,
  `CMakeLists.txt`, `src/jmap-plugin.c`, `jmap.conf`, `packaging/conffiles`,
  `tests/`, `scripts/`, `.opencode/`.
- **Acceptance criteria**:
  - Public repo with `main`, squash-only + auto-merge, delete merged branches,
    issues and projects enabled, no wiki, secret scanning + push protection,
    Dependabot security updates, active `main protection` ruleset with 0
    bypass actors requiring PR and `CI / gate`.
  - `CI / gate` green on the root commit; Docs workflow builds strictly.
  - Package contains `lib25_jmap_plugin.so` and `95-jmap.conf`; `lintian`
    reports no errors.
- **PR/merge**: Direct-main root-commit exception recorded in
  [bootstrap-record.md](https://github.com/timlaing/dovecot-jmap-plugin/blob/main/docs/development/bootstrap-record.md); no normal PR.

### R01 - Dovecot 2.4 settings framework

- **Milestone**: `0.1` · **Depends on**: R00 · **Branch**: `roadmap/r01-dovecot-settings`
- **Issue title**: `R01: Implement Dovecot 2.4 settings framework`
- **Objective**: Register typed, validated settings with Dovecot's 2.4 settings
  framework, defaulting to disabled.
- **Implementation steps**:
  1. Add `src/jmap-settings.h` and `src/jmap-settings.c` defining the
     `setting_parser_info` table for settings in §3.2.
  2. Add `src/jmap-settings-plugin.c` exporting
     `jmap_settings_set_infos[]` and `jmap_settings_version = DOVECOT_ABI_VERSION`.
  3. Build `lib25_jmap_settings.so` and install to
     `/usr/lib/dovecot/modules/settings` (2.4 module layout).
  4. Update `jmap.conf` with commented examples and safety notes.
  5. Add CTest cases for default values and bounds validation using Dovecot
     stub headers.
  6. Document every setting in `docs/configuration.md`.
- **Acceptance criteria**:
  - `jmap_enabled` defaults to `no`; no JMAP behaviour is active by default.
  - `doveconf -n` inside the container parses a synthetic config with
    `jmap_enabled = yes` and rejects out-of-range values.
  - Package contains both `lib25_jmap_plugin.so` and
    `lib25_jmap_settings.so`; `lintian --fail-on error` clean.
- **Docker verification**: baseline + `doveconf -n` on a synthetic conf file
  inside `dev/compose.yml`; `dpkg-deb --contents` check for settings module.

### R02 - HTTP worker skeleton and Dovecot auth integration

- **Milestone**: `0.1` · **Depends on**: R01 · **Branch**: `roadmap/r02-http-auth-worker`
- **Issue title**: `R02: Add HTTP worker skeleton and Dovecot auth integration`
- **Objective**: Authenticate HTTP requests using Dovecot's auth/userdb and
  drop privileges before any storage operation.
- **Implementation steps**:
  1. Add `src/jmap-http-worker.c` implementing a minimal loopback HTTP server
     (request line, headers, bounded body read, response writer) with no
     method dispatch yet.
  2. Add `src/jmap-auth.c/h` wrapping Dovecot `auth-client` lookup and userdb
     resolution; reject requests when `jmap_enabled` is `no` or auth fails.
  3. Drop privileges to the resolved `uid`/`gid` and initialise Dovecot
     storage context for that user only.
  4. Add CTest cases for header parsing, auth failure paths and identity
     derivation (assert identity cannot be supplied by request headers/body).
  5. Add worker binary to CMake and install to `/usr/lib/dovecot` or
     `/usr/sbin` per packaging decision recorded in the PR.
- **Acceptance criteria**:
  - Unauthenticated and disabled requests return an error without touching
    storage; no endpoint exposes mail data.
  - Unit tests prove the authenticated account comes from userdb only.
  - No real credentials or hostnames in fixtures or tests.
- **Docker verification**: baseline + worker startup smoke test against a
  synthetic auth socket fixture inside `dev/compose.yml`.

### R03 - RFC 8620 core request/response engine

- **Milestone**: `0.1` · **Depends on**: R02 · **Branch**: `roadmap/r03-core-engine`
- **Issue title**: `R03: Implement RFC 8620 core request/response engine`
- **Objective**: Parse, validate and dispatch method calls with strict bounds
  and structured error responses.
- **Implementation steps**:
  1. Add `src/jmap-json.c/h` using Dovecot's JSON parser/generator APIs;
     enforce nesting depth and string length limits.
  2. Add `src/jmap-request.c/h` for the `using`, `methodCalls` and
     `createdIds` envelope, capability checks and `methodResponses` ordering.
  3. Add `src/jmap-errors.c/h` mapping validation/auth/not-found/limit errors
     to RFC 8620 problem details (`type`, `title`, `detail`, `status`).
  4. Add `src/jmap-dispatch.c/h` registry of method handlers; unknown methods
     return `unknownMethod` without side effects.
  5. Add CTest coverage for malformed JSON, oversized bodies, too many calls,
     unknown capabilities, `createdIds` references and response ordering.
- **Acceptance criteria**:
  - Every error class produces a well-formed problem detail; no crashes or
    unbounded allocations on fuzzed/synthetic input.
  - Method responses preserve request order; `createdIds` substitution is
    deterministic.
  - All limits from §3.2 are enforced before storage access.
- **Docker verification**: baseline + CTest fuzz-style synthetic input corpus.

### R04 - Session endpoint and capability negotiation

- **Milestone**: `0.1` · **Depends on**: R03 · **Branch**: `roadmap/r04-session-capabilities`
- **Issue title**: `R04: Implement session endpoint and capability negotiation`
- **Objective**: Expose RFC 8620 session resource and capability discovery.
- **Implementation steps**:
  1. Add `src/jmap-session.c/h` building the session object: capabilities,
     accounts, primaryAccounts, apiUrl, downloadUrl, uploadUrl, state and
     username. Include the required `eventSourceUrl` template and handle
     event streams per RFC 8620 §7.3.
  2. Implement `GET /.well-known/jmap` and `GET /jmap/session`.
  3. Compute a stable Session state from the Session resource metadata; never expose internal filesystem paths.
  4. Add CTest cases for session JSON schema, capability gating and disabled
     state.
  5. Document capabilities in `docs/usage.md` and `docs/development/architecture.md`.
- **Acceptance criteria**:
  - Authenticated session returns valid RFC 8620 JSON; unauthenticated or
    disabled returns an error.
  - Capabilities advertised match implemented methods only; no phantom
    capabilities.
- **Docker verification**: baseline + CTest session serialization tests against
  synthetic account fixtures.

### R05 - Mailbox model over Dovecot storage

- **Milestone**: `0.2` · **Depends on**: R04 · **Branch**: `roadmap/r05-mailbox-model`
- **Issue title**: `R05: Implement Mailbox model over Dovecot storage`
- **Objective**: Map Dovecot mailboxes to JMAP Mailbox objects with stable IDs
  and state.
- **Implementation steps**:
  1. Add `src/jmap-mailbox.c/h` translating `mailbox_list`/`mail_storage`
     entries to JMAP Mailbox fields: `id`, `name`, `parentId`, `role`,
     `unreadEmails`, `totalEmails`, `unreadThreads`, `totalThreads`,
     `myRights`, `isSubscribed` and `sortOrder`.
  2. Implement stable, non-reversible ID encoding from Dovecot mailbox GUID
     (no raw paths in API responses).
  3. Implement special-use role mapping (`inbox`, `sent`, `drafts`, `trash`,
     `junk`, `archive`) from Dovecot special-use flags.
  4. Add CTest cases for hierarchy, role mapping and ID stability using
     synthetic mailbox fixtures.
- **Acceptance criteria**:
  - Mailbox IDs are stable across requests and contain no filesystem paths.
  - Counts and state reflect synthetic storage fixtures deterministically.
  - `urn:ietf:params:jmap:mail` stays gated until the R10 conformance checkpoint.
- **Docker verification**: baseline + CTest with synthetic maildir.

### R06 - Email object model and blob/fetch

- **Milestone**: `0.2` · **Depends on**: R05 · **Branch**: `roadmap/r06-email-blob-model`
- **Issue title**: `R06: Implement Email object model and blob/fetch endpoints`
- **Objective**: Serialize mail messages and expose bounded blob download/upload.
- **Implementation steps**:
  1. Add `src/jmap-email.c/h` building Email objects from Dovecot
     `mail`/`message_part` APIs: `id`, `blobId`, `threadId`, `mailboxIds`,
     `keywords`, `size`, `receivedAt`, `headers`, `subject`, `from`, `to`,
     `bodyStructure`, `bodyValues`, `hasAttachment`.
  2. Enforce header and bodyValue size caps; exclude or sanitize dangerous
     content; never render active HTML.
  3. Implement bounded `GET /jmap/download/...` and `POST /jmap/upload/...`
     using Dovecot storage streams, with authenticated account scoping and
     path-traversal checks.
  4. Add CTest cases for MIME parsing, header folding, size bounds and blob
     ID validation.
- **Acceptance criteria**:
  - Synthetic messages serialize to valid JMAP Email objects within bounds.
  - Download/upload reject cross-account and malformed blob IDs.
  - No raw `<script>` execution path or external fetch introduced.
- **Docker verification**: baseline + CTest MIME corpus in `tests/fixtures/`.

### R07 - Read-only core mail methods

- **Milestone**: `0.2` · **Depends on**: R06 · **Branch**: `roadmap/r07-read-mail-methods`
- **Issue title**: `R07: Implement read-only core mail methods`
- **Objective**: Implement RFC 8621 read methods with capability checks.
- **Implementation steps**:
  1. Implement `Mailbox/get`, `Mailbox/changes`, `Email/get`,
     `Email/changes`, `Email/query`, `Email/queryChanges`.
  2. Add `src/jmap-state.c/h` for state tokens and change detection over
     Dovecot storage/modseq; reject obsolete or invalid state tokens with
     `cannotCalculateChanges`.
  3. Bound `position`, `limit`, `anchor` and result set sizes.
  4. Add CTest cases per method including error paths and reference resolution.
- **Acceptance criteria**:
  - All six methods pass synthetic fixtures with deterministic results.
  - No method mutates storage; capabilities checked per call.
- **Docker verification**: baseline + CTest method-level suite.

### R08 - Write methods: Email/set and Mailbox/set

- **Milestone**: `0.2` · **Depends on**: R07 · **Branch**: `roadmap/r08-write-mail-methods`
- **Issue title**: `R08: Implement Email/set and Mailbox/set write methods`
- **Objective**: Support creation, update and destruction of mailboxes and
  emails/drafts with per-object outcomes and consistent state.
- **Implementation steps**:
  1. Implement `Mailbox/set` (`create`, `update`, `destroy`) mapping to Dovecot
     mailbox create/rename/delete; validate hierarchy and role conflicts.
  2. Implement `Email/set` (`create`, `update`, `destroy`) mapping to
     `mail_storage` copy/flag/append operations; implement `createdIds`
     references and per-object failure recovery.
  3. Enforce authorization on every target mailbox and reject cross-account
     references.
  4. Add CTest cases for atomicity, partial failures, invalid references and
     bounds.
- **Acceptance criteria**:
  - Synthetic fixtures confirm create/update/destroy semantics and rollback on
    failure.
  - No write occurs without a validated authenticated account and capability.
- **Docker verification**: baseline + CTest write suite on disposable fixtures.

### R09 - Email submission

- **Milestone**: `0.2` · **Depends on**: R08 · **Branch**: `roadmap/r09-submission`
- **Issue title**: `R09: Implement JMAP EmailSubmission methods`
- **Objective**: Support `EmailSubmission/get`, `EmailSubmission/changes` and
  `EmailSubmission/set` using Dovecot submission facilities.
- **Implementation steps**:
  1. Add `src/jmap-submission.c/h` for submission records, envelope, identity
     validation and status mapping.
  2. Integrate with Dovecot's submission path; bound recipients and message
     size; forbid unauthenticated relay.
  3. Map send failures to RFC 8620/8621 problem details without leaking
     internal relay details.
  4. Add CTest cases with a mock submission sink (no real mail is sent).
- **Acceptance criteria**:
  - Synthetic submission tests pass against a mock sink; zero real messages
    sent.
  - Submission capability advertised only when implemented.
- **Docker verification**: baseline + CTest with mock submission sink.

### R10 - Search and filter operators

- **Milestone**: `0.3` · **Depends on**: R07 · **Branch**: `roadmap/r10-search-filter`
- **Issue title**: `R10: Implement JMAP queryFilter operators`
- **Objective**: Add RFC 8621 `FilterCondition`, `FilterOperator`, comparator
  and position/anchor semantics without unsafe search concatenation.
- **Implementation steps**:
  1. Add `src/jmap-filter.c/h` to validate and evaluate filter ASTs against
     cached/synthetic message metadata and Dovecot search APIs.
  2. Enforce AST depth, condition count and string-length limits.
  3. Implement comparators (`receivedAt`, `size`, `subject`, `from`, `to`,
     `hasAttachment`, `mailboxIds`, `keywords`) with safe, parameterized
     storage calls.
  4. Add CTest cases for nested operators, invalid filters and limit
     enforcement.
- **Acceptance criteria**:
  - Filter AST cannot inject search syntax or exceed bounds.
  - Synthetic fixture results match expected deterministic set.
- **Docker verification**: baseline + CTest filter corpus.

### R11 - Security hardening and abuse controls

- **Milestone**: `0.3` · **Depends on**: R04 · **Branch**: `roadmap/r11-security-hardening`
- **Issue title**: `R11: Harden HTTP boundary and abuse controls`
- **Objective**: Harden every untrusted-input path and add structured audit
  logging.
- **Implementation steps**:
  1. Add request timeouts, slow-client protection and per-account concurrency
     limits.
  2. Audit all `malloc`/`strdup`/buffer operations for integer overflow and
     null checks; use Dovecot memory pools where appropriate.
  3. Ensure TLS termination guidance and authentication requirements are
     documented; refuse plain credentials over untrusted listeners by default.
  4. Add JSON-safe structured audit log (request ID, method, outcome, duration)
     with no message bodies or credentials.
  5. Add CTest cases for oversized/malformed inputs, timeout configuration and
     redaction of logs.
- **Acceptance criteria**:
  - All input paths bounded; no secret or mail content in logs.
  - Static analysis and CI security checks clean.
- **Docker verification**: baseline + synthetic abuse-input CTest corpus +
  `gitleaks` via local tool if available (CI always runs it).

### R12 - Synthetic Docker integration test suite

- **Milestone**: `0.3` · **Depends on**: R04 · **Branch**: `roadmap/r12-synthetic-integration`
- **Issue title**: `R12: Build synthetic Docker integration test suite`
- **Objective**: Exercise HTTP worker, auth mock and Dovecot storage end to end
  inside the development container using synthetic fixtures only.
- **Implementation steps**:
  1. Add `tests/integration/` with a synthetic Dovecot config, fixture maildir,
     fixture userdb/passdb and fake auth socket in `tests/fixtures/`.
  2. Add a Python pytest harness (docs/test dependency only, not runtime) that
     starts the worker in the container, authenticates with synthetic
     credentials, and exercises session, mailbox, email and error flows.
  3. Wire an `integration` job into `.github/workflows/ci.yml` (using the
     Ubuntu 26.04 container) and add it to `CI / gate` `needs`.
  4. Document how to run the suite in `docs/development/testing.md`.
- **Acceptance criteria**:
  - Suite runs fully in Docker with no external network or real mail data.
  - `CI / gate` includes the integration job and passes.
- **Docker verification**: `docker compose -f dev/compose.yml run --rm dev ...`
  running baseline + pytest integration suite.

### R13 - Packaging and release engineering

- **Milestone**: `1.0` · **Depends on**: R01, R12 · **Branch**: `roadmap/r13-packaging-release`
- **Issue title**: `R13: Finalise packaging and CalVer release engineering`
- **Objective**: Make Debian packaging, conffile preservation, versioning and
  release notes production-ready.
- **Implementation steps**:
  1. Verify module paths, dependency floor (`dovecot-core (>= 2.4.2)`),
     `conffiles` behaviour and ABI version symbol.
  2. Add package upgrade test in Docker (disposable container only) checking
     that `95-jmap.conf` modifications are preserved.
  3. Wire CalVer `YYYY.MM.N` into `.github/workflows/release.yml` and
     `.github/release-drafter.yml`; verify draft creation and attestation.
  4. Update `docs/development/releasing.md` and `CHANGELOG.md` rules.
- **Acceptance criteria**:
  - `lintian --fail-on error` clean for both CI `0.0.0` and CalVer builds.
  - Conffile preservation verified in a disposable container.
  - Release dry run produces a draft with attested `.deb` and no published
    release without owner authorization.
- **Docker verification**: baseline + disposable-container package install and
  conffile upgrade check (no real server).

### R14 - Quality gates and documentation completion

- **Milestone**: `1.0` · **Depends on**: R12, R13 · **Branch**: `roadmap/r14-quality-docs`
- **Issue title**: `R14: Enable quality gates and complete documentation`
- **Objective**: Replace fail-closed quality skeleton with authorized
  SonarQube Cloud and Codecov scans; finish user documentation.
- **Implementation steps**:
  1. With owner authorization, enable SonarQube Cloud project
     `timlaing_dovecot-jmap-plugin` and Codecov OIDC upload; replace
     `.github/workflows/code-quality.yml` fail-closed skeleton with real
     pinned-action jobs and gcov coverage.
  2. Complete MkDocs pages: `usage.md`, `configuration.md`,
     `troubleshooting.md`, migration/upgrade notes.
  3. Enable mandatory CodeRabbit/Copilot review policy from v1.0 as recorded in
     `AGENTS.md` and `.coderabbit.yaml`.
  4. Ensure strict MkDocs build (`uv run --locked --no-build mkdocs build --strict`).
- **Acceptance criteria**:
  - No fail-closed skeleton remains presented as a passing check.
  - Docs build strictly; quality gate config matches real, verified checks.
- **Docker verification**: baseline + strict MkDocs build.

### R15 - v1.0 release gate and publication

- **Milestone**: `1.0` · **Depends on**: R09-R14 · **Branch**: `roadmap/r15-v1-release-gate`
- **Issue title**: `R15: v1.0 release gate and publication`
- **Objective**: Final independent review, changelog and owner-authorized
  publication of the first CalVer release.
- **Implementation steps**:
  1. Confirm every `0.1`-`1.0` issue closed and merged via squash; run
     `scripts/check-roadmap.py`.
  2. Update `CHANGELOG.md` heading to `[YYYY.MM.N] - YYYY-MM-DD`; leave a fresh
     empty `[Unreleased]` section.
  3. Run `.github/workflows/release.yml` with `publish: false`, verify artifact,
     release notes and quality gate.
  4. Obtain explicit owner authorization, then publish the draft and mark
     latest; update `docs/roadmap.md` and
     [bootstrap-record.md](https://github.com/timlaing/dovecot-jmap-plugin/blob/main/docs/development/bootstrap-record.md) with the verified evidence.
- **Acceptance criteria**:
  - Roadmap check script passes; all required checks green on the release
    commit; independent review evidence recorded.
  - Release published only after explicit owner authorization.
- **Docker verification**: baseline + package checks on the release commit.

## 7. GitHub issue and PR creation/merge procedure

### 7.1 Bootstrap: labels, milestones and issues

Run once from a clean checkout of `main` (idempotent - rerunning creates
nothing):

```sh
./scripts/bootstrap-roadmap.sh
python3 scripts/check-roadmap.py
```

The script creates:

- labels: `roadmap`, `feature`, `fix`, `breaking`, `internal`, `dependencies`,
  `documentation`, `maintenance`, `bug`, `enhancement`;
- milestones: `0.1`, `0.2`, `0.3`, `1.0`;
- 16 issues `R00`-`R15`, each with the `roadmap` label, milestone, Release
  Drafter label, branch name, dependency list, scope, acceptance criteria and
  Docker-only verification steps.

`scripts/check-roadmap.py` verifies exactly one open/closed issue per ID, the
`roadmap` label, the expected milestone, and a cycle-free dependency graph.
The verified issue map is recorded in
[bootstrap-record.md](https://github.com/timlaing/dovecot-jmap-plugin/blob/main/docs/development/bootstrap-record.md).

### 7.2 Per-item PR lifecycle

For each roadmap item `Rnn`:

1. **Verify dependencies**: every ID in `Depends on` is merged into `main`.
2. **Branch**: `git switch main && git pull --ff-only &&
git switch -c roadmap/rNN-short-name`.
3. **Implement inside Docker** (section 8) with conventional commits; never
   bypass pre-commit (`--no-verify`).
4. **Push only with owner approval**; ask before pushing unless already
   approved.
5. **Open PR** via `gh pr create --base main` using
   `.github/PULL_REQUEST_TEMPLATE.md`:
   - title `Rnn: <issue title>` (conventional prefix where appropriate);
   - body: `Closes #<issue>`, `Roadmap ID: Rnn`, scope, commands with actual
     results, security impact, docs and Release Drafter label, review
     checklist, head SHA;
   - assign the owner as **assignee**, never as reviewer;
   - for same-repo PRs do not set `maintainer_can_modify` (it fails with 422);
     tick the template checkbox instead.
6. **Wait for checks** (do not ask whether to keep watching):
   `CI / gate` (build, unit-tests, config-checks), `Docs`, `dependency-review`,
   `secret-scan`. Never bypass the `main protection` ruleset.
7. **Review**: independent review evidence on the current head; CodeRabbit and
   Copilot optional before v1.0, mandatory from v1.0 (R14). Resolve fixed
   review threads via the GraphQL `resolveReviewThread` API before expecting
   approval; request re-review after each fix push.
8. **Merge**: squash merge only (auto-merge allowed), then verify the merge.
   Preserve any unmerged local work before removing the branch and worktree.
9. **Record**: update the issue map in `docs/roadmap.md` if numbering changed,
   update `CHANGELOG.md` for user-facing changes, and update the local plan in
   `.opencode/plans/`.

### 7.3 Ruleset and merge guarantees

The `main protection` ruleset (see bootstrap record for the live ID) enforces:
PR required, `CI / gate` required with strict up-to-date policy, required
review-thread resolution, no force push, no deletion, 0 bypass actors. Combined
with repository settings (squash-only + auto-merge, delete merged branches,
secret scanning + push protection, Dependabot security updates), every roadmap
merge must satisfy these controls without exception.

## 8. Docker-based implementation and testing workflow

All code implementation and testing uses the repository's Docker environment:

```sh
# Interactive shell with Ubuntu 26.04 + Dovecot 2.4 dev headers
docker compose -f dev/compose.yml run --rm dev bash

# One-shot baseline from host
docker compose -f dev/compose.yml run --rm dev bash -euc '
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
  cmake --build build --parallel
  ctest --test-dir build --output-on-failure
  scripts/check.sh
'

# Package build and lint
docker compose -f dev/compose.yml run --rm dev bash -euc '
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DJMAP_VERSION=0.0.0
  cmake --build build --parallel
  cpack --config build/CPackConfig.cmake -G DEB -B dist
  lintian --fail-on error dist/*.deb
'
```

`.devcontainer/devcontainer.json` provides the same image for editor-based
work. `scripts/check.sh` labels unavailable tools as `SKIP`; CI installs all
tooling so no step is skipped there.

Test layers: CTest unit tests (ABI, JSON, bounds, auth, methods, filters),
config checks (yamllint, markdownlint-cli2, actionlint, shellcheck), package
checks (`cpack`, `lintian`, `dpkg-deb --contents`), and from R12 a Python pytest
suite against synthetic Dovecot fixtures in a disposable container.

**Live verification is not part of this workflow.** Any check against a real
Dovecot server or real mailbox is planned and executed separately by the owner.

## 9. Documentation and release synchronisation

| When                  | Update                                                                                                  |
| --------------------- | ------------------------------------------------------------------------------------------------------- |
| Every PR              | `docs/` pages affected by behaviour; `CHANGELOG.md` `[Unreleased]` for user-facing or packaging changes |
| New setting           | `docs/configuration.md` and `jmap.conf`                                                                 |
| New capability/method | `docs/usage.md`, `docs/development/architecture.md`                                                     |
| New workflow/check    | `docs/development/testing.md`, `docs/development/bootstrap-record.md`                                   |
| Release               | `CHANGELOG.md` heading, CalVer tag, draft release notes, `docs/roadmap.md`                              |

`mkdocs.yml` is `strict: true`; broken links or missing nav entries fail CI.

## 10. Risks, decisions and evidence policy

| Risk                                           | Mitigation                                                                                         |
| ---------------------------------------------- | -------------------------------------------------------------------------------------------------- |
| Dovecot 2.4 API drift                          | Pin CI to Ubuntu 26.04 / `dovecot-core >= 2.4.2`; isolate Dovecot calls in `src/jmap-*.c` adapters |
| HTTP server integration assumptions            | R02 validates auth/userdb and privilege drop before any protocol work                              |
| Unbounded memory on hostile JSON               | Mandatory limits before parsing (R03) and abuse corpus (R11)                                       |
| Cross-account data leakage                     | Identity derived only from Dovecot auth; every storage call scoped to that user                    |
| Secret leakage in fixtures                     | Synthetic fixtures only; `gitleaks` in CI and pre-commit `detect-private-key`                      |
| Quality integration available but unconfigured | `code-quality.yml` fails closed until R14; never shown as passing                                  |

### Evidence policy

- Report checks as pass, fail or not run. Never imply macOS compilation proves
  Dovecot compatibility.
- Never claim a check passes without its command and result in the PR.
- Never leave fake working code, invented action SHAs, fake locks, or a check
  that appears to pass without running.
- Ask the owner only for decisions that materially change implementation or
  require account permission, secret, or release authorization.

## 11. Implementation checkpoints and acceptance evidence

Use [JMAP Core, RFC 8620](https://www.rfc-editor.org/rfc/rfc8620.html),
[JMAP Mail, RFC 8621](https://www.rfc-editor.org/rfc/rfc8621.html), and the
[Dovecot 2.4.2 developer documentation](https://doc.dovecot.org/2.4.2/developers/)
as the implementation references. Check applicable RFC errata and verify
Dovecot symbols against the installed headers and linked libraries in R01
and R02. Record the fixture backend, runtime and header versions, and any
backend assumptions in the PR. Start storage testing with synthetic Maildir.
Add other storage backends to the supported matrix only after they pass
the same behavioral checks.

### 0.1 — Dovecot integration and core protocol

- **R00 / #1** — Reuse the bootstrap record and seeded issue map. Verify each
  issue by roadmap ID before acting on it. Open a missing issue only after
  confirming its absence across open and closed issues.
- **R01 / #2** — Build the real settings module with the packaged headers.
  Exercise module loading with defaults, invalid values, and an enabled
  synthetic account. Test propagation into worker configuration. Record the
  supported headers, exported symbols and settings/module installation paths.
- **R02 / #3** — Prove passdb credential verification and canonical userdb
  resolution with real container Dovecot using two synthetic users. Design
  the connection handler and privilege transition around a dedicated process
  per authenticated identity or request. The storage process drops
  supplementary groups and its elevated IDs before opening a mailbox and
  closes inherited privileged descriptors. Verify Dovecot-supported service
  startup, worker reaping and bounded IPC before proceeding to R03.
  Exercise disabled access, auth outage, disconnect cleanup, oversized input
  and two different accounts, including accounts sharing a service UID.
- **R03 / #4** — Keep HTTP request failures, JMAP request-level problem
  documents, per-method errors and per-object errors distinct. Add Core/echo
  as a dispatch conformance test. Resolve result references in call order by
  call ID, method name and RFC path. Keep creation IDs request-scoped and
  return them per RFC 8620. Test the first failing boundary for every limit,
  invalid references, and a mixed request with successful and failed calls.
- **R04 / #5** — Build endpoint templates from trusted configuration and
  keep server-wide capabilities separate from per-account capabilities.
  Exercise redirect, cache behavior, authentication, template expansion,
  account authorization and Session state changes in the container.
  Keep staged feature access in the test harness until the corresponding
  conformance gate passes, including the Core upload/download requirements
  implemented in R06 and RFC 8620 push requirements assigned to R04.

### 0.2 — Account data, mutation, and submission

- **R05 / #6** — Prove mailbox identity survives rename and restart, and
  deletion/recreation gets a distinct identity. Resolve parents and role
  conflicts deterministically. Derive rights and counts from storage rather
  than assuming namespace-wide access. Verify change visibility after
  synthetic IMAP or delivery changes made without going through JMAP.
- **R06 / #7** — Separate Email identity, mailbox membership, MIME part
  identity, and blob lookup. Compare Dovecot GUID behavior across copies,
  moves, UIDVALIDITY resets and index rebuilds. Record the selected
  Dovecot-native persistence and recovery mechanism for any data that cannot
  be derived. Implement bounded expiring upload storage per account, the Core
  upload response, raw message and MIME-part downloads, filename and media
  type handling, and streaming checks for truncation and quota. Verify
  upload expiration and that identical content provides no cross-account
  access. Cover malformed MIME, transfer encodings and body value truncation.
- **R07 / #8** — Track state separately by account and data type. Exercise
  mailbox removal, expunge, multi-mailbox membership, restart and journal
  retention. Check that paginated changes finish at the correct state and
  that unavailable history returns the RFC error. Bind query state to the
  query and ordering, with stable tie-breaks and accurate
  `canCalculateChanges`. Include Mailbox/query, Mailbox/queryChanges,
  Thread/get and Thread/changes in the R07 method inventory, alongside the
  listed Email and Mailbox methods.
- **R08 / #9** — Inventory RFC 8621 write methods including Email/import
  and Email/copy, with defined results for requests involving unsupported
  destination accounts. Check `ifInState` within the mutation's concurrency
  boundary and preserve object-level outcomes for mixed-success requests.
  Prove the consistency of a single Email mutation spanning mailboxes before
  enabling it. Inject storage errors in tests around commit boundaries and
  verify retry behavior, state advancement, recovery, and visibility to
  concurrent Dovecot readers. Derive quota and ACL results from storage.
- **R09 / #10** — Include Identity and EmailSubmission in the RFC method
  inventory, including submission queries and query changes. Verify the
  authorized sender identity and envelope separately from message headers.
  Use a container-only SMTP sink to test accepted, rejected and ambiguous
  outcomes. Establish where submission state survives worker restart and
  how an ambiguous transport outcome is reconciled before retry. Verify
  `onSuccessUpdateEmail` and `onSuccessDestroyEmail` reporting after handoff.
  Keep submission capability gated on the complete method and behavior
  matrix.

### 0.3 — Search, hardening, and integration

- **R10 / #11** — Build typed search criteria, apply the same authorization
  to search and direct lookup, and distinguish RFC filter conditions from
  comparator properties. Exercise ties, Unicode, address matching,
  anchors, filter combinations and query differences after external mail
  changes. Use the base Mail capability for these methods. Before enabling
  it, walk RFC 8621 across Mailbox, Thread, Email, SearchSnippet and
  applicable Core methods, with an executable positive and negative
  case for each advertised behavior. Carry gaps into the owning issue
  before merge.
- **R11 / #12** — Verify framing and resource bounds at each layer,
  including streaming and cancellation, concurrency saturation, and worker
  timeout cleanup. Exercise redaction of credentials, request headers,
  sensitive URL components and mail data. Re-run this matrix against the
  assembled feature set at R15.
- **R12 / #13** — Run a fresh Dovecot instance and the actual packaged
  worker against disposable users, namespaces and SMTP fixtures. Use
  container-local IMAP and delivery fixtures to exercise interleaving with
  JMAP. The harness can land after R04 and each later feature PR adds its
  cases. Release evidence includes the assembled session, sync, upload,
  import, read, search, mutation and submission flows. Capture versions,
  assertions executed, and sanitized diagnostics. Tear down all volumes
  and processes on both success and failure.

### 1.0 — Package, documentation, and release gates

- **R13 / #14** — Build from a clean checkout and install the resulting DEB
  in a clean container. Check ABI and package metadata, config preservation
  over upgrade, default disabled startup, opt-in startup, and removal.
  Install the actual modules and smoke-test a request against the package.
- **R14 / #15** — Cover the supported methods and settings, limitations
  by storage backend, auth and proxy setup, package lifecycle, and error
  diagnostics in docs. Verify each required quality check executes with its
  real inputs and records results. Run strict MkDocs validation.
- **R15 / #16** — Verify every issue against its corresponding merged PR
  and verify the final head in Docker. Require the full protocol,
  isolation, restart, failure recovery, and installed-package matrices.
  Obtain current-head independent, CodeRabbit and Copilot review evidence
  under the release policy. Publish the tested CalVer artifact only after
  the owner authorizes release. Close each milestone when its issues and
  milestone acceptance checks are complete.

### GitHub execution record

For each R01–R15 issue, record its PR URL, reviewed head SHA, merged commit,
and Docker evidence. Compare the seeded issue body with the checkpoints
above before implementation, and carry scope corrections into the owning
issue and its roadmap PR. Verify merged dependencies from GitHub and
current `main` before creating the branch. Parallel PRs need separate
worktrees and disjoint shared files. Treat harness or hardening work merged
early as a foundation and exercise newly added features in their own PRs
and again in the final assembled gate.

### Merged implementation record (R01-R15)

| ID  | PR                         | Squash commit on `main` | Docker verification                                              |
| --- | -------------------------- | ----------------------- | ---------------------------------------------------------------- |
| R00 | root exception (`50b73c6`) | `50b73c6`               | `doveconf -n`, CTest ABI, `lintian`                              |
| R01 | #20                        | `7abd297`               | `doveconf -n`, CTest settings/bounds, `lintian`                  |
| R02 | #21                        | `bb5bcc9`               | synthetic Dovecot auth/userdb smoke, privilege drop              |
| R03 | #22                        | `871cec7`               | RFC 8620 core CTest, envelope and result-reference checks        |
| R04 | #23                        | `e68d412`               | session serialization CTest, 302/SSE smoke                       |
| R05 | #24                        | `9f41639`               | Maildir mailbox model CTest + synthetic storage smoke            |
| R06 | #25                        | `473a7ad`               | Email/blob CTest + upload/download isolation smoke               |
| R07 | #26                        | `8f63f0b`               | state/journal CTest + read-method smoke                          |
| R08 | #27                        | `3cf643b`               | write-method smoke on disposable Maildir                         |
| R09 | #28                        | `ecce3c1`               | mock SMTP sink submission smoke                                  |
| R10 | #29                        | `d8ae6a8`               | filter AST CTest + query/SearchSnippet smoke                     |
| R11 | #30                        | `a417813`               | abuse corpus, GCC `-fanalyzer`, deadline/concurrency smoke       |
| R12 | #31                        | `98d334a`               | pytest Docker integration suite in `CI / gate`                   |
| R13 | #32                        | `cb2e783`               | CI + CalVer packages, conffile upgrade check, release dry run    |
| R14 | #33                        | `ea3a6ad`               | gcov coverage floor, GCC analyzer, strict MkDocs docs            |
| R15 | gate                       | pending                 | `scripts/check-release-gate.py`, draft-only release verification |

Docker evidence commands for the assembled head:
`scripts/check.sh`, `scripts/check-static-analysis.sh`, `scripts/check-package.sh`,
`scripts/check-coverage.sh`, `python3 -m pytest -q tests/integration`,
`JMAP_*_CHECKS=1 scripts/smoke-worker.sh`. Publication of a CalVer release
requires explicit owner authorization and is never automated by these checks.
