# The MIT License (MIT)
#
# Copyright (c) 2026 Tim Laing
"""Synthetic checks of packaged state-dir provisioning on stock Dovecot permissions."""

import hashlib
import json
import os
import shutil
import stat
import subprocess
import tempfile
from contextlib import contextmanager

from conftest import (
    BUILD_DIR,
    DOVECOT_CONF,
    MESSAGE,
    PASSDB,
    USERDB,
    http_request,
    stop_proc,
    wait_for_socket,
    wait_port,
)

CORE = "urn:ietf:params:jmap:core"
MAIL = "urn:ietf:params:jmap:mail"
SUBMISSION = "urn:ietf:params:jmap:submission"
ALL_CAPS = [CORE, MAIL, SUBMISSION]
PORT = 18099
PORT_DOS = 18100
PORT_SUB = 18101


_ACCOUNT_IDS = {}


def _account_id(port):
    if port not in _ACCOUNT_IDS:
        status, _, text = http_request(port, "/jmap/session", "alice", "alice-pass")
        assert status == 200, text
        _ACCOUNT_IDS[port] = json.loads(text)["primaryAccounts"][MAIL]
    return _ACCOUNT_IDS[port]


def _with_account(port, calls):
    account_id = _account_id(port)
    return [
        [
            name,
            args
            if name == "Core/echo" or "accountId" in args
            else {"accountId": account_id, **args},
            call_id,
        ]
        for name, args, call_id in calls
    ]


def _post(port, calls):
    status, _, text = http_request(
        port,
        "/jmap/",
        "alice",
        "alice-pass",
        json.dumps({"using": [CORE, MAIL], "methodCalls": _with_account(port, calls)}),
    )
    return status, json.loads(text)


@contextmanager
def _stock_state_worker(env, port, extra_conf=()):
    """Run a worker with a root:root 0755 stock-like state_dir and 1777 parents."""
    root = tempfile.mkdtemp(prefix="jmap-stock-state-")
    procs = []
    try:
        os.chmod(root, 0o755)
        run = os.path.join(root, "run")
        stock_state = os.path.join(root, "stock-state")
        os.makedirs(run)
        os.makedirs(stock_state)
        os.chmod(stock_state, 0o755)
        for sub in ("new", "cur", "tmp"):
            os.makedirs(os.path.join(root, "mail", "alice", sub))
        for box in (".Sent", ".Drafts", ".Archive"):
            for sub in ("new", "cur", "tmp"):
                os.makedirs(os.path.join(root, "mail", "alice", box, sub))
        with open(
            os.path.join(root, "mail", "alice", "new", "synthetic-1"), "w", encoding="utf-8"
        ) as out:
            out.write(MESSAGE)
        subprocess.run(["chown", "-R", "1000:1000", os.path.join(root, "mail")], check=True)
        for sub in ("jmap-uploads", "jmap-state"):
            path = os.path.join(stock_state, sub)
            os.makedirs(path)
            os.chmod(path, 0o1777)

        with open(os.path.join(root, "passdb"), "w", encoding="utf-8") as out:
            out.write(PASSDB)
        with open(os.path.join(root, "userdb"), "w", encoding="utf-8") as out:
            out.write(USERDB.replace("{mail_root}", env.mail_root))
        conf = os.path.join(root, "dovecot.conf")
        with open(conf, "w", encoding="utf-8") as out:
            out.write(
                DOVECOT_CONF.format(root=root, enabled="yes", port=port, cors="", public_url="", max_request_size=16384)
            )
            out.write(f"state_dir = {stock_state}\n")
            for line in extra_conf:
                out.write(line + "\n")

        dovecot = subprocess.Popen(
            ["dovecot", "-c", conf], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
        )
        procs.append(dovecot)
        assert wait_for_socket(os.path.join(run, "auth-client"))
        worker = subprocess.Popen(
            [os.path.join(BUILD_DIR, "dovecot-jmap-http"), "-c", conf],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        procs.append(worker)
        assert wait_port(port)
        yield root, stock_state
    finally:
        for proc in reversed(procs):
            stop_proc(proc)
        shutil.rmtree(root, ignore_errors=True)


def _account_hash(stock_state, port):
    status, _, text = http_request(port, "/jmap/session", "alice", "alice-pass")
    assert status == 200
    account_id = json.loads(text)["primaryAccounts"][MAIL]
    digest = hashlib.sha256(account_id.encode()).hexdigest()[:16]
    return digest, account_id


def test_stock_state_dir_permissions_allow_upload_and_changes(env):
    """Provisioned 1777 parents work with root:root 0755 global state_dir.

    Mimics stock /var/lib/dovecot permissions after packaging provisions the
    JMAP state/upload parent directories, then exercises an authenticated
    upload and Mailbox/changes + Email/changes journal persistence.
    """
    with _stock_state_worker(env, PORT) as (_, stock_state):
        digest, account_id = _account_hash(stock_state, PORT)
        status, _, upload_text = http_request(
            PORT,
            f"/jmap/upload/{account_id}/",
            "alice",
            "alice-pass",
            b"stock-state-upload-payload",
            content_type="text/plain",
        )
        assert status == 201, upload_text
        blob_id = json.loads(upload_text)["blobId"]
        status, _, data = http_request(
            PORT, f"/jmap/download/{account_id}/{blob_id}/note.txt", "alice", "alice-pass"
        )
        assert status == 200
        assert data == "stock-state-upload-payload"

        status, body = _post(
            PORT,
            [
                ["Mailbox/query", {}, "m1"],
                ["Email/query", {}, "e1"],
            ],
        )
        assert status == 200
        mb_state = body["methodResponses"][0][1]["state"]
        em_state = body["methodResponses"][1][1]["state"]
        status, body = _post(
            PORT,
            [
                ["Mailbox/changes", {"sinceState": mb_state}, "m2"],
                ["Email/changes", {"sinceState": em_state}, "e2"],
            ],
        )
        assert status == 200
        assert body["methodResponses"][0][1]["hasMoreChanges"] is False
        assert body["methodResponses"][1][1]["hasMoreChanges"] is False

        # Privilege-dropped children created private 0700 per-account dirs and
        # journals only inside the provisioned parent dirs.
        upload_dir = os.path.join(stock_state, "jmap-uploads", digest)
        state_dir = os.path.join(stock_state, "jmap-state", digest)
        assert stat.S_IMODE(os.stat(upload_dir).st_mode) == 0o700
        assert os.stat(upload_dir).st_uid == 1000
        assert stat.S_IMODE(os.stat(state_dir).st_mode) == 0o700
        assert os.stat(state_dir).st_uid == 1000
        assert os.path.isfile(os.path.join(upload_dir, blob_id))
        assert os.listdir(state_dir), "state journals were not persisted"


def test_precreated_wrong_owner_subdir_fails_closed(env):
    """An attacker-owned predictable subdir in the sticky parent is rejected."""
    with _stock_state_worker(env, PORT_DOS) as (_, stock_state):
        digest, account_id = _account_hash(stock_state, PORT_DOS)
        upload_dir = os.path.join(stock_state, "jmap-uploads", digest)
        state_dir = os.path.join(stock_state, "jmap-state", digest)
        for path in (upload_dir, state_dir):
            os.makedirs(path)
            os.chmod(path, 0o700)
            subprocess.run(["chown", "1001:1001", path], check=True)

        status, _, text = http_request(
            PORT_DOS,
            f"/jmap/upload/{account_id}/",
            "alice",
            "alice-pass",
            b"blocked-payload",
            content_type="text/plain",
        )
        assert status == 500, text
        assert "Unable to prepare upload storage" in text
        assert os.listdir(upload_dir) == []

        status, _ = _post(PORT_DOS, [["Mailbox/query", {}, "m1"]])
        assert status == 200
        assert os.listdir(state_dir) == [], "journal written into attacker-owned dir"


def test_submission_rejects_precreated_dir_and_symlink(env):
    """Submission journal fails closed on attacker-owned dir or submissions symlink."""
    sink = subprocess.Popen(
        [os.path.join(BUILD_DIR, "smtp-sink"), "2526", os.path.join(env.root, "sub-capture")],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    try:
        assert wait_port(2526)
        with _stock_state_worker(
            env, PORT_SUB, extra_conf=("jmap_submission_sink = 127.0.0.1:2526",)
        ) as (_, stock_state):
            digest, account_id = _account_hash(stock_state, PORT_SUB)
            state_dir = os.path.join(stock_state, "jmap-state", digest)

            def submit():
                status, _, text = http_request(
                    PORT_SUB,
                    "/jmap/",
                    "alice",
                    "alice-pass",
                    json.dumps(
                        {
                            "using": ALL_CAPS,
                            "methodCalls": _with_account(
                                PORT_SUB,
                                [
                                    ["Identity/get", {}, "i1"],
                                    ["Email/get", {}, "e1"],
                                ],
                            ),
                        }
                    ),
                )
                assert status == 200, text
                parsed = json.loads(text)["methodResponses"]
                identity_id = parsed[0][1]["list"][0]["id"]
                email_id = parsed[1][1]["list"][0]["id"]
                status, _, text = http_request(
                    PORT_SUB,
                    "/jmap/",
                    "alice",
                    "alice-pass",
                    json.dumps(
                        {
                            "using": ALL_CAPS,
                            "methodCalls": _with_account(
                                PORT_SUB,
                                [
                                    [
                                        "EmailSubmission/set",
                                        {
                                            "create": {
                                                "s1": {
                                                    "emailId": email_id,
                                                    "identityId": identity_id,
                                                    "envelope": {
                                                        "mailFrom": "alice@example.invalid",
                                                        "rcptTo": ["bob@example.invalid"],
                                                    },
                                                }
                                            }
                                        },
                                        "c1",
                                    ]
                                ],
                            ),
                        }
                    ),
                )
                return status, text

            # 1. Attacker-owned predictable per-account state dir.
            os.makedirs(state_dir)
            os.chmod(state_dir, 0o700)
            subprocess.run(["chown", "1001:1001", state_dir], check=True)
            status, text = submit()
            assert status == 200, text
            assert os.listdir(state_dir) == [], "submission journal written into attacker-owned dir"

            # 2. Valid alice-owned dir containing a submissions symlink.
            shutil.rmtree(state_dir)
            os.makedirs(state_dir)
            os.chmod(state_dir, 0o700)
            subprocess.run(["chown", "1000:1000", state_dir], check=True)
            attacker_target = os.path.join(env.root, "sub-attacker-target")
            with open(attacker_target, "w", encoding="utf-8") as out:
                out.write("# sentinel\n")
            os.chmod(attacker_target, 0o600)
            subprocess.run(["chown", "1001:1001", attacker_target], check=True)
            os.symlink(attacker_target, os.path.join(state_dir, "submissions"))
            status, text = submit()
            assert status == 200, text
            with open(attacker_target, encoding="utf-8") as inp:
                assert inp.read() == "# sentinel\n", "submission appended through symlink"
    finally:
        stop_proc(sink)
