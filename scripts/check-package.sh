#!/usr/bin/env bash
# Validate CI and CalVer Debian packages, metadata, conffile preservation and
# absence of default web-server installation/configuration.
# Must run inside the disposable Ubuntu 26.04 / Dovecot 2.4 container.
set -euo pipefail

cd "$(dirname "$0")/.."

TMPDIR="$(mktemp -d /tmp/jmap-package-check.XXXXXX)"
trap 'rm -rf "$TMPDIR"' EXIT
ARCH="$(dpkg --print-architecture)"
EXPECTED_DEPENDS='dovecot-core (>= 2.4.2), libc6'
EXPECTED_SUGGESTS='apache2, nginx-light | nginx'
WEB_SERVER_PACKAGES=(apache2 nginx nginx-core nginx-full nginx-light)
WEB_SERVER_CONFIG_DIRS=(/etc/apache2 /etc/nginx)

snapshot_web_server_state() {
  local target="$1" pkg status dir
  : > "$target"
  for pkg in "${WEB_SERVER_PACKAGES[@]}"; do
    status="$(dpkg-query -W -f='${db:Status-Status}' "$pkg" 2>/dev/null || true)"
    printf 'pkg:%s=%s\n' "$pkg" "$status" >> "$target"
  done
  for dir in "${WEB_SERVER_CONFIG_DIRS[@]}"; do
    if [[ -d "$dir" ]]; then
      printf 'dir:%s=present\n' "$dir" >> "$target"
    else
      printf 'dir:%s=absent\n' "$dir" >> "$target"
    fi
  done
}

assert_web_server_unchanged() {
  local baseline="$1" label="$2" current="$TMPDIR/webserver-current"
  snapshot_web_server_state "$current"
  if ! cmp -s "$baseline" "$current"; then
    printf 'FAIL %s: %s installed or configured a web server by default\n' \
      "$0" "$label" >&2
    diff -u "$baseline" "$current" >&2 || true
    exit 1
  fi
}

build_package() {
  local version="$1"
  local build="$TMPDIR/build-$version"
  cmake -S . -B "$build" -DCMAKE_BUILD_TYPE=Release -DJMAP_VERSION="$version" >/dev/null
  cmake --build "$build" --parallel >/dev/null
  cpack --config "$build/CPackConfig.cmake" -G DEB -B "$TMPDIR/dist" >/dev/null
  local deb="$TMPDIR/dist/dovecot-jmap-plugin_${version}-1_${ARCH}.deb"
  [[ -f "$deb" ]]
  if ! lintian --fail-on error "$deb" >/dev/null; then
    printf 'FAIL %s: lintian --fail-on error rejected %s\n' "$0" "$deb" >&2
    exit 1
  fi
  dpkg-deb --contents "$deb" > "$TMPDIR/contents-$version"
  grep -q 'usr/lib/dovecot/modules/lib25_jmap_plugin.so' "$TMPDIR/contents-$version"
  grep -q 'usr/lib/dovecot/modules/settings/lib25_jmap_settings.so' "$TMPDIR/contents-$version"
  grep -q 'usr/lib/dovecot/dovecot-jmap-http' "$TMPDIR/contents-$version"
  grep -q 'etc/dovecot/conf.d/95-jmap.conf' "$TMPDIR/contents-$version"
  if grep -Eq '(usr/sbin/(apache2|nginx)|etc/(apache2|nginx)/)' "$TMPDIR/contents-$version"; then
    printf 'FAIL %s: package %s must not ship web server binaries or config\n' \
      "$0" "$deb" >&2
    exit 1
  fi
  local depends suggests
  depends="$(dpkg-deb -f "$deb" Depends)"
  suggests="$(dpkg-deb -f "$deb" Suggests)"
  if [[ "$depends" != "$EXPECTED_DEPENDS" ]]; then
    printf 'FAIL %s: expected Depends "%s", got "%s"\n' "$0" "$EXPECTED_DEPENDS" "$depends" >&2
    exit 1
  fi
  if [[ "$suggests" != "$EXPECTED_SUGGESTS" ]]; then
    printf 'FAIL %s: expected Suggests "%s", got "%s"\n' "$0" "$EXPECTED_SUGGESTS" "$suggests" >&2
    exit 1
  fi
  dpkg-deb --control "$deb" "$TMPDIR/control-$version"
  grep -qx '/etc/dovecot/conf.d/95-jmap.conf' "$TMPDIR/control-$version/conffiles"
  printf '%s\n' "$deb"
}

CI_DEB="$(build_package 0.0.0)"
CALVER_DEB="$(build_package 2026.12.0)"

snapshot_web_server_state "$TMPDIR/webserver-before"

# Disposable-container upgrade check: local conffile edits must survive.
dpkg --install "$CI_DEB" >/dev/null
assert_web_server_unchanged "$TMPDIR/webserver-before" 'CI 0.0.0 install'
printf '# synthetic-conffile-upgrade-marker\n' >> /etc/dovecot/conf.d/95-jmap.conf
dpkg --install "$CALVER_DEB" >/dev/null
assert_web_server_unchanged "$TMPDIR/webserver-before" 'CalVer 2026.12.0 upgrade'
grep -qx '# synthetic-conffile-upgrade-marker' /etc/dovecot/conf.d/95-jmap.conf

printf 'PASS package checks: CI 0.0.0, CalVer 2026.12.0, Suggests, lintian, conffile preservation, no default web server\n'
