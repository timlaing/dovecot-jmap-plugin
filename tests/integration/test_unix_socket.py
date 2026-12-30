# The MIT License (MIT)
#
# Copyright (c) 2026 Tim Laing
"""Synthetic AF_UNIX listener tests for the JMAP HTTP worker."""

import base64
import errno
import grp
import json
import os
import pwd
import shutil
import signal
import socket
import stat
import subprocess
import time

import pytest

from conftest import BUILD_DIR, http_request, wait_for_socket

UNIX_CONF = """dovecot_config_version = 2.4.0
dovecot_storage_version = 2.4.0
base_dir = {env_run}
state_dir = {env_run}
log_path = {env_root}/dovecot-unix.log
info_log_path = {env_root}/dovecot-unix-info.log
protocols =
passdb passwd-file {{
  passwd_file_path = {env_root}/passdb
}}
userdb passwd-file {{
  passwd_file_path = {env_root}/userdb
}}
service auth {{
  unix_listener auth-client {{
    mode = 0666
  }}
}}
mail_driver = maildir
mail_path = {env_root}/mail/%{{user}}
namespace inbox {{
  inbox = yes
}}
!include /etc/dovecot/conf.d/95-jmap.conf
jmap_enabled = yes
jmap_auth_socket = {env_run}/auth-client
jmap_listen = 192.0.2.1
jmap_port = 18092
jmap_unix_socket = {sock}
jmap_unix_socket_group = {group}
jmap_max_request_size = 4096
jmap_max_concurrent_requests = 64
"""


def unix_http(sock_path, path, user="alice", password="alice-pass", body=None):
    headers = ["Host: localhost", "Connection: close"]
    if user is not None:
        token = base64.b64encode(f"{user}:{password}".encode()).decode()
        headers.append(f"Authorization: Basic {token}")
    data = b""
    if body is not None:
        data = body.encode() if isinstance(body, str) else body
        headers.append(f"Content-Length: {len(data)}")
        headers.append("Content-Type: application/json")
    method = "POST" if body is not None else "GET"
    request = (f"{method} {path} HTTP/1.1\r\n" + "\r\n".join(headers) + "\r\n\r\n").encode() + data
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
        sock.settimeout(10)
        sock.connect(sock_path)
        sock.sendall(request)
        chunks = []
        while True:
            chunk = sock.recv(65536)
            if not chunk:
                break
            chunks.append(chunk)
    raw = b"".join(chunks).decode()
    head, _, text = raw.partition("\r\n\r\n")
    lines = head.split("\r\n")
    status = int(lines[0].split()[1])
    resp_headers = {}
    for line in lines[1:]:
        name, sep, value = line.partition(":")
        if sep:
            resp_headers[name.strip().lower()] = value.strip()
    return status, resp_headers, text


def connect_as(uid, gid, sock_path):
    code = (
        "import socket, sys; "
        "s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); "
        "s.connect(sys.argv[1]); s.close()"
    )
    return subprocess.run(
        ["python3", "-c", code, sock_path],
        user=uid,
        group=gid,
        extra_groups=[],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )


def read_log(path):
    with open(path, encoding="utf-8", errors="replace") as log:
        return log.read()


class UnixWorker:
    def __init__(
        self, env, stale_socket=False, group="dovecot", sock_name="jmap.sock", run_as=None
    ):
        self.env = env
        self.sock = os.path.join(env.run, sock_name)
        self.conf = os.path.join(env.root, f"dovecot-unix-{sock_name}.conf")
        self.log = os.path.join(env.root, f"unix-worker-{sock_name}.log")
        self.log_fp = None
        self.proc = None
        self.run_as = run_as
        with open(self.conf, "w", encoding="utf-8") as out:
            out.write(
                UNIX_CONF.format(
                    env_root=env.root,
                    env_run=env.run,
                    sock=self.sock,
                    group=group,
                )
            )
        os.chmod(self.conf, 0o644)
        if stale_socket:
            self.make_stale()

    def make_stale(self):
        if os.path.exists(self.sock):
            os.unlink(self.sock)
        stale = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        stale.bind(self.sock)
        stale.close()

    def _close_log(self):
        if self.log_fp is not None:
            self.log_fp.close()
            self.log_fp = None

    def start(self, expect_failure=False):
        self.log_fp = open(self.log, "a", encoding="utf-8")
        os.chmod(self.log, 0o666)
        kwargs = {}
        if self.run_as is not None:
            kwargs.update(user=self.run_as[0], group=self.run_as[1], extra_groups=[])
        self.proc = subprocess.Popen(
            [os.path.join(BUILD_DIR, "dovecot-jmap-http"), "-c", self.conf],
            stdout=self.log_fp,
            stderr=subprocess.STDOUT,
            **kwargs,
        )
        if expect_failure:
            try:
                rc = self.proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.stop()
                raise AssertionError("worker unexpectedly stayed alive")
            self._close_log()
            self.proc = None
            return rc
        assert wait_for_socket(self.sock), (
            f"Unix-socket JMAP worker did not start: {read_log(self.log)[-2000:]}"
        )
        return self.proc

    def stop(self, sig=signal.SIGTERM):
        if self.proc is not None:
            if self.proc.poll() is None:
                self.proc.send_signal(sig)
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)
            self.proc = None
        self._close_log()


@pytest.fixture
def unix_worker(env):
    workers = []

    def make(**kwargs):
        worker = UnixWorker(env, **kwargs)
        workers.append(worker)
        return worker

    yield make
    for worker in workers:
        worker.stop()


def test_unix_socket_session_and_api(unix_worker):
    worker = unix_worker()
    worker.start()

    # jmap_listen is a non-loopback address and jmap_allow_plain_auth is not
    # set, so the TCP gate must be skipped for Unix-socket mode.
    status, _, text = unix_http(worker.sock, "/jmap/session")
    assert status == 200, read_log(worker.log)[-2000:]
    session = json.loads(text)
    assert any(a["name"] == "alice" for a in session["accounts"].values())
    assert session["apiUrl"].endswith("/jmap/")

    # RFC 8620 discovery must be forwarded by proxies alongside /jmap/.
    status, headers, text = unix_http(worker.sock, "/.well-known/jmap")
    assert status == 302
    assert headers["location"].endswith("/jmap/session")
    assert text == ""

    envelope = {
        "using": ["urn:ietf:params:jmap:core"],
        "methodCalls": [["Core/echo", {"message": "unix-echo"}, "c1"]],
    }
    status, _, text = unix_http(worker.sock, "/jmap/", body=json.dumps(envelope))
    assert status == 200
    assert json.loads(text)["methodResponses"][0][1]["message"] == "unix-echo"

    status, _, text = unix_http(worker.sock, "/jmap/session", user=None)
    assert status == 401
    assert "authenticationFail" in text

    assert f"listening on unix:{worker.sock}" in read_log(worker.log)


def test_unix_socket_permissions(unix_worker):
    worker = unix_worker()
    worker.start()
    st = os.stat(worker.sock)
    assert stat.S_ISSOCK(st.st_mode)
    assert stat.S_IMODE(st.st_mode) == 0o660
    dovecot = grp.getgrnam("dovecot")
    assert st.st_gid == dovecot.gr_gid

    nobody = pwd.getpwnam("nobody")
    outsider = connect_as(nobody.pw_uid, nobody.pw_gid, worker.sock)
    assert outsider.returncode != 0
    assert b"PermissionError" in outsider.stderr

    proxy_user = connect_as(nobody.pw_uid, dovecot.gr_gid, worker.sock)
    assert proxy_user.returncode == 0, proxy_user.stderr.decode()


def test_unix_socket_stale_cleanup(unix_worker):
    worker = unix_worker(stale_socket=True)
    worker.start()
    status, _, _ = unix_http(worker.sock, "/jmap/session")
    assert status == 200

    # Abrupt termination leaves the socket file behind; a restart must clean
    # it up before binding.
    worker.stop(signal.SIGKILL)
    assert os.path.exists(worker.sock)
    restarted = unix_worker()
    restarted.start()
    status, _, _ = unix_http(restarted.sock, "/jmap/session")
    assert status == 200


def test_unix_socket_unlink_on_shutdown(unix_worker):
    worker = unix_worker()
    worker.start()
    assert os.path.exists(worker.sock)
    worker.stop(signal.SIGTERM)
    assert not os.path.exists(worker.sock)


def test_unix_socket_rejects_regular_file(unix_worker):
    worker = unix_worker()
    with open(worker.sock, "w", encoding="utf-8") as out:
        out.write("synthetic-not-a-socket")
    ino = os.stat(worker.sock).st_ino

    assert worker.start(expect_failure=True) != 0
    assert "not a socket" in read_log(worker.log)
    assert os.path.isfile(worker.sock)
    assert os.stat(worker.sock).st_ino == ino

    os.unlink(worker.sock)
    worker.start()
    status, _, _ = unix_http(worker.sock, "/jmap/session")
    assert status == 200


def test_unix_socket_shutdown_inode_check(unix_worker):
    worker = unix_worker()
    worker.start()
    orig_ino = os.stat(worker.sock).st_ino

    # Replace the bound socket while the worker is running; shutdown must not
    # unlink a different socket at the same path.
    os.unlink(worker.sock)
    decoy = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    decoy.bind(worker.sock)
    decoy_ino = os.stat(worker.sock).st_ino
    assert decoy_ino != orig_ino
    try:
        worker.stop(signal.SIGTERM)
        assert os.stat(worker.sock).st_ino == decoy_ino
    finally:
        decoy.close()
        if os.path.exists(worker.sock):
            os.unlink(worker.sock)


def test_unix_socket_path_length_boundary(env):
    # Verify the kernel limit matches the settings validation (107 on Linux).
    path_107 = os.path.join(env.run, "a" * (107 - len(env.run) - 1))
    assert len(path_107) == 107
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        sock.bind(path_107)
    finally:
        sock.close()
        os.unlink(path_107)
    path_108 = path_107 + "b"
    assert len(path_108) == 108
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock108:
        with pytest.raises(OSError) as exc:
            sock108.bind(path_108)
        assert exc.value.errno == errno.ENAMETOOLONG or "too long" in str(exc.value)


def test_unix_socket_missing_group_fails_closed(unix_worker):
    worker = unix_worker(group="jmap-missing-group")
    assert worker.start(expect_failure=True) != 0
    assert "jmap_unix_socket_group" in read_log(worker.log)
    assert not os.path.exists(worker.sock)


def test_unix_socket_non_root_chown_eperm_and_configurable_group(unix_worker):
    nobody = pwd.getpwnam("nobody")
    nogroup = grp.getgrnam("nogroup")

    eperm_worker = unix_worker(run_as=(nobody.pw_uid, nogroup.gr_gid))
    assert eperm_worker.start(expect_failure=True) != 0
    log = read_log(eperm_worker.log)
    assert "chown" in log
    assert "CAP_CHOWN" in log
    assert not os.path.exists(eperm_worker.sock)

    # With a group the non-root worker belongs to, chown succeeds and 0660
    # permissions are enforced.
    ok_worker = unix_worker(
        group="nogroup",
        sock_name="jmap-nonroot.sock",
        run_as=(nobody.pw_uid, nogroup.gr_gid),
    )
    ok_worker.start()
    st = os.stat(ok_worker.sock)
    assert stat.S_ISSOCK(st.st_mode)
    assert stat.S_IMODE(st.st_mode) == 0o660
    assert st.st_gid == nogroup.gr_gid
    status, _, _ = unix_http(ok_worker.sock, "/jmap/session", user=None)
    assert status == 401
    ok_worker.stop(signal.SIGTERM)
    assert not os.path.exists(ok_worker.sock)


@pytest.mark.skipif(shutil.which("apache2") is None, reason="apache2 not installed")
def test_apache_unix_socket_proxy_paths(env, unix_worker):
    """Live check of documented Apache UDS ProxyPass target URIs."""
    worker = unix_worker()
    worker.start()

    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        apache_port = probe.getsockname()[1]
    run_dir = os.path.join(env.root, "apache-run")
    os.makedirs(run_dir, exist_ok=True)
    conf = os.path.join(env.root, "apache-uds.conf")
    access_log = os.path.join(env.root, "apache-access.log")
    with open(conf, "w", encoding="utf-8") as out:
        out.write(
            f"""ServerRoot "/etc/apache2"
ServerName localhost
PidFile "{env.root}/apache.pid"
DefaultRuntimeDir "{run_dir}"
ErrorLog "{env.root}/apache-error.log"
LogFormat "%h %l %u %t \\"%r\\" %>s %b" common
CustomLog "{access_log}" common
Listen 127.0.0.1:{apache_port}
User www-data
Group dovecot
LoadModule mpm_event_module /usr/lib/apache2/modules/mod_mpm_event.so
LoadModule authz_core_module /usr/lib/apache2/modules/mod_authz_core.so
LoadModule proxy_module /usr/lib/apache2/modules/mod_proxy.so
LoadModule proxy_http_module /usr/lib/apache2/modules/mod_proxy_http.so
<Directory />
    Require all granted
</Directory>
ProxyPass "/.well-known/jmap" "unix:{worker.sock}|http://127.0.0.1/.well-known/jmap"
ProxyPassReverse "/.well-known/jmap" "unix:{worker.sock}|http://127.0.0.1/.well-known/jmap"
ProxyPass "/jmap/" "unix:{worker.sock}|http://127.0.0.1/jmap/"
ProxyPassReverse "/jmap/" "unix:{worker.sock}|http://127.0.0.1/jmap/"
"""
        )
    subprocess.run(
        ["apache2", "-f", conf, "-k", "start"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
    )
    try:
        deadline = time.time() + 10
        while time.time() < deadline:
            try:
                with socket.create_connection(("127.0.0.1", apache_port), 0.2):
                    break
            except OSError:
                time.sleep(0.05)
        else:
            raise AssertionError("Apache UDS proxy did not start")

        status, headers, _ = http_request(apache_port, "/.well-known/jmap", "alice", "alice-pass")
        assert status == 302
        assert headers["Location"].endswith("/jmap/session")

        status, _, text = http_request(apache_port, "/jmap/session", "alice", "alice-pass")
        assert status == 200
        session = json.loads(text)
        assert any(a["name"] == "alice" for a in session["accounts"].values())

        envelope = {
            "using": ["urn:ietf:params:jmap:core"],
            "methodCalls": [["Core/echo", {"message": "apache-uds"}, "c1"]],
        }
        status, _, text = http_request(
            apache_port, "/jmap/", "alice", "alice-pass", json.dumps(envelope)
        )
        assert status == 200
        assert json.loads(text)["methodResponses"][0][1]["message"] == "apache-uds"

        deadline = time.time() + 10
        lines = ""
        while time.time() < deadline:
            with open(access_log, encoding="utf-8") as log:
                lines = log.read()
            if '"POST /jmap/ HTTP/1.1" 200' in lines:
                break
            time.sleep(0.05)
        assert '"GET /.well-known/jmap HTTP/1.1" 302' in lines
        assert '"GET /jmap/session HTTP/1.1" 200' in lines
        assert '"POST /jmap/ HTTP/1.1" 200' in lines
    finally:
        subprocess.run(
            ["apache2", "-f", conf, "-k", "stop"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
