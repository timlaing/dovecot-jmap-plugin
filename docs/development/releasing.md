# Releasing

Releases use CalVer `YYYY.MM.N` (year, month, patch counter within the month)
as the release name and `vYYYY.MM.N` as the tag, and are published only with
owner authorization.

1. Confirm all roadmap items for the milestone are merged and
   [quality gates](https://github.com/timlaing/dovecot-jmap-plugin/blob/main/codecov.yml)
   are green.
2. Update `CHANGELOG.md`: rename `[Unreleased]` to `[YYYY.MM.N] - YYYY-MM-DD`,
   leave a fresh empty `[Unreleased]` section and add no comparison-links footer.
3. Validate CI (`0.0.0`) and CalVer packages plus conffile preservation in the
   container with `scripts/check-package.sh`. It checks `lintian --fail-on error`,
   module/binary paths, `dovecot-core (>= 2.4.2)`, the conffiles entry and
   that edits to `/etc/dovecot/conf.d/95-jmap.conf` survive an upgrade.
4. Run `.github/workflows/release.yml` via `workflow_dispatch` with a CalVer
   `version` (`vYYYY.MM.N`, validated by the workflow; packages and release
   names use `YYYY.MM.N`) and `publish: false`.
   It builds and lints native `.deb` packages for `amd64` and `arm64` in a
   matrix, attests each artifact with build provenance, and creates/updates a
   single draft release containing both packages while verifying it remains a
   draft.
5. Verify both artifact architectures, attestations and release notes (dry run).
6. Only with explicit owner authorization, publish via `publish: true` (or
   `gh release edit`) and mark latest; never publish a draft automatically.
7. Merge the changelog PR with a Release Drafter label.

Never bypass checks or cut a release from an unverified commit.
