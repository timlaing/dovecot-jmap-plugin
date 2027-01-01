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
    return json.loads(text)["primaryAccounts"][MAIL]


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
        (b"X" * 8200, "413"),
        (b"X" * 8200 + b"\r\n\r\n", "413"),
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
        (b"GET /jmap/session HTTP/1.1\r\nAuthorization: " + b"a" * 8200 + b"\r\n\r\n", "413"),
        (b"POST /jmap/ HTTP/1.1\r\nContent-Length: \r\n\r\n", "invalid Content-Length"),
        (b"POST /jmap/ HTTP/1.1\r\nContent-Length: abc\r\n\r\n", "invalid Content-Length"),
        (
            b"POST /jmap/ HTTP/1.1\r\nContent-Length: " + b"9" * 30 + b"\r\n\r\n",
            "invalid Content-Length",
        ),
        (b"POST /jmap/ HTTP/1.1\r\nContent-Length: 20000\r\n\r\n", "413"),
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
    assert query_args["total"] == len(query_args["ids"])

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
    assert isinstance(body["methodResponses"][0][1]["ids"], list)
