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
UNIT=/usr/lib/systemd/system/dovecot-jmap-http.service
APACHE_SNIPPET=/etc/apache2/conf-available/dovecot-jmap-proxy.conf
NGINX_SNIPPET=/etc/nginx/snippets/dovecot-jmap-proxy.conf
DOVECOT_STARTED=0
WORKER=""
APACHE_STARTED=0
NGINX_STARTED=0
CONFFILE_SAVED=0

die() {
  printf 'FAIL %s\n' "$*" >&2
  exit 1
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
    'etc/dovecot/conf.d/95-jmap.conf'; do
    grep -q "$path" "$TMPDIR/contents-$version" || die "$version: package missing $path"
  done
  grep -q 'dovecot-core (>= 2.4.2)' < <(dpkg-deb -f "$deb" Depends)
  local depends suggests
  depends="$(dpkg-deb -f "$deb" Depends)"
  suggests="$(dpkg-deb -f "$deb" Suggests)"
  [[ "$depends" == "$EXPECTED_DEPENDS" ]] || die "$version: unexpected Depends '$depends'"
  [[ "$suggests" == "$EXPECTED_SUGGESTS" ]] || die "$version: unexpected Suggests '$suggests'"
  dpkg-deb --control "$deb" "$TMPDIR/control-$version"
  for path in \
    '/etc/dovecot/conf.d/95-jmap.conf' \
    '/etc/apache2/conf-available/dovecot-jmap-proxy.conf' \
    '/etc/nginx/snippets/dovecot-jmap-proxy.conf'; do
    grep -qx "$path" "$TMPDIR/control-$version/conffiles" || \
      die "$version: missing conffile $path"
  done
  local script
  for script in postinst prerm postrm; do
    [[ -f "$TMPDIR/control-$version/$script" ]] || die "$version: missing $script"
    [[ -x "$TMPDIR/control-$version/$script" ]] || die "$version: $script not executable"
  done
  printf '%s\n' "$deb"
}

CI_DEB="$(build_package 0.0.0)"
CALVER_DEB="$(build_package 2026.12.0)"

snapshot_web_server_state "$TMPDIR/webserver-before"
assert_no_enabled_proxy 'baseline'

# Disposable-container upgrade check: local conffile edits must survive.
dpkg --install "$CI_DEB" >/dev/null
assert_web_server_unchanged "$TMPDIR/webserver-before" 'CI 0.0.0 install'
assert_no_enabled_proxy 'CI 0.0.0 install'
printf '# synthetic-conffile-upgrade-marker\n' >> "$CONFFILE"
dpkg --install "$CALVER_DEB" >/dev/null
assert_web_server_unchanged "$TMPDIR/webserver-before" 'CalVer 2026.12.0 upgrade'
assert_no_enabled_proxy 'CalVer 2026.12.0 upgrade'
grep -qx '# synthetic-conffile-upgrade-marker' "$CONFFILE"
sed -i '/^# synthetic-conffile-upgrade-marker$/d' "$CONFFILE"
cp "$CONFFILE" "$TMPDIR/95-jmap.conf.orig"
CONFFILE_SAVED=1

# Default install (jmap_enabled = no) must fail closed: no unit enablement,
# no enabled Apache/nginx includes, and valid default web-server configs.
[[ "$(doveconf jmap_enabled)" == 'jmap_enabled = no' ]] || \
  die 'default install did not keep jmap_enabled = no'
if DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin \
   deb-systemd-helper is-enabled dovecot-jmap-http.service >/dev/null 2>&1; then
  die 'systemd unit enabled with jmap_enabled = no'
fi
[[ ! -e /etc/systemd/system/multi-user.target.wants/dovecot-jmap-http.service ]] || \
  die 'unit wants symlink present with jmap_enabled = no'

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
grep -q 'location = /.well-known/jmap' "$NGINX_SNIPPET" || \
  die 'nginx snippet missing well-known location'
grep -q 'location /jmap/eventsource/' "$NGINX_SNIPPET" || \
  die 'nginx snippet missing SSE location'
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

# Synthetic Dovecot auth socket and loopback worker using the ExecStart binary.
chmod 0755 "$TMPDIR"
mkdir -p "$TMPDIR/run" "$TMPDIR/mail/alice"/{new,cur,tmp}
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
chmod 0777 "$TMPDIR/run" "$TMPDIR/run/jmap-uploads"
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
  code="$(probe "$base/.well-known/jmap" || true)"
  [[ "$code" != '302' && "$code" != '200' ]] || \
    die "plain-HTTP listener $base proxied JMAP"
done

# Explicitly enabling JMAP must enable the unit; disabling must undo it.
printf 'jmap_enabled = yes\n' >> "$CONFFILE"
[[ "$(doveconf jmap_enabled)" == 'jmap_enabled = yes' ]] || \
  die 'synthetic jmap_enabled = yes was not picked up by doveconf'
DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin \
  /var/lib/dpkg/info/dovecot-jmap-plugin.postinst configure
DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin \
  deb-systemd-helper is-enabled dovecot-jmap-http.service >/dev/null || \
  die 'postinst did not enable the unit when jmap_enabled = yes'
[[ -L /etc/systemd/system/multi-user.target.wants/dovecot-jmap-http.service ]] || \
  die 'unit wants symlink missing after enabling JMAP'

cp "$TMPDIR/95-jmap.conf.orig" "$CONFFILE"
DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin \
  /var/lib/dpkg/info/dovecot-jmap-plugin.postinst configure
if DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin \
   deb-systemd-helper is-enabled dovecot-jmap-http.service >/dev/null 2>&1; then
  die 'unit remained enabled after jmap_enabled was reset'
fi
DPKG_MAINTSCRIPT_PACKAGE=dovecot-jmap-plugin \
  /var/lib/dpkg/info/dovecot-jmap-plugin.prerm remove

printf 'PASS package checks: CI 0.0.0, CalVer 2026.12.0, conffile preservation, systemd unit, Apache/nginx snippets\n'
