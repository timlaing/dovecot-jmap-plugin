#!/usr/bin/env python3
"""Verify the R00-R15 roadmap issues, labels, milestones and dependency graph."""

from __future__ import annotations

import json
import subprocess
import sys

ROADMAP: dict[str, tuple[str, tuple[str, ...]]] = {
    "R00": ("0.1", ()),
    "R01": ("0.1", ("R00",)),
    "R02": ("0.1", ("R01",)),
    "R03": ("0.1", ("R02",)),
    "R04": ("0.1", ("R03",)),
    "R05": ("0.2", ("R04",)),
    "R06": ("0.2", ("R05",)),
    "R07": ("0.2", ("R06",)),
    "R08": ("0.2", ("R07",)),
    "R09": ("0.2", ("R08",)),
    "R10": ("0.3", ("R07",)),
    "R11": ("0.3", ("R04",)),
    "R12": ("0.3", ("R04",)),
    "R13": ("1.0", ("R01", "R12")),
    "R14": ("1.0", ("R12", "R13")),
    "R15": ("1.0", ("R09", "R10", "R11", "R12", "R13", "R14")),
}


def gh(*args: str) -> str:
    """Run a gh CLI command and return stdout."""
    return subprocess.check_output(["gh", *args], text=True)


def load_state():
    repo = gh("repo", "view", "--json", "nameWithOwner", "--jq", ".nameWithOwner").strip()
    issues = json.loads(gh("api", f"repos/{repo}/issues?state=all&per_page=100"))
    milestones = {
        str(m["number"]): m["title"]
        for m in json.loads(gh("api", f"repos/{repo}/milestones?state=all&per_page=100"))
    }
    return issues, milestones


def collect_roadmap_issues(issues):
    found: dict[str, list[dict]] = {rid: [] for rid in ROADMAP}
    for issue in issues:
        if issue.get("pull_request") is not None:
            continue
        title = issue["title"]
        if len(title) >= 3 and title[:3] in ROADMAP and title[3:4] == ":":
            found[title[:3]].append(issue)
    return found


def validate_issues(found, milestones):
    errors: list[str] = []
    for rid, (milestone, _deps) in ROADMAP.items():
        matches = found[rid]
        if len(matches) != 1:
            errors.append(f"{rid}: expected 1 issue, found {len(matches)}")
            continue
        issue = matches[0]
        labels = {label["name"] for label in issue["labels"]}
        if "roadmap" not in labels:
            errors.append(f"{rid} (#{issue['number']}): missing roadmap label")
        if issue["milestone"] is None:
            errors.append(f"{rid} (#{issue['number']}): missing milestone")
        elif milestones.get(str(issue["milestone"]["number"])) != milestone:
            errors.append(
                f"{rid} (#{issue['number']}): expected milestone {milestone}, "
                f"got {milestones.get(str(issue['milestone']['number']))}"
            )
        print(f"{rid} -> #{issue['number']} ({milestone})")
    return errors


def check_cycles():
    indegree = {rid: len(deps) for rid, (_m, deps) in ROADMAP.items()}
    children: dict[str, list[str]] = {rid: [] for rid in ROADMAP}
    for rid, (_m, deps) in ROADMAP.items():
        for dep in deps:
            children[dep].append(rid)
    queue = [rid for rid, count in indegree.items() if count == 0]
    visited = 0
    while queue:
        node = queue.pop()
        visited += 1
        for child in children[node]:
            indegree[child] -= 1
            if indegree[child] == 0:
                queue.append(child)
    return ["dependency graph contains a cycle"] if visited != len(ROADMAP) else []


def main() -> int:
    """Check the live GitHub issue map against ROADMAP."""
    issues, milestones = load_state()
    found = collect_roadmap_issues(issues)
    errors = validate_issues(found, milestones)
    errors.extend(check_cycles())
    if errors:
        print("\n".join(errors), file=sys.stderr)
        return 1
    print("roadmap OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
