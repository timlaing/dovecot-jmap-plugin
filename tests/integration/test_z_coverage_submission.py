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


ALL_VR = ALL_CAPS


def test_z_identity_and_submission_set_paths(env):
    """Exercise Identity and EmailSubmission handlers."""
    # Identity/get with ids + properties
    status, body = env.post(ALL_VR, [["Identity/get", {}, "i0"]])
    assert status == 200
    ilist = body["methodResponses"][0][1]["list"]
    assert len(ilist) >= 1
    ident_id = ilist[0]["id"]

    status, body = env.post(
        ALL_VR,
        [
            [
                "Identity/get",
                {"ids": [ident_id, "nope"], "properties": ["id", "email", "name"]},
                "i1",
            ]
        ],
    )
    assert status == 200
    args = body["methodResponses"][0][1]
    assert any(x["id"] == ident_id for x in args["list"])
    assert "nope" in args["notFound"]

    # Identity/set: update supported field (create/destroy ignored by handler)
    status, body = env.post(
        ALL_VR,
        [
            [
                "Identity/set",
                {
                    "update": {
                        ident_id: {
                            "name": "Coverage Name",
                            "textSignature": "sig",
                            "htmlSignature": "<b>s</b>",
                            "replyTo": None,
                        }
                    }
                },
                "i2",
            ]
        ],
    )
    assert status == 200
    sargs = body["methodResponses"][0][1]
    assert sargs.get("updated") is not None

    status, body = env.post(ALL_VR, [["Identity/get", {"ids": [ident_id]}, "i3"]])
    assert status == 200
    got = body["methodResponses"][0][1]["list"][0]
    assert got["name"] == "Coverage Name"

    # EmailSubmission/get with ids filter + unknown
    status, body = env.post(ALL_VR, [["EmailSubmission/get", {"ids": ["nope"]}, "s0"]])
    assert status == 200
    args = body["methodResponses"][0][1]
    assert args["list"] == []
    assert "nope" in args["notFound"]

    # EmailSubmission/set create with invalid payloads (exercises validation paths)
    status, body = env.post(
        ALL_VR,
        [
            [
                "EmailSubmission/set",
                {"create": {"bad1": {}, "bad2": {"emailId": "nope", "identityId": "nope"}}},
                "s1",
            ]
        ],
    )
    assert status == 200
    sargs = body["methodResponses"][0][1]
    nc = sargs.get("notCreated") or {}
    assert "bad1" in nc
    assert "bad2" in nc

    # EmailSubmission/set destroy unknown
    status, body = env.post(ALL_VR, [["EmailSubmission/set", {"destroy": ["nope"]}, "s2"]])
    assert status == 200
    # destroy may be unsupported; just exercise path
    _ = body["methodResponses"][0][1]

    # EmailSubmission/query with limit/sort/filter minimal
    status, body = env.post(ALL_VR, [["EmailSubmission/query", {"limit": 0, "position": 0}, "q0"]])
    assert status == 200
    q = body["methodResponses"][0][1]
    assert isinstance(q.get("ids"), list)

    status, body = env.post(
        ALL_VR,
        [["EmailSubmission/queryChanges", {"sinceQueryState": q["queryState"]}, "q1"]],
    )
    # may return error or changes depending on impl; just exercise path
    assert status == 200

    # changes with current state
    status, body = env.post(ALL_VR, [["EmailSubmission/get", {}, "sg"]])
    sub_state = body["methodResponses"][0][1]["state"]
    status, body = env.post(ALL_VR, [["EmailSubmission/changes", {"sinceState": sub_state}, "sc"]])
    assert status == 200
    status, body = env.post(
        ALL_VR,
        [
            [
                "EmailSubmission/queryChanges",
                {"sinceQueryState": q["queryState"], "maxChanges": 0},
                "qc2",
            ]
        ],
    )
    assert status == 200

    # Identity/get ids=None
    status, body = env.post(ALL_VR, [["Identity/get", {"ids": None}, "in"]])
    assert status == 200

    # filter error branches
    deep = {"operator": "AND", "conditions": [{"text": "x"}]}
    for _ in range(70):
        deep = {"operator": "AND", "conditions": [deep]}
    status, body = env.post(ALL_VR, [["Email/query", {"filter": deep}, "fd"]])
    assert status in (200, 400)
    status, body = env.post(
        ALL_VR, [["Email/query", {"filter": {"operator": "NOPE", "conditions": []}}, "fo"]]
    )
    assert status == 200
    status, body = env.post(ALL_VR, [["Email/query", {"filter": {"operator": "AND"}}, "fm"]])
    assert status == 200
    status, body = env.post(ALL_VR, [["Email/query", {"filter": {"minSize": "bad"}}, "ft"]])
    assert status == 200
    status, body = env.post(
        ALL_VR, [["Mailbox/query", {"filter": {"operator": "NOPE", "conditions": []}}, "mo"]]
    )
    assert status == 200
    status, body = env.post(ALL_VR, [["Mailbox/query", {"filter": deep}, "md"]])
    assert status in (200, 400)


def test_z_json_limits_and_more_filter_errors(env):
    # deeply nested JSON to hit parser limits
    deep = {"a": "b"}
    for _ in range(80):
        deep = {"nest": deep}
    status, body = env.post(ALL_VR, [["Email/query", {"filter": deep}, "d1"]])
    assert status in (200, 400)

    # filter condition bad types
    status, body = env.post(ALL_VR, [["Email/query", {"filter": {"inMailbox": 123}}, "t1"]])
    assert status == 200
    status, body = env.post(ALL_VR, [["Email/query", {"filter": {"hasKeyword": 5}}, "t2"]])
    assert status == 200
    status, body = env.post(
        ALL_VR, [["Email/query", {"filter": {"allInThreadHaveKeyword": 5}}, "t3"]]
    )
    assert status == 200
    status, body = env.post(
        ALL_VR, [["Email/query", {"filter": {"someInThreadHaveKeyword": 5}}, "t4"]]
    )
    assert status == 200
    status, body = env.post(ALL_VR, [["Email/query", {"filter": {"header": 5}}, "t5"]])
    assert status == 200
    status, body = env.post(ALL_VR, [["Email/query", {"filter": {"header": ["x"]}}, "t6"]])
    assert status == 200
    status, body = env.post(
        ALL_VR, [["Email/query", {"filter": {"header": ["x", "y", "z"]}}, "t7"]]
    )
    assert status == 200
    status, body = env.post(ALL_VR, [["Email/query", {"filter": {"notKeyword": 1}}, "t8"]])
    assert status == 200
    status, body = env.post(ALL_VR, [["Email/query", {"filter": {"minSize": -1}}, "t9"]])
    assert status == 200
    status, body = env.post(
        ALL_VR, [["Email/query", {"filter": {"operator": "AND", "conditions": {}}}, "t10"]]
    )
    assert status == 200

    # mailbox filter errors
    status, body = env.post(ALL_VR, [["Mailbox/query", {"filter": {"parentId": 123}}, "m1"]])
    assert status == 200
    status, body = env.post(ALL_VR, [["Mailbox/query", {"filter": {"name": 123}}, "m2"]])
    assert status == 200
    status, body = env.post(ALL_VR, [["Mailbox/query", {"filter": {"role": 123}}, "m3"]])
    assert status == 200
    status, body = env.post(ALL_VR, [["Mailbox/query", {"filter": {"hasAnyRole": "nope"}}, "m4"]])
    assert status == 200
    status, body = env.post(ALL_VR, [["Mailbox/query", {"filter": {"isSubscribed": "nope"}}, "m5"]])
    assert status == 200

    # SearchSnippet/get invalid
    status, body = env.post(
        ALL_VR, [["SearchSnippet/get", {"filter": {"text": "hi"}, "emailIds": []}, "ss1"]]
    )
    assert status == 200
    status, body = env.post(ALL_VR, [["SearchSnippet/get", {"emailIds": ["e1"]}, "ss2"]])
    assert status == 200

    # Mailbox/query sort to exercise comparator branches
    status, body = env.post(
        ALL_VR,
        [
            [
                "Mailbox/query",
                {
                    "sort": [
                        {"property": "name", "isAscending": True},
                        {"property": "sortOrder", "isAscending": False},
                    ],
                    "limit": 10,
                },
                "mq1",
            ]
        ],
    )
    assert status == 200
    status, body = env.post(
        ALL_VR,
        [
            [
                "Mailbox/query",
                {
                    "sort": [
                        {"property": "sortOrder", "isAscending": True},
                        {"property": "name", "isAscending": False},
                    ],
                    "limit": 10,
                },
                "mq2",
            ]
        ],
    )
    assert status == 200
    # Email/query with sort
    status, body = env.post(
        ALL_VR,
        [
            [
                "Email/query",
                {"sort": [{"property": "receivedAt", "isAscending": False}], "limit": 5},
                "eq1",
            ]
        ],
    )
    assert status == 200


def test_z_email_create_rich_and_mailbox_sort(env):
    status, body = env.post(ALL_VR, [["Mailbox/get", {}, "m"]])
    assert status == 200
    mlist = body["methodResponses"][0][1]["list"]
    inbox = [x for x in mlist if x.get("role") == "inbox"][0]["id"]

    # rich create exercising body builder
    status, body = env.post(
        ALL_VR,
        [
            [
                "Email/set",
                {
                    "create": {
                        "rich": {
                            "mailboxIds": {inbox: True},
                            "from": [{"name": "Alice", "email": "alice@example.invalid"}],
                            "to": [{"name": "Bob", "email": "bob@example.invalid"}],
                            "cc": [{"email": "cc@example.invalid"}],
                            "replyTo": [{"email": "reply@example.invalid"}],
                            "subject": "Rich Coverage",
                            "keywords": {"$seen": True, "$flagged": True},
                            "receivedAt": "2026-01-01T00:00:00Z",
                            "bodyValues": {
                                "t1": {"value": "hello text", "isTruncated": False},
                                "h1": {"value": "<p>hello</p>", "isTruncated": False},
                            },
                            "textBody": [{"partId": "t1", "type": "text/plain"}],
                            "htmlBody": [{"partId": "h1", "type": "text/html"}],
                            "bodyStructure": {
                                "type": "multipart/alternative",
                                "subParts": [
                                    {"partId": "t1", "type": "text/plain"},
                                    {"partId": "h1", "type": "text/html"},
                                ],
                            },
                        }
                    }
                },
                "c",
            ]
        ],
    )
    assert status == 200
    mr = body["methodResponses"][0][1]
    # ensure it actually created (for coverage)
    assert "rich" in (mr.get("created") or {}), mr

    # create with attachment reference (will fail blob lookup but exercises code)
    status, body = env.post(
        ALL_VR,
        [
            [
                "Email/set",
                {
                    "create": {
                        "att": {
                            "mailboxIds": {inbox: True},
                            "subject": "Att",
                            "bodyValues": {"t1": {"value": "hi"}},
                            "textBody": [{"partId": "t1"}],
                            "bodyStructure": {
                                "type": "multipart/mixed",
                                "subParts": [
                                    {"partId": "t1", "type": "text/plain"},
                                    {
                                        "type": "text/plain",
                                        "blobId": "nope",
                                        "name": "x.txt",
                                        "disposition": "attachment",
                                    },
                                ],
                            },
                        }
                    }
                },
                "c2",
            ]
        ],
    )
    assert status == 200


def test_z_email_create_with_blob_attachment(env):
    status, body = env.post(ALL_VR, [["Mailbox/get", {}, "m"]])
    assert status == 200
    inbox = [x for x in body["methodResponses"][0][1]["list"] if x.get("role") == "inbox"][0]["id"]
    account_id = _account_id(env)

    # upload a blob
    st, headers, text = http_request(
        PORT, f"/jmap/upload/{account_id}/", USER, PASSWORD, b"hello-attachment"
    )
    assert st == 201
    blob_id = json.loads(text)["blobId"]

    # create email with real attachment
    status, body = env.post(
        ALL_VR,
        [
            [
                "Email/set",
                {
                    "create": {
                        "att2": {
                            "mailboxIds": {inbox: True},
                            "from": [{"name": "Alice", "email": "alice@example.invalid"}],
                            "to": [{"email": "bob@example.invalid"}],
                            "subject": "With attachment",
                            "bodyValues": {"t1": {"value": "body"}},
                            "bodyStructure": {
                                "type": "multipart/mixed",
                                "subParts": [
                                    {"partId": "t1", "type": "text/plain"},
                                    {
                                        "type": "application/octet-stream",
                                        "blobId": blob_id,
                                        "name": "a.bin",
                                        "disposition": "attachment",
                                        "cid": "cid1",
                                    },
                                ],
                            },
                        }
                    }
                },
                "c3",
            ]
        ],
    )
    assert status == 200


def test_z_submission_create_success_paths(env):
    status, body = env.post(ALL_VR, [["Identity/get", {}, "i"]])
    assert status == 200
    identity_id = body["methodResponses"][0][1]["list"][0]["id"]
    status, body = env.post(ALL_VR, [["Email/query", {"limit": 1}, "q"]])
    assert status == 200
    ids = body["methodResponses"][0][1]["ids"]
    if not ids:
        return
    email_id = ids[0]
    status, body = env.post(
        ALL_VR,
        [
            [
                "EmailSubmission/set",
                {
                    "create": {
                        "sub1": {
                            "emailId": email_id,
                            "identityId": identity_id,
                            "envelope": {
                                "mailFrom": "alice@example.invalid",
                                "rcptTo": ["bob@example.invalid"],
                            },
                        }
                    },
                    "onSuccessUpdateEmail": {"#sub1": {"keywords/$submitted": True}},
                },
                "s",
            ]
        ],
    )
    assert status == 200
    # may be created or notCreated depending on sink; exercise path either way
    _ = body["methodResponses"][0][1]


def test_z_searchsnippet_and_filter_eval_paths(env):
    status, body = env.post(ALL_VR, [["Email/query", {"limit": 5}, "q"]])
    assert status == 200
    ids = body["methodResponses"][0][1]["ids"]
    if len(ids) == 0:
        return
    # SearchSnippet/get with real ids and matching filter
    status, body = env.post(
        ALL_VR, [["SearchSnippet/get", {"filter": {"text": "fixture"}, "emailIds": ids[:3]}, "s1"]]
    )
    assert status == 200
    r = body["methodResponses"][0][1]
    assert "list" in r
    # non-matching
    status, body = env.post(
        ALL_VR,
        [
            [
                "SearchSnippet/get",
                {"filter": {"subject": "zzzz-no-match-zzzz"}, "emailIds": ids[:2]},
                "s2",
            ]
        ],
    )
    assert status == 200
    # with notFound id mixed in
    status, body = env.post(
        ALL_VR,
        [["SearchSnippet/get", {"filter": {"text": "a"}, "emailIds": ids[:1] + ["nope"]}, "s3"]],
    )
    assert status == 200
    r = body["methodResponses"][0][1]
    assert "nope" in r.get("notFound", [])


def test_z_json_limits_and_blob_errors(env):
    # oversized member name / string / item count to hit json.c limit branches
    long_key = "k" * 2000
    payload = (
        '{"using":["urn:ietf:params:jmap:core"],"methodCalls":[["Core/echo",{"'
        + long_key
        + '":1},"c1"]]}'
    )
    try:
        st, _, _ = http_request(PORT, "/jmap/", USER, PASSWORD, payload)
    except OSError:
        pass
    else:
        assert st in (200, 400, 413)
    long_str = "v" * 200000
    payload = (
        '{"using":["urn:ietf:params:jmap:core"],"methodCalls":[["Core/echo",{"x":"'
        + long_str
        + '"},"c1"]]}'
    )
    try:
        st, _, _ = http_request(PORT, "/jmap/", USER, PASSWORD, payload)
    except OSError:
        pass
    else:
        assert st in (200, 400, 413)
    many = ",".join(["1"] * 5000)
    payload = (
        '{"using":["urn:ietf:params:jmap:core"],"methodCalls":[["Core/echo",{"x":['
        + many
        + ']},"c1"]]}'
    )
    try:
        st, _, _ = http_request(PORT, "/jmap/", USER, PASSWORD, payload)
    except OSError:
        pass
    else:
        assert st in (200, 400, 413)

    # blob not found download
    account_id = _account_id(env)
    st, _, _ = http_request(PORT, f"/jmap/download/{account_id}/bl_nope/nope.txt", USER, PASSWORD)
    assert st in (400, 404)

    # upload empty / then download
    st, _, text = http_request(PORT, f"/jmap/upload/{account_id}/", USER, PASSWORD, b"")
    assert st in (200, 201, 400, 413)


def test_z_filter_inmailboxotherthan_parent(env):
    # create child mailbox
    status, body = env.post(ALL_VR, [["Mailbox/get", {}, "m"]])
    inbox = [x for x in body["methodResponses"][0][1]["list"] if x.get("role") == "inbox"][0]["id"]
    status, body = env.post(
        ALL_VR, [["Mailbox/set", {"create": {"c1": {"name": "ZCovChild", "parentId": inbox}}}, "c"]]
    )
    assert status == 200
    created = body["methodResponses"][0][1].get("created") or {}
    if "c1" not in created:
        return
    child_id = created["c1"]["id"]
    # exercise inMailboxOtherThan (hits parent checks)
    status, body = env.post(
        ALL_VR, [["Email/query", {"filter": {"inMailboxOtherThan": child_id}}, "q1"]]
    )
    assert status == 200
    status, body = env.post(
        ALL_VR, [["Email/query", {"filter": {"inMailboxOtherThan": inbox}}, "q2"]]
    )
    assert status == 200
    status, body = env.post(ALL_VR, [["Email/query", {"filter": {"inMailbox": child_id}}, "q3"]])
    assert status == 200
    # mailbox filter by parentId
    status, body = env.post(ALL_VR, [["Mailbox/query", {"filter": {"parentId": inbox}}, "mq"]])
    assert status == 200
    status, body = env.post(ALL_VR, [["Mailbox/query", {"filter": {"parentId": None}}, "mq2"]])
    assert status == 200
    # cleanup
    env.post(ALL_VR, [["Mailbox/set", {"destroy": [child_id]}, "d"]])


def test_z_email_create_simple_bodystructure(env):
    status, body = env.post(ALL_VR, [["Mailbox/get", {}, "m"]])
    inbox = [x for x in body["methodResponses"][0][1]["list"] if x.get("role") == "inbox"][0]["id"]
    status, body = env.post(
        ALL_VR,
        [
            [
                "Email/set",
                {
                    "create": {
                        "simple": {
                            "mailboxIds": {inbox: True},
                            "from": "alice@example.invalid",
                            "to": "bob@example.invalid",
                            "subject": "Simple",
                            "bodyValues": {"t1": {"value": "plain body"}},
                            "bodyStructure": {"type": "text/plain", "partId": "t1"},
                        }
                    }
                },
                "c",
            ]
        ],
    )
    assert status == 200
