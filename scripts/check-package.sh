#!/usr/bin/env bash
# Validate CI and CalVer Debian packages and conffile preservation.
# Must run inside the disposable Ubuntu 26.04 / Dovecot 2.4 container.
set -euo pipefail

cd "$(dirname "$0")/.."

TMPDIR="$(mktemp -d /tmp/jmap-package-check.XXXXXX)"
trap 'rm -rf "$TMPDIR"' EXIT
ARCH="$(dpkg --print-architecture)"

build_package() {
  local version="$1"
  local build="$TMPDIR/build-$version"
  cmake -S . -B "$build" -DCMAKE_BUILD_TYPE=Release -DJMAP_VERSION="$version" >/dev/null
  cmake --build "$build" --parallel >/dev/null
  cpack --config "$build/CPackConfig.cmake" -G DEB -B "$TMPDIR/dist" >/dev/null
  local deb="$TMPDIR/dist/dovecot-jmap-plugin_${version}-1_${ARCH}.deb"
  [[ -f "$deb" ]]
  lintian --fail-on error "$deb" >/dev/null
  dpkg-deb --contents "$deb" > "$TMPDIR/contents-$version"
  grep -q 'usr/lib/dovecot/modules/lib25_jmap_plugin.so' "$TMPDIR/contents-$version"
  grep -q 'usr/lib/dovecot/modules/settings/lib25_jmap_settings.so' "$TMPDIR/contents-$version"
  grep -q 'usr/lib/dovecot/dovecot-jmap-http' "$TMPDIR/contents-$version"
  grep -q 'etc/dovecot/conf.d/95-jmap.conf' "$TMPDIR/contents-$version"
  dpkg-deb -f "$deb" Depends | grep -q 'dovecot-core (>= 2.4.2)'
  dpkg-deb --control "$deb" "$TMPDIR/control-$version"
  grep -qx '/etc/dovecot/conf.d/95-jmap.conf' "$TMPDIR/control-$version/conffiles"
  printf '%s\n' "$deb"
}

CI_DEB="$(build_package 0.0.0)"
CALVER_DEB="$(build_package 2026.12.0)"

# Disposable-container upgrade check: local conffile edits must survive.
dpkg --install "$CI_DEB" >/dev/null
printf '# synthetic-conffile-upgrade-marker\n' >> /etc/dovecot/conf.d/95-jmap.conf
dpkg --install "$CALVER_DEB" >/dev/null
grep -qx '# synthetic-conffile-upgrade-marker' /etc/dovecot/conf.d/95-jmap.conf

printf 'PASS package checks: CI 0.0.0, CalVer 2026.12.0, conffile preservation\n'
