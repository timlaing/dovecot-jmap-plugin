#!/usr/bin/env python3
# Verify the v1.0 release gate from GitHub state and local repository files.
# Read-only: never publishes a release or modifies issues/PRs.

import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = "timlaing/dovecot-jmap-plugin"


def run(cmd, check=True):
    result = subprocess.run(cmd, cwd=ROOT, text=True, capture_output=True)
    if check and result.returncode != 0:
        print(f"FAIL command {' '.join(cmd)}: {result.stderr.strip()}", file=sys.stderr)
        sys.exit(1)
    return result


def check_roadmap():
    roadmap = run(["python3", "scripts/check-roadmap.py"])
    print(roadmap.stdout.strip())


def check_issues():
    issues = json.loads(run(["gh", "api", f"repos/{REPO}/issues?state=all&per_page=100"]).stdout)
    by_number = {issue["number"]: issue for issue in issues}
    errors = []
    for number in range(1, 17):
        issue = by_number.get(number)
        if issue is None:
            errors.append(f"issue #{number} missing")
            continue
        if issue["state"] != "closed":
            errors.append(f"{issue['title']} (#{number}) is not closed")
        labels = {label["name"] for label in issue.get("labels", [])}
        if "roadmap" not in labels:
            errors.append(f"issue #{number} missing roadmap label")
    print("issues: verified R00-R15 (#1-#16)")
    return errors


def check_changelog():
    if "## [Unreleased]" not in (ROOT / "CHANGELOG.md").read_text():
        return ["CHANGELOG.md missing [Unreleased] section"]
    print("changelog: [Unreleased] section present")
    return []


def check_ci():
    runs = json.loads(
        run(
            [
                "gh",
                "run",
                "list",
                "--workflow=CI",
                "--branch=main",
                "--limit=1",
                "--json=conclusion,headSha,status",
            ]
        ).stdout
    )
    if not runs or runs[0].get("conclusion") != "success":
        return ["latest main CI workflow is not green"]
    print(f"CI: green on {runs[0]['headSha'][:12]}")
    return []


def main():
    errors = []
    check_roadmap()
    errors.extend(check_issues())
    errors.extend(check_changelog())
    if "--require-ci" in sys.argv:
        errors.extend(check_ci())
    if errors:
        for error in errors:
            print(f"FAIL {error}", file=sys.stderr)
        return 1
    print("PASS release gate: all roadmap issues closed, roadmap graph valid")
    return 0


if __name__ == "__main__":
    sys.exit(main())
