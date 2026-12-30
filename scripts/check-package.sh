#!/usr/bin/env bash
# Validate CI and CalVer Debian packages, conffile preservation, the opt-in
# systemd unit and fail-closed Apache/nginx proxy snippets.
# Must run inside the disposable Ubuntu 26.04 / Dovecot 2.4 container.
# All configurations and credentials are synthetic; no real mail or hostnames.
set -euo pipefail

cd "$(dirname "$0")/.."

TMPDIR="$(mktemp -d /tmp/jmap-package-check.XXXXXX)"
ARCH="$(dpkg --print-architecture)"
EXPECTED_DEPENDS='dovecot-core (>= 2.4.2), libc6'
EXPECTED_SUGGESTS='apache2, nginx'
WEB_SERVER_PACKAGES=(apache2 nginx nginx-core nginx-full nginx-light)
WEB_SERVER_ACTIVE_DIRS=(
  /etc/apache2/conf-enabled
  /etc/apache2/sites-enabled
  /etc/apache2/mods-enabled
  /etc/nginx/conf.d
  /etc/nginx/sites-enabled
)

# Track installed web-server packages and auto-active config entries. Merely
# creating /etc/apache2 or /etc/nginx for disabled conf-available/snippets
# files is not web-server installation or enablement.
snapshot_web_server_state() {
  local target="$1" pkg status dir
  : > "$target"
  for pkg in "${WEB_SERVER_PACKAGES[@]}"; do
    status="$(dpkg-query -W -f='${db:Status-Status}' "$pkg" 2>/dev/null || true)"
    # dpkg may report empty status for a package absent from the cache before
    # the first install and "not-installed" afterwards; both mean uninstalled.
    printf 'pkg:%s=%s\n' "$pkg" "${status:-not-installed}" >> "$target"
  done
  for dir in "${WEB_SERVER_ACTIVE_DIRS[@]}"; do
    if [[ -d "$dir" ]]; then
      find "$dir" -maxdepth 1 -mindepth 1 -printf '%p=>%l\n' | LC_ALL=C sort >> "$target"
    else
      printf 'dir:%s=absent\n' "$dir" >> "$target"
    fi
  done
}

assert_web_server_unchanged() {
  local baseline="$1" label="$2" current="$TMPDIR/webserver-current"
  snapshot_web_server_state "$current"
  if ! cmp -s "$baseline" "$current"; then
    printf 'FAIL %s: %s installed or enabled a web server by default\n' \
      "$0" "$label" >&2
    diff -u "$baseline" "$current" >&2 || true
    exit 1
  fi
}

assert_no_enabled_proxy() {
  local label="$1" dir
  for dir in "${WEB_SERVER_ACTIVE_DIRS[@]}"; do
    if [[ -d "$dir" ]] && grep -Rqs 'dovecot-jmap-proxy.conf' "$dir"; then
      printf 'FAIL %s: %s left an Apache/nginx proxy snippet enabled\n' \
        "$0" "$label" >&2
      exit 1
    fi
  done
}

CONFFILE=/etc/dovecot/conf.d/95-jmap.conf
DROPIN=/etc/dovecot/conf.d/90-jmap-package-defaults.conf
UNIT=/usr/lib/systemd/system/dovecot-jmap-http.service
APACHE_SNIPPET=/etc/apache2/conf-available/dovecot-jmap-proxy.conf
NGINX_SNIPPET=/etc/nginx/snippets/dovecot-jmap-proxy.conf
DOVECOT_STARTED=0
WORKER=""
APACHE_STARTED=0
NGINX_STARTED=0
CONFFILE_SAVED=0
UNIT_ENABLED_BY_CHECK=0


extract_file() {
  local deb="$1"
  local member="$2"
  local out="$3"
  dpkg-deb --fsys-tarfile "$deb" | tar -xOf - "$member" > "$out"
}

assert_no_active_jmap_settings() {
  local file="$1"
  if grep -Eq '^[[:space:]]*(jmap_[A-Za-z0-9_]+[[:space:]]*=|mail_plugins[[:space:]]*=.*jmap)' "$file"; then
    die "active plugin settings in $file"
  fi
}

assert_active_defaults() {
  local file="$1"
  grep -qx 'jmap_enabled = yes' "$file" || die "$file missing jmap_enabled = yes"
  grep -qx 'jmap_listen = 127.0.0.1' "$file" || die "$file missing jmap_listen = 127.0.0.1"
  grep -qx 'jmap_port = 8080' "$file" || die "$file missing jmap_port = 8080"
  grep -qx 'jmap_allow_plain_auth = no' "$file" || die "$file missing jmap_allow_plain_auth = no"
  if grep -Eq '^[[:space:]]*(jmap_auth_socket|jmap_submission_sink)[[:space:]]*=' "$file"; then
    die "$file must leave jmap_auth_socket and jmap_submission_sink unset"
  fi
}

assert_state_dirs() {
  [[ "$(stat -c '%U:%G %a' /var/lib/dovecot/jmap-uploads)" == 'root:root 1777' ]] ||     die 'jmap-uploads dir must be root:root 1777'
  [[ "$(stat -c '%U:%G %a' /var/lib/dovecot/jmap-state)" == 'root:root 1777' ]] ||     die 'jmap-state dir must be root:root 1777'
}

die() {
  printf 'FAIL %s\n' "$*" >&2
  exit 1
}

systemd_running=0
if [[ -d /run/systemd/system ]] && command -v systemctl >/dev/null 2>&1; then
  systemd_running=1
fi
if [[ "$systemd_running" -eq 0 && "${JMAP_REQUIRE_SYSTEMD_ACTIVE_CHECKS:-0}" == '1' ]]; then
  die 'JMAP_REQUIRE_SYSTEMD_ACTIVE_CHECKS=1 requires systemd as PID 1'
fi
WANTS=/etc/systemd/system/multi-user.target.wants/dovecot-jmap-http.service
POSTINST=/var/lib/dpkg/info/dovecot-jmap-plugin.postinst
PRERM=/var/lib/dpkg/info/dovecot-jmap-plugin.prerm

skip_or_die_active() {
  if [[ "$systemd_running" -eq 1 ]]; then
    return 0
  fi
  if [[ "${JMAP_REQUIRE_SYSTEMD_ACTIVE_CHECKS:-0}" == '1' ]]; then
    die 'systemd active-state assertion skipped but JMAP_REQUIRE_SYSTEMD_ACTIVE_CHECKS=1'
  fi
  printf 'SKIP %s (systemd is not PID 1)\n' "$1"
  return 1
}

assert_unit_enabled() {
  DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin \
    deb-systemd-helper is-enabled dovecot-jmap-http.service >/dev/null 2>&1 || \
    die 'systemd unit not enabled'
  [[ -L "$WANTS" ]] || die 'unit wants symlink missing'
  if [[ "$systemd_running" -eq 1 ]]; then
    systemctl is-enabled --quiet dovecot-jmap-http.service || \
      die 'systemctl reports unit not enabled'
  fi
}

assert_unit_disabled() {
  if DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin \
     deb-systemd-helper is-enabled dovecot-jmap-http.service >/dev/null 2>&1; then
    die 'systemd unit remained enabled'
  fi
  [[ ! -e "$WANTS" ]] || die 'unit wants symlink still present'
  if [[ "$systemd_running" -eq 1 ]] && \
     systemctl is-enabled --quiet dovecot-jmap-http.service; then
    die 'systemctl reports unit still enabled'
  fi
}

assert_unit_stopped() {
  skip_or_die_active 'systemd active-state check' || return 0
  if systemctl is-active --quiet dovecot-jmap-http.service; then
    die 'systemd unit still active after jmap_enabled = no'
  fi
  if curl -s -o /dev/null --max-time 2 http://127.0.0.1:8080/jmap/; then
    die 'worker still serving requests on loopback listener after disabled'
  fi
}

assert_unit_active() {
  skip_or_die_active 'systemd active-state check' || return 0
  systemctl is-active --quiet dovecot-jmap-http.service || \
    die 'systemd unit not active after jmap_enabled = yes'
  for _ in $(seq 1 30); do
    if curl -s -o /dev/null --max-time 2 http://127.0.0.1:8080/jmap/; then
      return 0
    fi
    sleep 0.1
  done
  die 'enabled worker did not bind loopback listener 127.0.0.1:8080'
}

postinst_configure() {
  DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin "$POSTINST" configure "$@"
  UNIT_ENABLED_BY_CHECK=1
}

cleanup() {
  if [[ "$NGINX_STARTED" -eq 1 ]]; then
    nginx -c "$TMPDIR/nginx.conf" -p "$TMPDIR" -s stop >/dev/null 2>&1 || true
  fi
  if [[ "$APACHE_STARTED" -eq 1 ]]; then
    apache2ctl -f "$TMPDIR/apache.conf" -k stop >/dev/null 2>&1 || true
  fi
  if [[ -n "$WORKER" ]]; then
    kill -TERM "$WORKER" 2>/dev/null || true
    wait "$WORKER" 2>/dev/null || true
  fi
  if [[ "$DOVECOT_STARTED" -eq 1 ]]; then
    doveadm -c "$TMPDIR/dovecot.conf" stop >/dev/null 2>&1 || true
  fi
  # Stop and disable the packaged unit state created by postinst_configure
  # during this run, independently of the synthetic WORKER.
  if [[ "$UNIT_ENABLED_BY_CHECK" -eq 1 ]]; then
    if [[ -d /run/systemd/system ]] && command -v systemctl >/dev/null 2>&1; then
      systemctl stop dovecot-jmap-http.service >/dev/null 2>&1 || true
    fi
    if command -v deb-systemd-helper >/dev/null 2>&1; then
      DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin \
        deb-systemd-helper disable dovecot-jmap-http.service >/dev/null 2>&1 || true
    fi
  fi
  if [[ "$CONFFILE_SAVED" -eq 1 ]]; then
    cp "$TMPDIR/95-jmap.conf.orig" "$CONFFILE"
  fi
  rm -rf "$TMPDIR"
}
trap cleanup EXIT

build_package() {
  local version="$1"
  local build="$TMPDIR/build-$version"
  cmake -S . -B "$build" -DCMAKE_BUILD_TYPE=Release -DJMAP_VERSION="$version" >/dev/null
  cmake --build "$build" --parallel >/dev/null
  cpack --config "$build/CPackConfig.cmake" -G DEB -B "$TMPDIR/dist" >/dev/null
  local deb="$TMPDIR/dist/dovecot-jmap-plugin_${version}-1_${ARCH}.deb"
  [[ -f "$deb" ]] || die "missing package $deb"
  lintian --fail-on error "$deb" >/dev/null
  dpkg-deb --contents "$deb" > "$TMPDIR/contents-$version"
  local path
  for path in \
    'usr/lib/dovecot/modules/lib25_jmap_plugin.so' \
    'usr/lib/dovecot/modules/settings/lib25_jmap_settings.so' \
    'usr/lib/dovecot/dovecot-jmap-http' \
    'usr/lib/systemd/system/dovecot-jmap-http.service' \
    'etc/apache2/conf-available/dovecot-jmap-proxy.conf' \
    'etc/nginx/snippets/dovecot-jmap-proxy.conf' \
    'etc/dovecot/conf.d/95-jmap.conf' \
    'usr/share/dovecot-jmap-plugin/90-jmap-package-defaults.conf' \
    'usr/lib/tmpfiles.d/dovecot-jmap.conf'; do
    grep -q "$path" "$TMPDIR/contents-$version" || die "$version: package missing $path"
  done
  grep -q 'dovecot-core (>= 2.4.2)' < <(dpkg-deb -f "$deb" Depends)
  local depends suggests
  depends="$(dpkg-deb -f "$deb" Depends)"
  suggests="$(dpkg-deb -f "$deb" Suggests)"
  [[ "$depends" == "$EXPECTED_DEPENDS" ]] || die "$version: unexpected Depends '$depends'"
  [[ "$suggests" == "$EXPECTED_SUGGESTS" ]] || die "$version: unexpected Suggests '$suggests'"
  extract_file "$deb" ./etc/dovecot/conf.d/95-jmap.conf "$TMPDIR/conffile-$version"
  dpkg-deb --control "$deb" "$TMPDIR/control-$version"
  for path in \
    '/etc/dovecot/conf.d/95-jmap.conf' \
    '/etc/apache2/conf-available/dovecot-jmap-proxy.conf' \
    '/etc/nginx/snippets/dovecot-jmap-proxy.conf'; do
    grep -qx "$path" "$TMPDIR/control-$version/conffiles" || \
      die "$version: missing conffile $path"
  done
  if grep -qx "$DROPIN" "$TMPDIR/control-$version/conffiles"; then
    die "$version: package drop-in must not be a conffile"
  fi
  extract_file "$deb" "./usr/share/dovecot-jmap-plugin/90-jmap-package-defaults.conf" \
    "$TMPDIR/dropin-$version"
  assert_active_defaults "$TMPDIR/dropin-$version"
  assert_no_active_jmap_settings "$TMPDIR/conffile-$version"
  grep -q 'install_dropin' "$TMPDIR/control-$version/postinst" || \
    die "$version: postinst missing install_dropin"
  grep -q 'provision_state_dirs' "$TMPDIR/control-$version/postinst" || \
    die "$version: postinst missing provision_state_dirs"
  # shellcheck disable=SC2016 # literal prerm variable reference
  grep -q 'rm -f "$DROPIN"' "$TMPDIR/control-$version/prerm" || \
    die "$version: prerm missing drop-in removal"
  extract_file "$deb" "./usr/lib/tmpfiles.d/dovecot-jmap.conf" "$TMPDIR/tmpfiles-$version"
  grep -qx 'd /var/lib/dovecot/jmap-uploads 1777 root root -' "$TMPDIR/tmpfiles-$version" || \
    die "$version: tmpfiles missing jmap-uploads entry"
  grep -qx 'd /var/lib/dovecot/jmap-state 1777 root root -' "$TMPDIR/tmpfiles-$version" || \
    die "$version: tmpfiles missing jmap-state entry"
  local script
  for script in postinst prerm postrm; do
    [[ -f "$TMPDIR/control-$version/$script" ]] || die "$version: missing $script"
    [[ -x "$TMPDIR/control-$version/$script" ]] || die "$version: $script not executable"
  done
  printf '%s\n' "$deb"
}

CI_DEB="$(build_package 0.0.0)"
CALVER_DEB="$(build_package 2026.12.1)"

snapshot_web_server_state "$TMPDIR/webserver-before"
assert_no_enabled_proxy 'baseline'

# Unmodified clean install enables JMAP on loopback via the non-conffile
# drop-in, leaving 95-jmap.conf clean and no web-server config auto-enabled.
dpkg --install "$CI_DEB" >/dev/null
assert_web_server_unchanged "$TMPDIR/webserver-before" 'CI 0.0.0 install'
assert_no_enabled_proxy 'CI 0.0.0 install'
[[ "$(doveconf jmap_enabled)" == 'jmap_enabled = yes' ]] || \
  die 'unmodified fresh install did not enable JMAP'
assert_active_defaults "$DROPIN"
assert_no_active_jmap_settings "$CONFFILE"
assert_state_dirs
assert_unit_enabled
assert_unit_active

# Disposable-container upgrade check: local conffile edits must survive.
printf '# synthetic-conffile-upgrade-marker\n' >> "$CONFFILE"
dpkg --install "$CALVER_DEB" >/dev/null
assert_web_server_unchanged "$TMPDIR/webserver-before" 'CalVer 2026.12.1 upgrade'
assert_no_enabled_proxy 'CalVer 2026.12.1 upgrade'
grep -qx '# synthetic-conffile-upgrade-marker' "$CONFFILE"
sed -i '/^# synthetic-conffile-upgrade-marker$/d' "$CONFFILE"
cp "$CONFFILE" "$TMPDIR/95-jmap.conf.orig"
CONFFILE_SAVED=1

[[ -f "$UNIT" ]] || die "missing $UNIT"
systemd-analyze verify "$UNIT" >/dev/null
for directive in \
  'After=dovecot.service' \
  'Wants=dovecot.service' \
  'Type=simple' \
  'Restart=on-failure' \
  'ExecStart=/usr/lib/dovecot/dovecot-jmap-http -c /etc/dovecot/dovecot.conf'; do
  grep -qx "$directive" "$UNIT" || die "unit missing $directive"
done

[[ -f "$APACHE_SNIPPET" ]] || die "missing $APACHE_SNIPPET"
[[ -f "$NGINX_SNIPPET" ]] || die "missing $NGINX_SNIPPET"
grep -q 'ProxyPass "/.well-known/jmap" "http://127.0.0.1:8080/.well-known/jmap"' "$APACHE_SNIPPET" || \
  die 'Apache snippet missing well-known ProxyPass'
grep -q 'ProxyPass "/jmap/" "http://127.0.0.1:8080/jmap/"' "$APACHE_SNIPPET" || \
  die 'Apache snippet missing /jmap/ ProxyPass'
grep -q 'SetEnv no-gzip 1' "$APACHE_SNIPPET" || \
  die 'Apache SSE route does not disable compression buffering'
grep -q 'Proxy100Continue Off' "$APACHE_SNIPPET" || \
  die 'Apache snippet missing Proxy100Continue Off'
grep -q 'location = /.well-known/jmap' "$NGINX_SNIPPET" || \
  die 'nginx snippet missing well-known location'
grep -q 'location /jmap/eventsource/' "$NGINX_SNIPPET" || \
  die 'nginx snippet missing SSE location'
grep -q 'client_max_body_size 10m;' "$NGINX_SNIPPET" || \
  die 'nginx snippet missing 10m body size limit'
# shellcheck disable=SC2016 # nginx variables are literal snippet text
for directive in \
  'proxy_http_version 1.1;' \
  'proxy_set_header Host $host;' \
  'proxy_set_header X-Real-IP $remote_addr;' \
  'proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;' \
  'proxy_set_header X-Forwarded-Proto $scheme;' \
  'proxy_set_header Connection "";' \
  'proxy_buffering off;' \
  'proxy_cache off;' \
  'proxy_read_timeout 3600s;'; do
  grep -qF "$directive" "$NGINX_SNIPPET" || die "nginx snippet missing $directive"
done

[[ ! -e /etc/apache2/conf-enabled/dovecot-jmap-proxy.conf ]] || \
  die 'Apache proxy snippet was enabled globally'
! grep -Rqs 'dovecot-jmap-proxy.conf' /etc/apache2/conf-enabled /etc/apache2/sites-enabled || \
  die 'Apache proxy snippet referenced in active config'
! grep -Rqs 'dovecot-jmap-proxy.conf' /etc/nginx/conf.d /etc/nginx/sites-enabled || \
  die 'nginx proxy snippet referenced in active config'
! grep -Rqs 'a2enconf' /var/lib/dpkg/info/dovecot-jmap-plugin.* || \
  die 'maintainer scripts enable an Apache conf globally'
apache2ctl configtest >/dev/null
nginx -t >/dev/null

# Synthetic TLS vhost/server including the snippets plus plain-HTTP neighbours
# without them: syntax checks and fail-closed plaintext posture.
openssl req -x509 -newkey rsa:2048 -nodes -days 1 \
  -keyout "$TMPDIR/synthetic.key" -out "$TMPDIR/synthetic.crt" \
  -subj '/CN=synthetic.invalid' \
  -addext 'subjectAltName=DNS:synthetic.invalid,IP:127.0.0.1' >/dev/null 2>&1
a2enmod proxy proxy_http headers ssl deflate >/dev/null
cat > "$TMPDIR/apache.conf" <<EOF
ServerRoot /etc/apache2
ServerName synthetic.invalid
PidFile $TMPDIR/apache.pid
Listen 127.0.0.1:18443
Listen 127.0.0.1:18080
Include /etc/apache2/mods-enabled/*.load
Include /etc/apache2/mods-enabled/*.conf
User www-data
Group www-data
ErrorLog $TMPDIR/apache-error.log
<VirtualHost 127.0.0.1:18443>
    ServerName synthetic.invalid
    SSLEngine on
    SSLCertificateFile $TMPDIR/synthetic.crt
    SSLCertificateKeyFile $TMPDIR/synthetic.key
    Include $APACHE_SNIPPET
</VirtualHost>
<VirtualHost 127.0.0.1:18080>
    ServerName synthetic.invalid
    DocumentRoot /var/www/html
</VirtualHost>
EOF
apache2ctl -f "$TMPDIR/apache.conf" -t >/dev/null

cat > "$TMPDIR/nginx.conf" <<EOF
pid $TMPDIR/nginx.pid;
error_log $TMPDIR/nginx-error.log;
events {}
http {
    include /etc/nginx/mime.types;
    access_log off;
    client_body_temp_path $TMPDIR/client_body;
    proxy_temp_path $TMPDIR/proxy_temp;
    fastcgi_temp_path $TMPDIR/fastcgi_temp;
    uwsgi_temp_path $TMPDIR/uwsgi_temp;
    scgi_temp_path $TMPDIR/scgi_temp;
    server {
        listen 127.0.0.1:19443 ssl;
        server_name synthetic.invalid;
        ssl_certificate $TMPDIR/synthetic.crt;
        ssl_certificate_key $TMPDIR/synthetic.key;
        include $NGINX_SNIPPET;
    }
    server {
        listen 127.0.0.1:18081;
        server_name synthetic.invalid;
        location / { return 404; }
    }
}
EOF
nginx -t -c "$TMPDIR/nginx.conf" -p "$TMPDIR" >/dev/null
grep -q 'client_max_body_size 10m;' < \
  <(nginx -T -c "$TMPDIR/nginx.conf" -p "$TMPDIR" 2>/dev/null) || \
  die 'nginx runtime config does not include client_max_body_size 10m;'

# nginx location blocks must be rejected in http {} scope.
cat > "$TMPDIR/nginx-http-scope.conf" <<EOF
pid $TMPDIR/nginx-scope.pid;
error_log $TMPDIR/nginx-scope-error.log;
events {}
http {
    include $NGINX_SNIPPET;
}
EOF
if nginx -t -c "$TMPDIR/nginx-http-scope.conf" -p "$TMPDIR" >/dev/null 2>&1; then
  die 'nginx snippet was accepted in http {} scope'
fi

# The packaged drop-in enables the worker on 127.0.0.1:8080; stop it without
# changing enablement so the synthetic auth/worker fixture can bind that port.
if [[ "$systemd_running" -eq 1 ]]; then
  deb-systemd-invoke stop dovecot-jmap-http.service >/dev/null
fi

# Synthetic Dovecot auth socket and loopback worker using the ExecStart binary.
chmod 0755 "$TMPDIR"
mkdir -p "$TMPDIR/run" "$TMPDIR/mail/alice"/{new,cur,tmp}
chmod 0755 "$TMPDIR/run"
chown -R 1000:1000 "$TMPDIR/mail/alice"
cat > "$TMPDIR/passdb" <<'EOF'
alice:{PLAIN}alice-pass
EOF
cat > "$TMPDIR/userdb" <<EOF
alice:x:1000:1000::TMP_MAIL/alice
EOF
sed -i "s|TMP_MAIL|$TMPDIR/mail|g" "$TMPDIR/userdb"
cat > "$TMPDIR/dovecot.conf" <<EOF
dovecot_config_version = 2.4.0
dovecot_storage_version = 2.4.0
base_dir = $TMPDIR/run
state_dir = $TMPDIR/run
log_path = $TMPDIR/dovecot.log
info_log_path = $TMPDIR/dovecot-info.log
debug_log_path = $TMPDIR/dovecot-debug.log
protocols =
passdb passwd-file {
  passwd_file_path = $TMPDIR/passdb
}
userdb passwd-file {
  passwd_file_path = $TMPDIR/userdb
}
service auth {
  unix_listener auth-client {
    mode = 0666
  }
}
mail_driver = maildir
mail_path = $TMPDIR/mail/%{user}
namespace inbox {
  inbox = yes
}
jmap_enabled = yes
jmap_listen = 127.0.0.1
jmap_port = 8080
jmap_auth_socket = $TMPDIR/run/auth-client
EOF
dovecot -c "$TMPDIR/dovecot.conf"
DOVECOT_STARTED=1
mkdir -p "$TMPDIR/run/jmap-uploads"
chmod 0755 "$TMPDIR/run/jmap-uploads"
for _ in $(seq 1 30); do
  [[ -S "$TMPDIR/run/auth-client" ]] && break
  sleep 0.1
done
[[ -S "$TMPDIR/run/auth-client" ]] || die 'synthetic Dovecot auth socket did not appear'
[[ "$(doveconf -c "$TMPDIR/dovecot.conf" jmap_auth_socket)" == \
   "jmap_auth_socket = $TMPDIR/run/auth-client" ]] || die 'auth socket setting mismatch'

/usr/lib/dovecot/dovecot-jmap-http -c "$TMPDIR/dovecot.conf" > "$TMPDIR/worker.log" 2>&1 &
WORKER=$!
for _ in $(seq 1 30); do
  if curl -s -o /dev/null http://127.0.0.1:8080/jmap/; then
    break
  fi
  if ! kill -0 "$WORKER" 2>/dev/null; then
    die "unit ExecStart worker exited during startup: $(cat "$TMPDIR/worker.log")"
  fi
  sleep 0.1
done
curl -s -o /dev/null http://127.0.0.1:8080/jmap/ || \
  die "unit ExecStart worker did not bind loopback listener: $(cat "$TMPDIR/worker.log")"

apache2ctl -f "$TMPDIR/apache.conf" -k start >/dev/null
APACHE_STARTED=1
nginx -c "$TMPDIR/nginx.conf" -p "$TMPDIR"
NGINX_STARTED=1
for _ in $(seq 1 30); do
  if curl -s -o /dev/null --cacert "$TMPDIR/synthetic.crt" \
       https://127.0.0.1:18443/jmap/session && \
     curl -s -o /dev/null --cacert "$TMPDIR/synthetic.crt" \
       https://127.0.0.1:19443/jmap/session; then
    break
  fi
  sleep 0.1
done

printf 'machine 127.0.0.1\n  login alice\n  password alice-pass\n' > "$TMPDIR/netrc"
# Note: an end-to-end >1 MiB upload test is intentionally not asserted here.
# The worker's HTTP parser requires the full body in the initial i_stream read
# buffer (src/jmap-http.c, src/jmap-worker.c), so bodies above ~16 KiB time out
# before reaching the upload handler even directly against 127.0.0.1:8080.
# That worker parser limitation is outside this packaging change; instead we
# assert the nginx client_max_body_size directive above (10m, matching the
# worker's default jmap_max_request_size) and validate the runtime config.
probe() {
  timeout 15 curl --cacert "$TMPDIR/synthetic.crt" --basic \
    --netrc-file "$TMPDIR/netrc" -sS \
    -o "$TMPDIR/response" -w '%{http_code}' "$@"
}
for base in https://127.0.0.1:18443 https://127.0.0.1:19443; do
  [[ "$(probe "$base/.well-known/jmap")" == '302' ]] || \
    die "$base did not proxy /.well-known/jmap"
  [[ "$(probe "$base/jmap/session")" == '200' ]] || \
    die "$base did not proxy /jmap/session"
  grep -q '"username":"alice"' "$TMPDIR/response" || \
    die "$base did not authenticate through the Dovecot auth socket"
  account_id="$(grep -o 'acc_[a-f0-9]*' "$TMPDIR/response" | head -1)"
  [[ -n "$account_id" ]] || die "$base session missing account ID"
  sse="$(timeout 15 curl --cacert "$TMPDIR/synthetic.crt" -N --basic \
    --netrc-file "$TMPDIR/netrc" -sS \
    "$base/jmap/eventsource/$account_id" || true)"
  grep -q 'event: state' <<< "$sse" || die "$base SSE stream was not proxied"
done
for base in http://127.0.0.1:18080 http://127.0.0.1:18081; do
  for path in '/.well-known/jmap' '/jmap/session'; do
    # Require a successful local response with an expected non-JMAP status;
    # curl failure (000) or 502 must never count as "not exposed".
    code="$(timeout 15 curl --basic --netrc-file "$TMPDIR/netrc" -sS \
      -o "$TMPDIR/plain-response" -w '%{http_code}' "$base$path")" || \
      die "plain-HTTP listener $base$path failed to respond"
    [[ "$code" == '404' || "$code" == '403' ]] || \
      die "plain-HTTP listener $base$path returned unexpected status $code"
    ! grep -q '"username":"alice"' "$TMPDIR/plain-response" || \
      die "plain-HTTP listener $base$path returned a JMAP session"
  done
done

# Release the synthetic proxies/worker so the packaged unit can own 127.0.0.1:8080.
nginx -c "$TMPDIR/nginx.conf" -p "$TMPDIR" -s stop
NGINX_STARTED=0
apache2ctl -f "$TMPDIR/apache.conf" -k stop >/dev/null
APACHE_STARTED=0
kill -TERM "$WORKER"
wait "$WORKER"
WORKER=""
doveadm -c "$TMPDIR/dovecot.conf" stop >/dev/null 2>&1 || true
DOVECOT_STARTED=0

# en -> dis -> en regression: fresh-install-style configure must restore the
# wants symlink and start the worker after a prior disable.
printf 'jmap_enabled = yes\n' >> "$CONFFILE"
[[ "$(doveconf jmap_enabled)" == 'jmap_enabled = yes' ]] || \
  die 'synthetic jmap_enabled = yes was not picked up by doveconf'
postinst_configure
assert_unit_enabled
assert_unit_active
if [[ "$systemd_running" -eq 1 ]]; then
  pid_before="$(systemctl show -p MainPID --value dovecot-jmap-http.service)"
  postinst_configure 0.0.0-1
  pid_after="$(systemctl show -p MainPID --value dovecot-jmap-http.service)"
  [[ "$pid_before" != "$pid_after" && "$pid_after" != '0' ]] || \
    die 'enabled postinst configure did not restart a running worker'
  assert_unit_active
else
  printf 'SKIP systemd restart/MainPID check (systemd is not PID 1)\n'
fi

printf 'jmap_enabled = no\n' >> "$CONFFILE"
[[ "$(doveconf jmap_enabled)" == 'jmap_enabled = no' ]] || \
  die 'synthetic jmap_enabled = no was not picked up by doveconf'
postinst_configure
assert_unit_disabled
assert_unit_stopped

printf 'jmap_enabled = yes\n' >> "$CONFFILE"
[[ "$(doveconf jmap_enabled)" == 'jmap_enabled = yes' ]] || \
  die 'synthetic jmap_enabled = yes was not restored by doveconf'
# Policy disable -> yes via dpkg-reconfigure (versioned configure) must
# re-enable and start the unit.
postinst_configure 0.0.0-1
assert_unit_enabled
assert_unit_active

# Policy disable (jmap_enabled = no in the conffile) -> yes via dpkg-reconfigure
# must re-enable and start the unit (distinct from a manual systemctl disable).
if [[ "$systemd_running" -eq 1 ]]; then
  cp "$TMPDIR/95-jmap.conf.orig" "$CONFFILE"
  printf 'jmap_enabled = no\n' >> "$CONFFILE"
  postinst_configure 0.0.0-1
  assert_unit_disabled
  assert_unit_stopped
  sed -i '/^jmap_enabled = no$/d' "$CONFFILE"
  postinst_configure 0.0.0-1
  assert_unit_enabled
  assert_unit_active
else
  printf 'SKIP policy-no to yes dpkg-reconfigure check (systemd is not PID 1)\n'
fi

# Manual `systemctl disable --now` must be preserved on upgrade/reconfigure
# (admin-disable-preserving policy) and recovered by fresh-install-style enable.
if [[ "$systemd_running" -eq 1 ]]; then
  postinst_configure
  assert_unit_enabled
  assert_unit_active
  systemctl disable --now dovecot-jmap-http.service >/dev/null
  if systemctl is-enabled --quiet dovecot-jmap-http.service; then
    die 'systemctl disable --now did not disable the unit'
  fi
  postinst_configure 0.0.0-1
  if systemctl is-enabled --quiet dovecot-jmap-http.service; then
    die 'upgrade re-enabled unit after manual systemctl disable'
  fi
  assert_unit_stopped
  postinst_configure
  assert_unit_enabled
  assert_unit_active
else
  printf 'SKIP manual systemctl disable regression (systemd is not PID 1)\n'
fi

# prerm upgrade + postinst abort-upgrade rollback must restore pre-upgrade
# running state, and preserve a stopped state when inactive before upgrade.
if [[ "$systemd_running" -eq 1 ]]; then
  postinst_configure
  assert_unit_enabled
  assert_unit_active
  DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin "$PRERM" upgrade
  assert_unit_stopped
  DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin "$POSTINST" abort-upgrade
  assert_unit_enabled
  assert_unit_active
  systemctl stop dovecot-jmap-http.service >/dev/null
  DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin "$PRERM" upgrade
  DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin "$POSTINST" abort-upgrade
  assert_unit_stopped
else
  printf 'SKIP failed-upgrade rollback check (systemd is not PID 1)\n'
fi

# prerm remove must stop and disable a unit that is still enabled and active.
printf 'jmap_enabled = yes\n' >> "$CONFFILE"
postinst_configure
assert_unit_enabled
assert_unit_active
DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin "$PRERM" remove
assert_unit_disabled
assert_unit_stopped
cp "$TMPDIR/95-jmap.conf.orig" "$CONFFILE"

# Upgrade from wrong-owner 0700 state dirs must repair owner/mode.
chown 12345:12345 /var/lib/dovecot/jmap-uploads /var/lib/dovecot/jmap-state
chmod 0700 /var/lib/dovecot/jmap-uploads /var/lib/dovecot/jmap-state
postinst_configure 0.0.0-1
assert_state_dirs

# Non-purge removal must leave no active plugin settings so dovecot-core's
# restart triggers succeed; reinstall must restore the drop-in and unit.
cp "$CONFFILE" "$TMPDIR/95-jmap.conf.orig"
DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin "$PRERM" remove
[[ ! -e "$DROPIN" ]] || die 'prerm remove left the defaults drop-in'
assert_no_active_jmap_settings "$CONFFILE"
doveconf -n >/dev/null || die 'doveconf failed after prerm remove'
dpkg --install "$CI_DEB" >/dev/null
assert_active_defaults "$DROPIN"
assert_state_dirs
assert_unit_enabled
assert_unit_active

if [[ "$systemd_running" -eq 1 ]]; then
  printf 'PASS package checks (systemd PID 1: active-state checks verified): CI 0.0.0, CalVer 2026.12.1, conffile preservation, systemd unit, Apache/nginx snippets\n'
else
  printf 'PASS package checks (non-systemd: active-state checks SKIPPED): CI 0.0.0, CalVer 2026.12.1, conffile preservation, systemd unit, Apache/nginx snippets\n'
fi
