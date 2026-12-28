# Releasing

Releases use CalVer `YYYY.MM.N` (year, month, patch counter within the month)
and are published only with owner authorization.

1. Confirm all roadmap items for the milestone are merged and
   [quality gates](https://github.com/timlaing/dovecot-jmap-plugin/blob/main/codecov.yml)
   are green.
2. Update `CHANGELOG.md`: rename `[Unreleased]` to `[YYYY.MM.N] - YYYY-MM-DD`,
   leave no empty `[Unreleased]` section and add no comparison-links footer.
3. Run `.github/workflows/release.yml` via `workflow_dispatch` with the CalVer
   version and `publish: false`. It builds and lints the `.deb`, attests the
   artifact, and creates/updates a draft release.
4. Verify artifact contents and release notes.
5. Rerun with `publish: true` (or publish the draft via `gh release edit`) to
   publish and mark latest.
6. Merge the changelog PR with a Release Drafter label.

Never bypass checks or cut a release from an unverified commit.
