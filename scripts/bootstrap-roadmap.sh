#!/usr/bin/env bash
# Idempotent bootstrap of labels, milestones and roadmap issues (R00-R15).
# Re-running creates nothing that already exists.
set -euo pipefail

cd "$(dirname "$0")/.."
repo="$(gh repo view --json nameWithOwner --jq .nameWithOwner)"

ensure_label() {
  local name="$1" color="$2" description="$3"
  if ! gh api "repos/$repo/labels/$name" >/dev/null 2>&1; then
    gh api -X POST "repos/$repo/labels" \
      -f name="$name" -f color="$color" -f description="$description" >/dev/null
    printf 'created label: %s\n' "$name"
  fi
}

declare -A MILESTONE_NUMBERS
ensure_milestone() {
  local title="$1" description="$2" number
  number="$(gh api "repos/$repo/milestones?state=all&per_page=100" \
    --jq ".[] | select(.title == \"$title\") | .number")"
  if [[ -z "$number" ]]; then
    number="$(gh api -X POST "repos/$repo/milestones" \
      -f title="$title" -f description="$description" --jq .number)"
    printf 'created milestone: %s (#%s)\n' "$title" "$number"
  fi
  MILESTONE_NUMBERS["$title"]="$number"
}

ensure_label roadmap        "0E8A16" "Implementation roadmap item (R00-R15)"
ensure_label feature        "A2EEEF" "New feature (Release Drafter: minor)"
ensure_label fix            "D73A4A" "Bug fix (Release Drafter: patch)"
ensure_label breaking       "B60205" "Breaking change (Release Drafter: major)"
ensure_label internal       "FBCA04" "Internal tooling, CI or maintenance"
ensure_label dependencies   "0366D6" "Dependency update"
ensure_label documentation  "0075CA" "Documentation update"
ensure_label maintenance    "C5DEF5" "Maintenance task"
ensure_label bug            "D73A4A" "Something is not working"
ensure_label enhancement    "A2EEEF" "New feature or request"

ensure_milestone 0.1 "Scaffold, Dovecot 2.4 settings, HTTP auth, RFC 8620 core and session"
ensure_milestone 0.2 "RFC 8621 mailbox, email, read/write methods and submission"
ensure_milestone 0.3 "Search/filter, hardening and synthetic Docker integration suite"
ensure_milestone 1.0 "Packaging, quality gates and v1.0 release gate"

declare -a ISSUES=(
  "R00|Bootstrap repository scaffold and settings|0.1|internal|-|direct-main exception"
  "R01|Implement Dovecot 2.4 settings framework|0.1|feature|R00|roadmap/r01-dovecot-settings"
  "R02|Add HTTP worker skeleton and Dovecot auth integration|0.1|feature|R01|roadmap/r02-http-auth-worker"
  "R03|Implement RFC 8620 core request/response engine|0.1|feature|R02|roadmap/r03-core-engine"
  "R04|Implement session endpoint and capability negotiation|0.1|feature|R03|roadmap/r04-session-capabilities"
  "R05|Implement Mailbox model over Dovecot storage|0.2|feature|R04|roadmap/r05-mailbox-model"
  "R06|Implement Email object model and blob/fetch endpoints|0.2|feature|R05|roadmap/r06-email-blob-model"
  "R07|Implement read-only core mail methods|0.2|feature|R06|roadmap/r07-read-mail-methods"
  "R08|Implement Email/set and Mailbox/set write methods|0.2|feature|R07|roadmap/r08-write-mail-methods"
  "R09|Implement JMAP EmailSubmission methods|0.2|feature|R08|roadmap/r09-submission"
  "R10|Implement JMAP queryFilter operators|0.3|feature|R07|roadmap/r10-search-filter"
  "R11|Harden HTTP boundary and abuse controls|0.3|feature|R04|roadmap/r11-security-hardening"
  "R12|Build synthetic Docker integration test suite|0.3|internal|R04|roadmap/r12-synthetic-integration"
  "R13|Finalise packaging and CalVer release engineering|1.0|internal|R01, R12|roadmap/r13-packaging-release"
  "R14|Enable quality gates and complete documentation|1.0|internal|R12, R13|roadmap/r14-quality-docs"
  "R15|v1.0 release gate and publication|1.0|breaking|R09, R10, R11, R12, R13, R14|roadmap/r15-v1-release-gate"
)

# Map existing Rnn: titles to issue numbers so dependencies link correctly.
declare -A ISSUE_NUMBERS
while IFS=$'\t' read -r number title; do
  if [[ "$title" =~ ^(R[0-9]{2}): ]]; then
    ISSUE_NUMBERS["${BASH_REMATCH[1]}"]="$number"
  fi
done < <(gh api "repos/$repo/issues?state=all&per_page=100" \
  --jq '.[] | select(.pull_request == null) | [.number, .title] | @tsv')

body_for() {
  local id="$1" title="$2" milestone="$3" depends="$4" branch="$5"
  local deps_text="None"
  if [[ "$depends" != "-" ]]; then
    deps_text=""
    local item
    IFS=',' read -ra items <<< "$depends"
    for item in "${items[@]}"; do
      item="$(echo "$item" | tr -d ' ')"
      deps_text+="- ${item} (#${ISSUE_NUMBERS[$item]:-?})\n"
    done
  fi
  # shellcheck disable=SC2016  # Markdown backticks are literal text, not command substitution.
  printf 'Roadmap ID: **%s**  \nMilestone: `%s`  \nBranch: `%s`\n\n## Objective\n\n%s\n\n## Dependencies\n\n%b\n## Scope and implementation\n\nSee [Implementation plan](docs/development/implementation-plan.md), section 6 (%s), for the detailed steps, files, settings and acceptance criteria.\n\n## Acceptance criteria\n\n- Implemented in C99 with `-Wall -Wextra -Werror` and verified inside the Ubuntu 26.04 Docker container (`dev/compose.yml`).\n- `cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug`, `cmake --build build --parallel`, `ctest --test-dir build --output-on-failure` and `scripts/check.sh` pass.\n- Docs and `CHANGELOG.md` `[Unreleased]` updated where user-facing.\n- No secrets, real mail, hostnames or organization identities in code, fixtures or docs.\n- **No live verification against a real Dovecot server or mailbox is part of this issue.**\n\n## PR creation and merge checklist\n\n- [ ] Branch from current `main`: `%s`\n- [ ] PR into `main` using `.github/PULL_REQUEST_TEMPLATE.md` with `Closes #<this issue>`, `Roadmap ID: %s` and a Release Drafter label\n- [ ] `CI / gate` green and independent review evidence on the current head\n- [ ] Squash merge only; delete merged local branch\n' \
    "$id" "$milestone" "$branch" "$title" "$deps_text" "$id" "$branch" "$id"
}

for row in "${ISSUES[@]}"; do
  IFS='|' read -r id title milestone release_label depends branch <<< "$row"
  full_title="$id: $title"
  if [[ -n "${ISSUE_NUMBERS[$id]:-}" ]]; then
    printf 'exists %s -> #%s\n' "$id" "${ISSUE_NUMBERS[$id]}"
    continue
  fi
  body="$(body_for "$id" "$title" "$milestone" "$depends" "$branch")"
  created="$(gh api -X POST "repos/$repo/issues" \
    -f title="$full_title" \
    -f body="$body" \
    -F milestone="${MILESTONE_NUMBERS[$milestone]}" \
    -f "labels[]=roadmap" \
    -f "labels[]=$release_label" \
    --jq '.number')"
  ISSUE_NUMBERS["$id"]="$created"
  printf 'created %s -> #%s\n' "$id" "$created"
done

printf '\nIssue map:\n'
for id in "${!ISSUE_NUMBERS[@]}"; do
  printf '  %s -> #%s\n' "$id" "${ISSUE_NUMBERS[$id]}"
done | sort -V
