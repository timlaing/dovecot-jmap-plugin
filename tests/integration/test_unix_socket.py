# The MIT License (MIT)
#
# Copyright (c) 2026 Tim Laing
"""Synthetic AF_UNIX listener tests for the JMAP HTTP worker."""

import base64
import grp
import json
import os
import signal
import socket
import stat
import subprocess

import pytest

from conftest import BUILD_DIR, wait_for_socket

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
    status = int(head.split("\r\n")[0].split()[1])
    return status, text


class UnixWorker:
    def __init__(self, env, stale_socket=False):
        self.env = env
        self.sock = os.path.join(env.run, "jmap.sock")
        self.conf = os.path.join(env.root, "dovecot-unix.conf")
        self.log = os.path.join(env.root, "unix-worker.log")
        self.proc = None
        with open(self.conf, "w", encoding="utf-8") as out:
            out.write(
                UNIX_CONF.format(
                    env_root=env.root,
                    env_run=env.run,
                    sock=self.sock,
                )
            )
        if stale_socket:
            self.make_stale()

    def make_stale(self):
        if os.path.exists(self.sock):
            os.unlink(self.sock)
        stale = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        stale.bind(self.sock)
        stale.close()

    def start(self):
        self.proc = subprocess.Popen(
            [os.path.join(BUILD_DIR, "dovecot-jmap-http"), "-c", self.conf],
            stdout=open(self.log, "a", encoding="utf-8"),
            stderr=subprocess.STDOUT,
        )
        assert wait_for_socket(self.sock), "Unix-socket JMAP worker did not start"
        return self.proc

    def stop(self, sig=signal.SIGTERM):
        if self.proc is None:
            return
        if self.proc.poll() is None:
            self.proc.send_signal(sig)
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait(timeout=5)
        self.proc = None


@pytest.fixture
def unix_worker(env):
    workers = []

    def make(stale_socket=False):
        worker = UnixWorker(env, stale_socket=stale_socket)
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
    status, text = unix_http(worker.sock, "/jmap/session")
    assert status == 200, open(worker.log, encoding="utf-8", errors="replace").read()[-2000:]
    session = json.loads(text)
    assert any(a["name"] == "alice" for a in session["accounts"].values())
    assert session["apiUrl"].endswith("/jmap/")

    envelope = {
        "using": ["urn:ietf:params:jmap:core"],
        "methodCalls": [["Core/echo", {"message": "unix-echo"}, "c1"]],
    }
    status, text = unix_http(worker.sock, "/jmap/", body=json.dumps(envelope))
    assert status == 200
    assert json.loads(text)["methodResponses"][0][1]["message"] == "unix-echo"

    status, text = unix_http(worker.sock, "/jmap/session", user=None)
    assert status == 401
    assert "authenticationFail" in text

    with open(worker.log, encoding="utf-8", errors="replace") as log:
        assert f"listening on unix:{worker.sock}" in log.read()


def test_unix_socket_permissions(unix_worker):
    worker = unix_worker()
    worker.start()
    st = os.stat(worker.sock)
    assert stat.S_ISSOCK(st.st_mode)
    assert stat.S_IMODE(st.st_mode) == 0o660
    dovecot = grp.getgrnam("dovecot")
    assert st.st_gid == dovecot.gr_gid


def test_unix_socket_stale_cleanup(unix_worker):
    worker = unix_worker(stale_socket=True)
    worker.start()
    status, _ = unix_http(worker.sock, "/jmap/session")
    assert status == 200

    # Abrupt termination leaves the socket file behind; a restart must clean
    # it up before binding.
    worker.stop(signal.SIGKILL)
    assert os.path.exists(worker.sock)
    restarted = unix_worker()
    restarted.start()
    status, _ = unix_http(restarted.sock, "/jmap/session")
    assert status == 200


def test_unix_socket_unlink_on_shutdown(unix_worker):
    worker = unix_worker()
    worker.start()
    assert os.path.exists(worker.sock)
    worker.stop(signal.SIGTERM)
    assert not os.path.exists(worker.sock)
