# The MIT License (MIT)
#
# Copyright (c) 2026 Tim Laing
"""Synthetic Docker-only fixtures for JMAP integration tests."""

import base64
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BUILD_DIR = os.environ.get("JMAP_BUILD_DIR", os.path.join(ROOT, "build"))

PASSDB = "alice:{PLAIN}alice-pass\nbob:{PLAIN}bob-pass\n"
USERDB = "alice:x:1000:1000::{mail_root}/alice\nbob:x:1001:1001::{mail_root}/bob\n"
MESSAGE = (
    "From: synthetic@example.invalid\r\n"
    "To: alice@example.invalid\r\n"
    "Subject: Synthetic fixture message\r\n"
    "Message-ID: <synthetic-1@example.invalid>\r\n"
    "Date: Mon, 28 Dec 2026 12:00:00 +0000\r\n"
    "\r\n"
    "Synthetic body for container-only tests.\r\n"
)
DOVECOT_CONF = """dovecot_config_version = 2.4.0
dovecot_storage_version = 2.4.0
base_dir = {root}/run
state_dir = {root}/run
log_path = {root}/dovecot.log
info_log_path = {root}/dovecot-info.log
protocols =
passdb passwd-file {{
  passwd_file_path = {root}/passdb
}}
userdb passwd-file {{
  passwd_file_path = {root}/userdb
}}
service auth {{
  unix_listener auth-client {{
    mode = 0666
  }}
}}
mail_driver = maildir
mail_path = {root}/mail/%{{user}}
namespace inbox {{
  inbox = yes
  mailbox Drafts {{
    special_use = \\Drafts
  }}
  mailbox Archive {{
    special_use = \\Archive
  }}
}}
!include /etc/dovecot/conf.d/95-jmap.conf
jmap_enabled = {enabled}
jmap_auth_socket = {root}/run/auth-client
jmap_listen = 127.0.0.1
jmap_port = {port}
jmap_max_request_size = {max_request_size}
jmap_max_concurrent_requests = 64
jmap_submission_sink = 127.0.0.1:2525
{cors}
{public_url}
"""


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


_OPENER = urllib.request.build_opener(_NoRedirect)


def http_request(
    port,
    path,
    user=None,
    password=None,
    body=None,
    content_type="application/json",
    method=None,
    headers=None,
):
    url = f"http://127.0.0.1:{port}{path}"
    data = None
    headers = dict(headers or {})
    if body is not None:
        data = body.encode() if isinstance(body, str) else body
        headers.setdefault("Content-Type", content_type)
    if user is not None:
        token = base64.b64encode(f"{user}:{password}".encode()).decode()
        headers["Authorization"] = f"Basic {token}"
    req = urllib.request.Request(
        url, data=data, headers=headers, method=method or ("POST" if data is not None else "GET")
    )
    try:
        with _OPENER.open(req, timeout=10) as resp:
            return resp.status, dict(resp.headers), resp.read().decode()
    except urllib.error.HTTPError as exc:
        return exc.code, dict(exc.headers), exc.read().decode()


def _send_raw(port, data, pause=0.0):
    """Send raw bytes on a synthetic worker port and collect the response."""
    if isinstance(data, str):
        data = data.encode()
    with socket.create_connection(("127.0.0.1", port), timeout=15) as sock:
        try:
            sock.sendall(data)
        except OSError:
            pass
        if pause > 0:
            time.sleep(pause)
        chunks = []
        while True:
            try:
                chunk = sock.recv(65536)
            except OSError:
                break
            if not chunk:
                break
            chunks.append(chunk)
        return b"".join(chunks)


def wait_port(port, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return True
        except OSError:
            time.sleep(0.05)
    return False


def stop_proc(proc):
    if proc is None or proc.poll() is not None:
        return
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait(timeout=5)


class JmapEnv:
    def __init__(self):
        self.root = tempfile.mkdtemp(prefix="jmap-integration-")
        os.chmod(self.root, 0o755)
        self.run = os.path.join(self.root, "run")
        self.mail_root = os.path.join(self.root, "mail")
        os.makedirs(self.run)
        os.makedirs(os.path.join(self.mail_root, "alice", "new"))
        os.makedirs(os.path.join(self.mail_root, "alice", "cur"))
        os.makedirs(os.path.join(self.mail_root, "alice", "tmp"))
        for box in (".Sent", ".Drafts", ".Archive", ".Archive.Sub"):
            for sub in ("new", "cur", "tmp"):
                os.makedirs(os.path.join(self.mail_root, "alice", box, sub))
        for user in ("bob",):
            for sub in ("new", "cur", "tmp"):
                os.makedirs(os.path.join(self.mail_root, user, sub))
        with open(
            os.path.join(self.mail_root, "alice", "new", "synthetic-1"), "w", encoding="utf-8"
        ) as out:
            out.write(MESSAGE)
        subprocess.run(
            ["chown", "-R", "1000:1000", os.path.join(self.mail_root, "alice")], check=True
        )
        subprocess.run(
            ["chown", "-R", "1001:1001", os.path.join(self.mail_root, "bob")], check=True
        )
        with open(os.path.join(self.root, "passdb"), "w") as out:
            out.write(PASSDB)
        with open(os.path.join(self.root, "userdb"), "w") as out:
            out.write(USERDB.replace("{mail_root}", self.mail_root))
        self.capture = os.path.join(self.root, "captured.eml")
        self.sink = None
        self.dovecot = None
        self.worker = None
        self.disabled_worker = None
        self.cors_disabled_worker = None
        self.public_url_worker = None
        self.large_upload_worker = None
        self.conf = os.path.join(self.root, "dovecot.conf")
        self.disabled_conf = os.path.join(self.root, "dovecot-disabled.conf")
        self.cors_disabled_conf = os.path.join(self.root, "dovecot-cors-disabled.conf")
        cors = (
            "jmap_cors_origins = https://client.example.invalid, "
            "https://app.example.invalid:8443, https://[::1]:8443"
        )
        self.public_url_conf = os.path.join(self.root, "dovecot-public-url.conf")
        self.large_upload_conf = os.path.join(self.root, "dovecot-large-upload.conf")
        with open(self.conf, "w") as out:
            out.write(
                DOVECOT_CONF.format(
                    root=self.root,
                    enabled="yes",
                    port=18090,
                    cors=cors,
                    public_url="",
                    max_request_size=16384,
                )
            )
        with open(self.disabled_conf, "w") as out:
            out.write(
                DOVECOT_CONF.format(
                    root=self.root,
                    enabled="no",
                    port=18091,
                    cors=cors,
                    public_url="",
                    max_request_size=16384,
                )
            )
        with open(self.cors_disabled_conf, "w") as out:
            out.write(
                DOVECOT_CONF.format(
                    root=self.root,
                    enabled="no",
                    port=18092,
                    cors="",
                    public_url="",
                    max_request_size=16384,
                )
            )
        with open(self.public_url_conf, "w") as out:
            out.write(
                DOVECOT_CONF.format(
                    root=self.root,
                    enabled="yes",
                    port=18093,
                    cors="",
                    max_request_size=16384,
                    public_url="jmap_public_url = http://127.0.0.1:18093",
                )
            )
        with open(self.large_upload_conf, "w") as out:
            out.write(
                DOVECOT_CONF.format(
                    root=self.root,
                    enabled="yes",
                    port=18094,
                    cors="",
                    max_request_size=131072,
                    public_url="",
                )
            )
        self._start()

    def _start(self):
        self.sink = subprocess.Popen(
            [os.path.join(BUILD_DIR, "smtp-sink"), "2525", self.capture],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        assert wait_port(2525), "mock SMTP sink did not start"
        self.dovecot = subprocess.Popen(
            ["dovecot", "-c", self.conf], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
        )
        assert wait_for_socket(os.path.join(self.run, "auth-client"))
        gcov_prefix = os.environ.get("JMAP_GCOV_PREFIX")
        if gcov_prefix:
            # Dovecot sanitizes the worker's environment; pass the per-run
            # gcov counter prefix through the synthetic state directory.
            with open(os.path.join(self.run, "jmap-gcov-prefix"), "w") as out:
                out.write(gcov_prefix + "\n")
        os.makedirs(os.path.join(self.run, "jmap-uploads"), exist_ok=True)
        os.chmod(self.run, 0o777)
        os.chmod(os.path.join(self.run, "jmap-uploads"), 0o777)
        self.worker = subprocess.Popen(
            [os.path.join(BUILD_DIR, "dovecot-jmap-http"), "-c", self.conf],
            stdout=open(os.path.join(self.root, "worker.log"), "w"),
            stderr=subprocess.STDOUT,
        )
        assert wait_port(18090), "JMAP worker did not start"
        self.disabled_worker = subprocess.Popen(
            [os.path.join(BUILD_DIR, "dovecot-jmap-http"), "-c", self.disabled_conf],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        assert wait_port(18091), "disabled JMAP worker did not start"
        self.cors_disabled_worker = subprocess.Popen(
            [os.path.join(BUILD_DIR, "dovecot-jmap-http"), "-c", self.cors_disabled_conf],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        assert wait_port(18092), "CORS-disabled JMAP worker did not start"
        self.public_url_worker = subprocess.Popen(
            [os.path.join(BUILD_DIR, "dovecot-jmap-http"), "-c", self.public_url_conf],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        assert wait_port(18093), "public-url JMAP worker did not start"
        self.large_upload_worker = subprocess.Popen(
            [os.path.join(BUILD_DIR, "dovecot-jmap-http"), "-c", self.large_upload_conf],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        assert wait_port(18094), "large-upload JMAP worker did not start"
        self.account_ids = {}
        for user, password in (("alice", "alice-pass"), ("bob", "bob-pass")):
            status, _, text = http_request(18090, "/jmap/session", user, password)
            assert status == 200, f"session failed for {user}: {status}"
            self.account_ids[user] = json.loads(text)["primaryAccounts"][
                "urn:ietf:params:jmap:mail"
            ]

    def close(self):
        if (
            self.worker is not None
            and self.worker.poll() is not None
            and self.worker.returncode != 0
        ):
            log_path = os.path.join(self.root, "worker.log")
            if os.path.exists(log_path):
                print(f"JMAP worker exited with {self.worker.returncode}", file=sys.stderr)
                with open(log_path, encoding="utf-8", errors="replace") as log:
                    print(log.read()[-4000:], file=sys.stderr)
        for proc in (
            self.large_upload_worker,
            self.public_url_worker,
            self.cors_disabled_worker,
            self.disabled_worker,
            self.worker,
            self.sink,
        ):
            stop_proc(proc)
        if self.dovecot is not None and self.dovecot.poll() is None:
            subprocess.run(
                ["doveadm", "-c", self.conf, "stop"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                check=False,
            )
            stop_proc(self.dovecot)
        shutil.rmtree(self.root, ignore_errors=True)

    def post(self, caps, calls, user="alice", password="alice-pass", port=18090, created_ids=None):
        # RFC 8620 requires an explicit accountId on every non-echo method.
        account_id = self.account_ids.get(user)
        if account_id is not None:
            calls = [
                [
                    name,
                    args
                    if name == "Core/echo" or "accountId" in args
                    else {"accountId": account_id, **args},
                    call_id,
                ]
                for name, args, call_id in calls
            ]
        envelope = {"using": caps, "methodCalls": calls}
        if created_ids is not None:
            envelope["createdIds"] = created_ids
        status, _, text = http_request(port, "/jmap/", user, password, json.dumps(envelope))
        return status, json.loads(text)


def wait_for_socket(path, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if os.path.exists(path):
            try:
                with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
                    sock.settimeout(0.2)
                    sock.connect(path)
                return True
            except OSError:
                pass
        time.sleep(0.05)
    return False


@pytest.fixture(scope="session")
def env():
    instance = JmapEnv()
    try:
        yield instance
    finally:
        instance.close()
