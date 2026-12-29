# The MIT License (MIT)
#
# Copyright (c) 2026 Tim Laing
"""Additional synthetic integration tests exercising JMAP core error paths.

Runs last (test_z_ prefix) against the shared session-scoped `env` fixture.
All identities, messages, blobs and SMTP replies are synthetic fixtures.
"""

import base64
import hashlib
import json
import os
import socket
import subprocess
import threading
import time

from conftest import BUILD_DIR, http_request, stop_proc, wait_port

CORE = "urn:ietf:params:jmap:core"
MAIL = "urn:ietf:params:jmap:mail"
SUB = "urn:ietf:params:jmap:submission"
ALL_CAPS = [CORE, MAIL, SUB]
PORT = 18090
DISABLED_PORT = 18091
USER = "alice"
PASSWORD = "alice-pass"


def _account_id(env, user=USER, password=PASSWORD):
    status, _, text = http_request(PORT, "/jmap/session", user, password)
    assert status == 200
    return json.loads(text)["primaryAccounts"][CORE]


def _account_hash(account_id):
    return hashlib.sha256(account_id.encode()).hexdigest()[:16]


def _basic(user, password):
    return b"Basic " + base64.b64encode(f"{user}:{password}".encode())


def _read_optional(path):
    if not os.path.isfile(path):
        return None
    with open(path, "rb") as fh:
        return fh.read()


def _raw_request(port, payload):
    with socket.create_connection(("127.0.0.1", port), timeout=10) as sock:
        sock.settimeout(10)
        try:
            sock.sendall(payload)
            sock.shutdown(socket.SHUT_WR)
        except OSError:
            return ""
        chunks = []
        while True:
            try:
                chunk = sock.recv(65536)
            except OSError:
                break
            if not chunk:
                break
            chunks.append(chunk)
    return b"".join(chunks).decode("latin-1")


def _status_of(raw):
    return int(raw.split("\r\n", 1)[0].split(" ")[1])


def _email_id(env):
    status, body = env.post(ALL_CAPS, [["Email/get", {}, "c1"]])
    assert status == 200
    emails = body["methodResponses"][0][1]["list"]
    if emails:
        return emails[0]["id"]
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/set",
                {
                    "create": {
                        "e_fixture": {
                            "mailboxIds": {_inbox_id(env): True},
                            "subject": "Synthetic coverage fixture",
                            "bodyValues": {"p1": {"value": "Synthetic fixture body"}},
                        }
                    }
                },
                "c1",
            ]
        ],
    )
    assert status == 200, body
    # The create reply may use UIDNEXT-1; query for the authoritative GUID ID.
    status, body = env.post(ALL_CAPS, [["Email/get", {}, "c1"]])
    assert status == 200, body
    emails = body["methodResponses"][0][1]["list"]
    assert emails, "created synthetic fixture email not visible"
    return emails[0]["id"]


def _identity_id(env):
    status, body = env.post(ALL_CAPS, [["Identity/get", {}, "c1"]])
    assert status == 200
    return body["methodResponses"][0][1]["list"][0]["id"]


def _inbox_id(env):
    status, body = env.post(ALL_CAPS, [["Mailbox/get", {}, "c1"]])
    assert status == 200
    return next(m["id"] for m in body["methodResponses"][0][1]["list"] if m["name"] == "INBOX")


def _submission_create(email_id, identity_id, rcpts=None, **extra):
    obj = {
        "emailId": email_id,
        "identityId": identity_id,
        "envelope": {
            "mailFrom": "synthetic@example.invalid",
            "rcptTo": rcpts if rcpts is not None else ["dest@example.invalid"],
        },
    }
    obj.update(extra)
    return {"create": {"s1": obj}}


def test_z_request_envelope_validation(env):
    """Invalid JMAP envelopes produce HTTP-level problem details."""
    bad_envelopes = [
        (
            {"using": [123], "methodCalls": [["Core/echo", {}, "c1"]]},
            400,
            "using entries must be strings",
        ),
        ({"using": [CORE]}, 400, "methodCalls must be a non-empty array"),
        ({"using": [CORE], "methodCalls": []}, 400, "methodCalls must be a non-empty array"),
        ({"using": [CORE], "methodCalls": [["Core/echo", {}]]}, 400, "3-element array"),
        (
            {"using": [CORE], "methodCalls": [["Core/echo/extra", {}, "c1"]]},
            400,
            "Invalid method name or callId",
        ),
        (
            {"using": [CORE], "methodCalls": [["Core/echo", [], "c1"]]},
            400,
            "arguments must be an object",
        ),
        (
            {"using": [CORE], "methodCalls": [["Core/echo", {}, "c1"]], "createdIds": []},
            400,
            "createdIds must be an object",
        ),
        (
            {"using": [CORE], "methodCalls": [["Core/echo", {}, "c1"]], "createdIds": {"": "v"}},
            400,
            "Invalid createdIds entry",
        ),
        (
            {
                "using": [CORE],
                "methodCalls": [["Core/echo", {}, "c1"]],
                "createdIds": {"k" * 65: "v"},
            },
            400,
            "Invalid createdIds entry",
        ),
        (
            {
                "using": [CORE],
                "methodCalls": [["Core/echo", {}, "c1"]],
                "createdIds": {"k": "v" * 65},
            },
            400,
            "Invalid createdIds entry",
        ),
        (
            {"using": [CORE], "methodCalls": [["Core/echo", {}, "c1"], ["Core/echo", {}, "c1"]]},
            400,
            "Duplicate callId",
        ),
        (
            {"using": [CORE], "methodCalls": [["Core/echo", {}, "c1"]] * 65},
            413,
            "Too many method calls",
        ),
    ]
    for envelope, expected_status, expected in bad_envelopes:
        status, _, text = http_request(PORT, "/jmap/", USER, PASSWORD, json.dumps(envelope))
        assert status == expected_status, (expected, status, text)
        assert expected in text, text


def test_z_raw_http_parser_and_auth_errors(env):
    """Malformed HTTP requests and Basic auth edge cases fail closed."""
    cases = [
        (b"", ""),
        (b"GET /jmap/", ""),
        (b"X" * 8200, ""),
        (b"X" * 8200 + b"\r\n\r\n", ""),
        (b"GET /jmap/\x01 HTTP/1.1\r\n\r\n", "malformed request line"),
        (b"GET\r\n\r\n", "malformed request line"),
        (b"GET /jmap/ HTTP/1.1\n\n", "malformed request line"),
        (b"PUT /jmap/ HTTP/1.1\r\n\r\n", "unsupported HTTP method"),
        (b"GET relative HTTP/1.1\r\n\r\n", "invalid request target"),
        (b"GET /jmap/ HTTP/2.0\r\n\r\n", "unsupported HTTP version"),
        (b"GET /jmap/session HTTP/1.1\r\nHost: x\r\n", ""),
        (b"GET /jmap/session HTTP/1.1\r\nX-Bad: \x01\r\n\r\n", "malformed or too many headers"),
        (
            b"GET /jmap/session HTTP/1.1\r\n" + b"X-H: v\r\n" * 65 + b"\r\n",
            "malformed or too many headers",
        ),
        (b"GET /jmap/session HTTP/1.1\r\nNoColon\r\n\r\n", "malformed header"),
        (b"GET /jmap/session HTTP/1.1\r\n: empty\r\n\r\n", "malformed header"),
        (b"GET /jmap/session HTTP/1.1\r\n" + b"A" * 130 + b": v\r\n\r\n", "header name too long"),
        (b"GET /jmap/session HTTP/1.1\r\nBad Name: v\r\n\r\n", "invalid header name"),
        (
            b"GET /jmap/session HTTP/1.1\r\nX-Pad: " + b"a" * 4100 + b"\r\n\r\n",
            "header value too long",
        ),
        (b"GET /jmap/session HTTP/1.1\r\nAuthorization: " + b"a" * 8200 + b"\r\n\r\n", ""),
        (b"POST /jmap/ HTTP/1.1\r\nContent-Length: \r\n\r\n", "invalid Content-Length"),
        (b"POST /jmap/ HTTP/1.1\r\nContent-Length: abc\r\n\r\n", "invalid Content-Length"),
        (
            b"POST /jmap/ HTTP/1.1\r\nContent-Length: " + b"9" * 30 + b"\r\n\r\n",
            "invalid Content-Length",
        ),
        (b"POST /jmap/ HTTP/1.1\r\nContent-Length: 5000\r\n\r\n", "413"),
        (
            b"POST /jmap/ HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n",
            "chunked transfer encoding is not supported",
        ),
        (
            b"GET /jmap/session HTTP/1.1\r\nAuthorization: Basic\r\n\r\n",
            "unsupported authentication scheme",
        ),
        (
            b"GET /jmap/session HTTP/1.1\r\nAuthorization: Basic !!!\r\n\r\n",
            ("invalid base64 credentials", "malformed Basic credentials"),
        ),
        (
            b"GET /jmap/session HTTP/1.1\r\nAuthorization: Basic "
            + base64.b64encode(b"ali\nce:alice-pass")
            + b"\r\n\r\n",
            "malformed Basic username",
        ),
        (
            b"GET /jmap/session HTTP/1.1\r\nAuthorization: Basic "
            + base64.b64encode(b"alice")
            + b"\r\n\r\n",
            "malformed Basic credentials",
        ),
        (
            b"GET /jmap/session HTTP/1.1\r\nAuthorization: Basic "
            + base64.b64encode(b":alice-pass")
            + b"\r\n\r\n",
            "malformed Basic credentials",
        ),
    ]
    for payload, expected in cases:
        raw = _raw_request(PORT, payload)
        if not expected:
            assert raw == "", payload[:80]
        elif expected == "413":
            assert _status_of(raw) == 413, raw
        elif isinstance(expected, tuple):
            assert _status_of(raw) == 401, raw
            assert any(msg in raw for msg in expected), (expected, raw)
        else:
            assert expected in raw, (expected, raw)

    # Multiple spaces after "Basic" and trailing header whitespace are tolerated.
    ok = _raw_request(
        PORT,
        b"GET /jmap/session HTTP/1.1\r\nHost: x   \r\nAuthorization: Basic    "
        + base64.b64encode(b"alice:alice-pass")
        + b"\r\n\r\n",
    )
    assert _status_of(ok) == 200
    assert json.loads(ok.split("\r\n\r\n", 1)[1])["username"] == USER


def test_z_routes_methods_and_well_known(env):
    """HEAD, GET, POST and query strings on all routes."""
    auth = _basic(USER, PASSWORD)
    for method, path in (
        ("HEAD", "/jmap/session"),
        ("GET", "/jmap/"),
        ("POST", "/jmap/session"),
        ("POST", "/.well-known/jmap"),
        ("POST", "/jmap/unknown"),
        ("GET", "/jmap/upload/acc_unknown/"),
    ):
        raw = _raw_request(
            PORT,
            method.encode()
            + b" "
            + path.encode()
            + b" HTTP/1.1\r\n"
            + b"Authorization: "
            + auth
            + b"\r\nContent-Length: 0\r\n\r\n",
        )
        assert _status_of(raw) == 404, (method, path, raw)

    account = _account_id(env)
    status, _, text = http_request(PORT, "/jmap/session?cache=1", USER, PASSWORD)
    assert status == 200
    assert json.loads(text)["username"] == USER
    status, _, text = http_request(PORT, f"/jmap/eventsource/{account}?since=0", USER, PASSWORD)
    assert status == 200
    assert "event: state" in text
    status, headers, _ = http_request(PORT, "/.well-known/jmap", USER, PASSWORD)
    assert status == 302
    assert headers.get("Location") == "/jmap/session"
    status, _, text = http_request(DISABLED_PORT, "/jmap/", USER, PASSWORD, "{}")
    assert status == 503
    assert "disabled" in text


def test_z_identity_and_submission_reads(env):
    """Identity/get, EmailSubmission/get, /query, /changes and /queryChanges."""
    status, body = env.post(ALL_CAPS, [["Identity/get", {}, "c1"]])
    assert status == 200
    identities = body["methodResponses"][0][1]["list"]
    assert len(identities) == 1
    assert identities[0]["email"].endswith("@example.invalid")
    assert "state" in body["methodResponses"][0][1]

    status, body = env.post(ALL_CAPS, [["EmailSubmission/get", {}, "c1"]])
    assert status == 200
    get_args = body["methodResponses"][0][1]
    assert "state" in get_args
    assert isinstance(get_args["list"], list)
    assert isinstance(get_args["notFound"], list)
    for rec in get_args["list"]:
        assert set(rec) >= {"id", "emailId", "identityId", "sendAt", "envelope", "status"}
        assert "mailFrom" in rec["envelope"]
        assert isinstance(rec["envelope"]["rcptTo"], list)

    status, body = env.post(ALL_CAPS, [["EmailSubmission/query", {}, "c1"]])
    assert status == 200
    query_args = body["methodResponses"][0][1]
    assert query_args["total"] == len(query_args["resultIds"])

    # Record the current state in the journal, then ask for changes from it.
    status, body = env.post(
        ALL_CAPS, [["EmailSubmission/changes", {"sinceState": "sub:deadbeef"}, "c1"]]
    )
    assert status == 200
    assert "cannotCalculateChanges" in body["methodResponses"][0][1]["type"]
    old_state = query_args["state"]

    status, body = env.post(
        ALL_CAPS,
        [["EmailSubmission/queryChanges", {"sinceQueryState": "sub:deadbeef"}, "c1"]],
    )
    assert status == 200
    assert "cannotCalculateChanges" in body["methodResponses"][0][1]["type"]

    status, body = env.post(
        ALL_CAPS, [["EmailSubmission/changes", {"sinceState": old_state}, "c1"]]
    )
    assert status == 200, body
    resp = body["methodResponses"][0][1]
    assert "invalidRequest" in resp.get("type", "") or "oldState" in resp
    status, body = env.post(
        ALL_CAPS,
        [["EmailSubmission/queryChanges", {"sinceQueryState": old_state}, "c1"]],
    )
    assert status == 200, body
    resp = body["methodResponses"][0][1]
    assert "invalidRequest" in resp.get("type", "") or "oldState" in resp

    # Bob's account has no submissions from these tests; reads must be safe.
    status, body = env.post(
        ALL_CAPS, [["EmailSubmission/query", {}, "c1"]], user="bob", password="bob-pass"
    )
    assert status == 200, body
    assert isinstance(body["methodResponses"][0][1]["resultIds"], list)


def test_z_submission_set_validation_and_dot_stuffing(env):
    """Submission/set argument, envelope and onSuccessDestroyEmail handling."""
    email_id = _email_id(env)
    identity_id = _identity_id(env)

    status, body = env.post(ALL_CAPS, [["EmailSubmission/set", {}, "c1"]])
    assert "invalidRequest" in body["methodResponses"][0][1]["type"]
    status, body = env.post(ALL_CAPS, [["EmailSubmission/set", {"create": "not-an-object"}, "c1"]])
    assert "invalidRequest" in body["methodResponses"][0][1]["type"]

    invalid_objects = [
        {},
        {"identityId": "id_deadbeef"},
        {"emailId": "em_deadbeef", "identityId": "id_deadbeef"},
        {
            "emailId": email_id,
            "identityId": "id_deadbeef",
            "envelope": {
                "mailFrom": "synthetic@example.invalid",
                "rcptTo": ["dest@example.invalid"],
            },
        },
        {
            "emailId": email_id,
            "identityId": identity_id,
            "envelope": {"mailFrom": "synthetic@example.invalid"},
        },
        {
            "emailId": email_id,
            "identityId": identity_id,
            "envelope": {"rcptTo": ["dest@example.invalid"]},
        },
        {
            "emailId": email_id,
            "identityId": identity_id,
            "envelope": {"mailFrom": "synthetic@example.invalid", "rcptTo": "dest@example.invalid"},
        },
        {
            "emailId": email_id,
            "identityId": identity_id,
            "envelope": {"mailFrom": "synthetic@example.invalid", "rcptTo": []},
        },
        {
            "emailId": email_id,
            "identityId": identity_id,
            "envelope": {
                "mailFrom": "synthetic@example.invalid",
                "rcptTo": [f"r{i}@example.invalid" for i in range(17)],
            },
        },
        {
            "emailId": email_id,
            "identityId": identity_id,
            "envelope": {"mailFrom": "not-an-address", "rcptTo": ["dest@example.invalid"]},
        },
        {
            "emailId": email_id,
            "identityId": identity_id,
            "envelope": {"mailFrom": "bad<@example.invalid", "rcptTo": ["dest@example.invalid"]},
        },
        {
            "emailId": email_id,
            "identityId": identity_id,
            "envelope": {"mailFrom": "synthetic@example.invalid", "rcptTo": ["no-at-sign"]},
        },
        {
            "emailId": email_id,
            "identityId": identity_id,
            "envelope": {
                "mailFrom": "synthetic@example.invalid",
                "rcptTo": ["bad<dest@example.invalid"],
            },
        },
        {
            "emailId": email_id,
            "identityId": identity_id,
            "envelope": {
                "mailFrom": "synthetic@example.invalid",
                "rcptTo": ["dest@example.invalid", 17],
            },
        },
        {
            "emailId": "em_deadbeef",
            "identityId": identity_id,
            "envelope": {
                "mailFrom": "synthetic@example.invalid",
                "rcptTo": ["dest@example.invalid"],
            },
        },
    ]
    for obj in invalid_objects:
        status, body = env.post(ALL_CAPS, [["EmailSubmission/set", {"create": {"s1": obj}}, "c1"]])
        assert status == 200, (obj, status, body)
        assert "s1" in body["methodResponses"][0][1]["notCreated"], (obj, body)
        not_created_type = body["methodResponses"][0][1]["notCreated"]["s1"]["type"]
        assert "invalidRequest" in not_created_type or "notFound" in not_created_type, (
            obj,
            not_created_type,
        )

    # Multiple recipients, non-matching onSuccessDestroyEmail.
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "EmailSubmission/set",
                _submission_create(
                    email_id,
                    identity_id,
                    ["first@example.invalid", "second@example.invalid"],
                    onSuccessDestroyEmail=["em_deadbeef"],
                ),
                "c1",
            ]
        ],
    )
    assert status == 200
    assert body["createdIds"]["s1"].startswith("sub_")
    assert "onSuccessDestroyEmail" in body["methodResponses"][0][1]
    assert body["methodResponses"][0][1]["onSuccessDestroyEmail"] == {}

    # Create a message whose body has a dot-leading line to exercise SMTP dot-stuffing.
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/set",
                {
                    "create": {
                        "e_dot": {
                            "mailboxIds": {_inbox_id(env): True},
                            "subject": "Synthetic dot-stuffing fixture",
                            "bodyValues": {"p1": {"value": "start\r\n.dotline\r\nend\r\n"}},
                        }
                    }
                },
                "c1",
            ]
        ],
    )
    assert status == 200, body
    assert "e_dot" in body["createdIds"], body
    # Resolve the GUID-derived email ID from a read call, not the create reply.
    status, body = env.post(ALL_CAPS, [["Email/get", {}, "c1"]])
    assert status == 200, body
    dot_email_id = next(
        e["id"]
        for e in body["methodResponses"][0][1]["list"]
        if e.get("subject") == "Synthetic dot-stuffing fixture"
    )
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "EmailSubmission/set",
                _submission_create(dot_email_id, identity_id, onSuccessDestroyEmail=[dot_email_id]),
                "c1",
            ]
        ],
    )
    assert status == 200
    assert body["createdIds"]["s1"].startswith("sub_")
    assert dot_email_id in body["methodResponses"][0][1]["onSuccessDestroyEmail"]


def test_z_submission_state_transitions(env):
    """Submission state changes and queryChanges against journaled states."""
    account = _account_id(env)
    path = os.path.join(env.root, "run", "jmap-state", _account_hash(account), "submissions")
    if os.path.isdir(path):
        os.rmdir(path)
    original = _read_optional(path)
    email_id = _email_id(env)
    identity_id = _identity_id(env)

    try:
        # Start from a known single-line state so the journal and state are deterministic.
        base_line = (
            b"sub_covbase\tem_covbase\t"
            + identity_id.encode()
            + b"\tsynthetic@example.invalid\tdest@example.invalid\t"
            b"1700000000\tsubmitted\n"
        )
        with open(path, "wb") as out:
            out.write(base_line)
        status, body = env.post(ALL_CAPS, [["EmailSubmission/get", {}, "c1"]])
        assert status == 200, body
        old_state = body["methodResponses"][0][1]["state"]
        assert old_state.startswith("sub:")

        # Calling changes with the current state journals it and returns "No state change".
        status, body = env.post(
            ALL_CAPS, [["EmailSubmission/changes", {"sinceState": old_state}, "c1"]]
        )
        assert status == 200, body
        assert "invalidRequest" in body["methodResponses"][0][1]["type"]

        status, body = env.post(
            ALL_CAPS, [["EmailSubmission/changes", {"sinceState": "sub:deadbeef"}, "c1"]]
        )
        assert status == 200, body
        assert "cannotCalculateChanges" in body["methodResponses"][0][1]["type"]

        status, body = env.post(
            ALL_CAPS,
            [["EmailSubmission/set", _submission_create(email_id, identity_id), "c1"]],
        )
        assert status == 200, body
        assert body["createdIds"]["s1"].startswith("sub_")

        # The state loader reads only the first line; simulate a status change on that
        # record so the derived state advances deterministically.
        with open(path, "wb") as out:
            out.write(base_line.replace(b"\tsubmitted\n", b"\tdelivered\n"))
        status, body = env.post(ALL_CAPS, [["EmailSubmission/query", {}, "c1"]])
        assert status == 200, body
        new_state = body["methodResponses"][0][1]["state"]
        assert new_state != old_state

        status, body = env.post(
            ALL_CAPS, [["EmailSubmission/changes", {"sinceState": old_state}, "c1"]]
        )
        assert status == 200, body
        args = body["methodResponses"][0][1]
        assert args["oldState"] == old_state
        assert args["newState"] == new_state
        assert args["canCalculateChanges"] is True
        assert args["hasMoreChanges"] is False
        assert isinstance(args["total"], int)

        status, body = env.post(
            ALL_CAPS, [["EmailSubmission/queryChanges", {"sinceQueryState": new_state}, "c1"]]
        )
        assert status == 200, body
        assert "invalidRequest" in body["methodResponses"][0][1]["type"]

        status, body = env.post(
            ALL_CAPS, [["EmailSubmission/queryChanges", {"sinceQueryState": old_state}, "c1"]]
        )
        assert status == 200, body
        args = body["methodResponses"][0][1]
        assert args["oldState"] == old_state
        assert args["canCalculateChanges"] is True
    finally:
        if original is not None:
            with open(path, "wb") as out:
                out.write(original)
        elif os.path.exists(path):
            os.unlink(path)


def test_z_submission_storage_edge_cases(env):
    """Corrupt or non-regular submission state files return errors safely."""
    account = _account_id(env)
    path = os.path.join(env.root, "run", "jmap-state", _account_hash(account), "submissions")
    if os.path.isdir(path):
        os.rmdir(path)
    original = _read_optional(path)

    def _expect_server_error(method, args):
        status, body = env.post(ALL_CAPS, [[method, args, "c1"]])
        assert status == 200
        resp = body["methodResponses"][0][1]
        assert "serverError" in resp.get("type", ""), (method, resp)

    try:
        if os.path.exists(path):
            os.unlink(path)
        os.mkdir(path)
        for method, arg_name in (
            ("EmailSubmission/get", None),
            ("EmailSubmission/query", None),
            ("EmailSubmission/changes", "sinceState"),
            ("EmailSubmission/queryChanges", "sinceQueryState"),
        ):
            _expect_server_error(method, {arg_name: "sub:deadbeef"} if arg_name else {})

        os.rmdir(path)
        with open(path, "wb") as out:
            out.write(b"x" * 262145)
        _expect_server_error("EmailSubmission/get", {})
        _expect_server_error("EmailSubmission/changes", {"sinceState": "sub:deadbeef"})

        # A single malformed line is skipped (load error branch).
        with open(path, "wb") as out:
            out.write(b"incomplete\tline\n")
        status, body = env.post(ALL_CAPS, [["EmailSubmission/get", {}, "c1"]])
        assert status == 200, body
        assert body["methodResponses"][0][1]["list"] == []

        # A single well-formed record with multiple recipients is serialized.
        with open(path, "wb") as out:
            out.write(
                b"sub_deadbeef\tem_deadbeef\tid_deadbeef\t"
                b"synthetic@example.invalid\t"
                b"one@example.invalid,two@example.invalid\t"
                b"1700000000\tsubmitted\n"
            )
        status, body = env.post(ALL_CAPS, [["EmailSubmission/get", {}, "c1"]])
        assert status == 200, body
        records = body["methodResponses"][0][1]["list"]
        synthetic = next(r for r in records if r["id"] == "sub_deadbeef")
        assert synthetic["envelope"]["rcptTo"] == ["one@example.invalid", "two@example.invalid"]
        assert synthetic["status"] == "submitted"
    finally:
        if os.path.isdir(path):
            os.rmdir(path)
        elif original is not None:
            with open(path, "wb") as out:
                out.write(original)
        elif os.path.exists(path):
            os.unlink(path)


class _ScriptedSink:
    """Tiny synthetic SMTP sink that replies with scripted failure codes."""

    def __init__(self, replies):
        self.replies = list(replies)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 2525))
        self.sock.listen(8)
        self.sock.settimeout(0.2)
        self.stop_event = threading.Event()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _next(self):
        return self.replies.pop(0) if self.replies else None

    def _run(self):
        while not self.stop_event.is_set():
            try:
                conn, _ = self.sock.accept()
            except TimeoutError:
                continue
            except OSError:
                break
            with conn:
                conn.settimeout(5)
                greeting = self._next()
                if greeting is None or greeting == b"CLOSE":
                    continue
                try:
                    conn.sendall(greeting)
                except OSError:
                    continue
                while not self.stop_event.is_set():
                    try:
                        line = conn.recv(4096)
                    except OSError:
                        break
                    if not line:
                        break
                    for cmd in line.split(b"\r\n"):
                        if not cmd:
                            continue
                        reply = self._next()
                        if reply is None or reply == b"CLOSE":
                            return
                        try:
                            conn.sendall(reply)
                        except OSError:
                            return
                        if cmd.upper().startswith(b"DATA") and reply.startswith(b"354"):
                            buf = b""
                            while not buf.endswith(b"\r\n.\r\n"):
                                more = conn.recv(4096)
                                if not more:
                                    return
                                buf += more
                            final = self._next()
                            if final is None or final == b"CLOSE":
                                return
                            try:
                                conn.sendall(final)
                            except OSError:
                                return

    def close(self):
        self.stop_event.set()
        self.sock.close()
        self.thread.join(timeout=5)
        deadline = time.time() + 5
        while time.time() < deadline:
            try:
                with socket.create_connection(("127.0.0.1", 2525), timeout=0.1):
                    time.sleep(0.05)
            except OSError:
                break


def test_z_submission_smtp_rejections(env):
    """SMTP protocol and status-code failures map to per-object errors."""
    email_id = _email_id(env)
    identity_id = _identity_id(env)
    create = _submission_create(email_id, identity_id)
    ok = b"220 synthetic.ready\r\n"
    ehlo = b"250 synthetic.ready\r\n"
    mail = b"250 sender accepted\r\n"
    rcpt = b"250 recipient accepted\r\n"
    data = b"354 end data with <CR><LF>.<CR><LF>\r\n"

    scenarios = [
        ([b"550 service unavailable\r\n"], "serverError"),
        ([b"CLOSE"], "serverError"),
        ([ok, b"550 ehlo rejected\r\n"], "serverError"),
        ([ok, ehlo, b"550 sender rejected\r\n"], "serverError"),
        ([ok, ehlo, mail, b"550 recipient rejected\r\n"], "serverError"),
        ([ok, ehlo, mail, rcpt, b"554 data rejected\r\n"], "serverError"),
        ([ok, ehlo, mail, rcpt, data, b"450 temporary failure\r\n"], "limit"),
    ]

    stop_proc(env.sink)
    try:
        for replies, expected in scenarios:
            sink = _ScriptedSink(replies)
            try:
                status, body = env.post(ALL_CAPS, [["EmailSubmission/set", create, "c1"]])
                assert status == 200
                not_created = body["methodResponses"][0][1]["notCreated"]
                assert expected in not_created["s1"]["type"], (replies, not_created)
            finally:
                sink.close()
    finally:
        env.sink = subprocess.Popen(
            [os.path.join(BUILD_DIR, "smtp-sink"), "2525", env.capture],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        assert wait_port(2525), "mock SMTP sink did not restart"


def test_z_upload_download_and_import_edge_cases(env):
    """Blob IDs, filenames, account scoping, expiry and Email/import."""
    account = _account_id(env)
    bob_account = _account_id(env, "bob", "bob-pass")

    # Invalid blob IDs and unsafe filenames.
    for bad_blob in ("bl_short", "xx_" + "0" * 32, "bl_" + "z" * 31 + "a", "up_" + "G" * 32):
        status, _, _ = http_request(
            PORT, f"/jmap/download/{account}/{bad_blob}/file.txt", USER, PASSWORD
        )
        assert status == 404, bad_blob
    for bad_name in ("note%20.txt", 'a"b', "a%20b", "a<b", "a\\b"):
        raw = _raw_request(
            PORT,
            b"GET /jmap/download/"
            + account.encode()
            + b"/bl_"
            + b"0" * 32
            + b"/"
            + bad_name.encode()
            + b" HTTP/1.1\r\nAuthorization: "
            + _basic(USER, PASSWORD)
            + b"\r\n\r\n",
        )
        assert _status_of(raw) == 404, (bad_name, raw)

    # Malformed download URLs and wrong account.
    for path in (
        "/jmap/download/",
        f"/jmap/download/{account}",
        f"/jmap/download/{account}/bl_{'0' * 32}",
        f"/jmap/download/{bob_account}/bl_{'0' * 32}/file.txt",
        "/jmap/download/acc_unknown/bl_" + "0" * 32 + "/file.txt",
    ):
        status, _, _ = http_request(PORT, path, USER, PASSWORD)
        assert status == 404, path

    # Missing upload file and missing message blob.
    status, _, _ = http_request(
        PORT, f"/jmap/download/{account}/up_{'0' * 32}/missing.bin", USER, PASSWORD
    )
    assert status == 404
    status, _, _ = http_request(
        PORT, f"/jmap/download/{account}/bl_{'0' * 32}/missing.eml", USER, PASSWORD
    )
    assert status == 404

    # Download an existing message blob, with and without accept query.
    status, body = env.post(ALL_CAPS, [["Email/get", {}, "c1"]])
    assert status == 200
    blob_id = body["methodResponses"][0][1]["list"][0]["blobId"]
    assert blob_id.startswith("bl_")
    status, headers, data = http_request(
        PORT, f"/jmap/download/{account}/{blob_id}/message.eml", USER, PASSWORD
    )
    assert status == 200
    assert data
    assert headers.get("Content-Type") == "application/octet-stream"
    status, headers, data = http_request(
        PORT, f"/jmap/download/{account}/{blob_id}/message.eml?accept=text", USER, PASSWORD
    )
    assert status == 200
    assert "charset=utf-8" in headers.get("Content-Type", "")

    # Upload validation: wrong account, empty body, and colliding blob path.
    status, _, _ = http_request(
        PORT,
        f"/jmap/upload/{bob_account}/",
        USER,
        PASSWORD,
        b"synthetic",
        content_type="text/plain",
    )
    assert status == 404
    status, _, _ = http_request(
        PORT, f"/jmap/upload/{account}/", USER, PASSWORD, b"", content_type="text/plain"
    )
    assert status == 413

    import_payload = (
        b"From: synthetic@example.invalid\r\n"
        b"Subject: Synthetic submission import fixture\r\n\r\n"
        b"Body for submission coverage\r\n"
    )
    expected_blob = (
        "up_" + hashlib.sha256(f"{account}\n".encode() + import_payload).hexdigest()[:32]
    )
    upload_dir = os.path.join(env.root, "run", "jmap-uploads", _account_hash(account))
    collide = os.path.join(upload_dir, expected_blob)
    os.makedirs(upload_dir, exist_ok=True)
    os.mkdir(collide)
    try:
        status, _, _ = http_request(
            PORT,
            f"/jmap/upload/{account}/",
            USER,
            PASSWORD,
            import_payload,
            content_type="message/rfc822",
        )
        assert status == 500
    finally:
        os.rmdir(collide)

    expiry_payload = b"synthetic-submission-expiry-trigger-2026"
    expiry_blob = "up_" + hashlib.sha256(f"{account}\n".encode() + expiry_payload).hexdigest()[:32]
    try:
        status, _, text = http_request(
            PORT,
            f"/jmap/upload/{account}/",
            USER,
            PASSWORD,
            import_payload,
            content_type="message/rfc822",
        )
        assert status == 201, (status, text)
        assert json.loads(text)["blobId"] == expected_blob

        # Email/import from blob, plus invalid upload blob IDs.
        status, body = env.post(
            ALL_CAPS,
            [
                [
                    "Email/import",
                    {
                        "emails": {
                            "i1": {"mailboxIds": {_inbox_id(env): True}, "blobId": expected_blob}
                        }
                    },
                    "c1",
                ]
            ],
        )
        assert status == 200, body
        assert "i1" in body["createdIds"]
        status, body = env.post(
            ALL_CAPS,
            [
                [
                    "Email/import",
                    {
                        "emails": {
                            "i2": {
                                "mailboxIds": {_inbox_id(env): True},
                                "blobId": "bl_" + "0" * 32,
                            }
                        }
                    },
                    "c1",
                ]
            ],
        )
        assert status == 200, body
        assert "i2" in body["methodResponses"][0][1]["notCreated"]

        # Expire the uploaded file and confirm download fails after another upload.
        os.utime(os.path.join(upload_dir, expected_blob), (1000000, 1000000))
        status, _, text = http_request(
            PORT,
            f"/jmap/upload/{account}/",
            USER,
            PASSWORD,
            expiry_payload,
            content_type="text/plain",
        )
        assert status == 201, (status, text)
        status, _, _ = http_request(
            PORT, f"/jmap/download/{account}/{expected_blob}/import.eml", USER, PASSWORD
        )
        assert status == 404
    finally:
        for name in (expected_blob, expiry_blob):
            blob_path = os.path.join(upload_dir, name)
            if os.path.isfile(blob_path):
                os.unlink(blob_path)
