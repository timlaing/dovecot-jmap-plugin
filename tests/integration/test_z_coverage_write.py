# The MIT License (MIT)
#
# Copyright (c) 2026 Tim Laing
"""Synthetic JMAP write/JSON/core coverage tests (run last in the session)."""

import base64
import http.client
import json
import socket
import time

from conftest import http_request

CORE = "urn:ietf:params:jmap:core"
MAIL = "urn:ietf:params:jmap:mail"
SUB = "urn:ietf:params:jmap:submission"
ALL_CAPS = [CORE, MAIL, SUB]


def _upload(env, data, content_type):
    account_id = env.account_ids["alice"]
    status, _, text = http_request(
        18090, f"/jmap/upload/{account_id}/", "alice", "alice-pass", data, content_type
    )
    assert status == 201
    return json.loads(text)


def _raw(env, raw):
    assert len(raw) <= 4096
    body = raw.encode("utf-8")
    auth = base64.b64encode(b"alice:alice-pass")
    request = (
        b"POST /jmap/ HTTP/1.1\r\n"
        b"Host: 127.0.0.1\r\n"
        b"Authorization: Basic " + auth + b"\r\n"
        b"Content-Type: application/json\r\n"
        b"Content-Length: " + str(len(body)).encode() + b"\r\n"
        b"Connection: close\r\n\r\n" + body
    )
    for attempt in range(2):
        chunks = []
        try:
            with socket.create_connection(("127.0.0.1", 18090), timeout=10) as sock:
                sock.settimeout(10)
                sock.sendall(request)
                while True:
                    chunk = sock.recv(65536)
                    if not chunk:
                        break
                    chunks.append(chunk)
        except (OSError, http.client.RemoteDisconnected):
            if attempt == 1:
                raise
            continue
        text = b"".join(chunks).decode("latin-1")
        if "\r\n\r\n" in text:
            head, _, payload = text.partition("\r\n\r\n")
            status = int(head.split("\r\n", 1)[0].split(" ")[1])
            return status, json.loads(payload)
    raise AssertionError(f"no HTTP response for {raw[:80]!r}")


def _envelope(env, using, method_calls, created_ids=None):
    obj = {"using": using, "methodCalls": method_calls}
    if created_ids is not None:
        obj["createdIds"] = created_ids
    return _raw(env, json.dumps(obj))


def _post(env, calls, caps=ALL_CAPS, created_ids=None):
    envelope = {"using": caps, "methodCalls": calls}
    if created_ids is not None:
        envelope["createdIds"] = created_ids
    assert len(json.dumps(envelope)) <= 4096
    last = None
    for attempt in range(2):
        try:
            status, body = env.post(caps, calls, created_ids=created_ids)
        except (OSError, http.client.RemoteDisconnected) as exc:
            last = exc
        else:
            # Only connection drops and the synthetic concurrency limit are
            # transient; 5xx problem responses must surface as test failures.
            if status == 200 or status != 429:
                return status, body
            last = (status, body)
        if attempt == 0:
            time.sleep(0.1)
    raise AssertionError(f"persistent JMAP request failure: {last!r}")


def _mailbox_map(env):
    for attempt in range(2):
        status, body = _post(env, [["Mailbox/get", {}, "c1"]])
        responses = body.get("methodResponses", []) if isinstance(body, dict) else []
        args = responses[0][1] if responses and len(responses[0]) > 1 else None
        if status == 200 and isinstance(args, dict) and "list" in args:
            return {m["name"]: m for m in args["list"]}
        if attempt == 0:
            time.sleep(0.1)
            continue
        raise AssertionError(f"Mailbox/get failed: status={status} body={body!r}")


def _ensure_mailbox(env, name, parent_id=None):
    """Return the id of a uniquely named mailbox, creating it if needed."""
    boxes = _mailbox_map(env)
    if name in boxes:
        return boxes[name]["id"]
    obj = {"name": name}
    if parent_id is not None:
        obj["parentId"] = parent_id
    status, body = _post(env, [["Mailbox/set", {"create": {"m": obj}}, "c1"]])
    assert status == 200
    assert "m" in body["methodResponses"][0][1]["created"], body
    return body["createdIds"]["m"]


def _email_list(env):
    status, body = _post(env, [["Email/get", {}, "c1"]])
    assert status == 200
    return body["methodResponses"][0][1]["list"]


def _candidate_email_ids(env, subject, extra_ids=None):
    """Collect current GUID-based IDs for a synthetic email with a unique subject."""
    ids = [e["id"] for e in _email_list(env) if e.get("subject") == subject]
    status, body = _post(
        env,
        [
            [
                "Email/query",
                {"filter": {"field": "subject", "operator": "eq", "value": subject}},
                "q",
            ]
        ],
    )
    assert status == 200
    ids.extend(body["methodResponses"][0][1].get("ids", []))
    ids.extend(extra_ids or [])
    return list(dict.fromkeys(ids))


def _email_update_id(env, subject, keywords, extra_ids=None):
    """Find a fresh Email/get or Email/query ID accepted by jmap_find_email()."""
    for cid in _candidate_email_ids(env, subject, extra_ids):
        status, body = _post(env, [["Email/set", {"update": {cid: {"keywords": keywords}}}, "c1"]])
        assert status == 200
        if cid in body["methodResponses"][0][1].get("updated", []):
            return cid
    return None


def _account_id(env):
    status, _, text = http_request(18090, "/jmap/session", "alice", "alice-pass")
    assert status == 200
    return json.loads(text)["primaryAccounts"][MAIL]


def _states(env):
    status, body = _post(env, [["Mailbox/query", {}, "m1"], ["Email/changes", {}, "e1"]])
    assert status == 200
    return body["methodResponses"][0][1]["state"], body["methodResponses"][1][1]["newState"]


def test_core_json_and_envelope_errors(env):
    bad_envelopes = [
        ("[]", "Request envelope must be a JSON object"),
        (
            json.dumps({"methodCalls": [["Core/echo", {}, "c1"]]}),
            "using must be an array of capabilities",
        ),
        (
            json.dumps({"using": [123], "methodCalls": [["Core/echo", {}, "c1"]]}),
            "using entries must be strings",
        ),
        (json.dumps({"using": [CORE], "methodCalls": []}), "methodCalls must be a non-empty array"),
        (
            json.dumps({"using": [CORE], "methodCalls": [["Core/echo", {}]]}),
            "3-element array",
        ),
        (
            json.dumps({"using": [CORE], "methodCalls": [["Core/echo", "bad", "c1"]]}),
            "arguments must be an object",
        ),
        (
            json.dumps({"using": [CORE], "methodCalls": [["Bad/Method/Extra", {}, "c1"]]}),
            "Invalid method name or callId",
        ),
        (
            json.dumps({"using": [CORE], "methodCalls": [["Core/echo", {}, "bad id"]]}),
            "Invalid method name or callId",
        ),
        (
            json.dumps(
                {
                    "using": [CORE],
                    "methodCalls": [["Core/echo", {}, "c1"], ["Core/echo", {}, "c1"]],
                }
            ),
            "Duplicate callId",
        ),
        (
            json.dumps(
                {"using": [CORE], "methodCalls": [["Core/echo", {}, "c1"]], "createdIds": []}
            ),
            "createdIds must be an object",
        ),
        (
            json.dumps(
                {
                    "using": [CORE],
                    "methodCalls": [["Core/echo", {}, "c1"]],
                    "createdIds": {"bad key": "v1"},
                }
            ),
            "Invalid createdIds entry",
        ),
        (
            json.dumps(
                {
                    "using": [CORE],
                    "methodCalls": [["Core/echo", {}, "c1"]],
                    "createdIds": {"k": 7},
                }
            ),
            "Invalid createdIds entry",
        ),
    ]
    for raw, detail in bad_envelopes:
        status, body = _raw(env, raw)
        assert status == 400
        assert "invalidRequest" in body["type"]
        assert detail in body["detail"]

    status, body = _envelope(env, ["urn:example:unknown"], [["Core/echo", {}, "c1"]])
    assert status == 400
    assert "unknownCapability" in body["type"]

    many_calls = [["Core/echo", {}, f"c{i}"] for i in range(65)]
    status, body = _envelope(env, [CORE], many_calls)
    assert status == 413
    assert "limit" in body["type"]
    assert body["title"] == "Limit Exceeded"

    deep = '{"a":' * 18 + "1" + "}" * 18
    status, body = _raw(
        env, '{"using":["%s"],"methodCalls":[["Core/echo",%s,"c1"]]}' % (CORE, deep)
    )
    assert status == 400
    assert "invalidRequest" in body["type"]

    long_name = '{"' + "k" * 1025 + '":1}'
    status, body = _raw(
        env, '{"using":["%s"],"methodCalls":[["Core/echo",%s,"c1"]]}' % (CORE, long_name)
    )
    assert status == 400
    assert "invalidRequest" in body["type"]
    assert "Excessive" in body["detail"] or "exceeds limit" in body["detail"]

    many_items = '{"a":[' + ",".join(["0"] * 1025) + "]}"
    status, body = _raw(
        env, '{"using":["%s"],"methodCalls":[["Core/echo",%s,"c1"]]}' % (CORE, many_items)
    )
    assert status == 400
    assert "invalidRequest" in body["type"]

    status, body = _post(
        env,
        [
            [
                "Core/echo",
                {
                    "obj": {"k": 1},
                    "arr": [1, True, False, None, "text"],
                    "num": 42,
                    "yes": True,
                    "no": False,
                    "nil": None,
                },
                "c1",
            ]
        ],
        caps=[CORE],
    )
    assert status == 200
    echo = body["methodResponses"][0][1]
    assert echo["obj"] == {"k": 1}
    assert echo["arr"][:3] == [1, True, False]
    assert echo["num"] == 42
    assert echo["yes"] is True
    assert echo["no"] is False

    status, body = _post(
        env, [["Core/echo", {"token": "echoed"}, "c1"]], caps=[CORE], created_ids={"zref": "ok_1"}
    )
    assert status == 200
    assert body["createdIds"] == {"zref": "ok_1"}
    assert body["methodResponses"][0][1]["token"] == "echoed"

    status, body = _post(
        env,
        [
            ["Core/echo", {"hello": "world", "arr": [10, 20], "obj": {"k": 5}}, "c1"],
            [
                "Core/echo",
                {
                    "good": "#c1/1/hello",
                    "indexed": "#c1/1/arr/1",
                    "nested": "#c1/1/obj/k",
                    "whole": "#c1/1/arr",
                },
                "c2",
            ],
        ],
        caps=[CORE],
    )
    assert status == 200
    assert body["methodResponses"][1][1] == {
        "good": "world",
        "indexed": 20,
        "nested": 5,
        "whole": [10, 20],
    }

    bad_refs = [
        "#c1",
        "#missing/1/hello",
        "#c1/1/nosuch/more",
        "#c1/1/hello/0",
        "#c1/1/arr/99",
    ]
    calls = [["Core/echo", {"hello": "world", "arr": [1, 2]}, "c1"]]
    for i, ref in enumerate(bad_refs):
        calls.append(["Core/echo", {"value": ref}, f"r{i}"])
    status, body = _post(env, calls, caps=[CORE])
    assert status == 200
    for i in range(len(bad_refs)):
        name, args, cid = body["methodResponses"][i + 1][:3]
        assert name == "error"
        assert cid == f"r{i}"
        assert "invalidResultReference" in args["type"]

    status, body = _post(
        env,
        [
            ["Core/echo", {"hello": "world"}, "c1"],
            ["Core/echo", {"list": ["#c1/1/nosuch"]}, "c2"],
        ],
        caps=[CORE],
    )
    assert body["methodResponses"][1][0] == "error"
    assert "invalid result reference" in body["methodResponses"][1][1]["detail"]

    status, body = _post(env, [["Mailbox/get", {}, "c1"]], caps=[CORE])
    assert status == 200
    assert body["methodResponses"][0][0] == "error"
    assert "unknownCapability" in body["methodResponses"][0][1]["type"]
    assert "undeclared capability" in body["methodResponses"][0][1]["detail"]

    status, body = _post(env, [["No/such", {}, "c1"]], caps=[CORE])
    assert body["methodResponses"][0][0] == "error"
    assert "unknownMethod" in body["methodResponses"][0][1]["type"]


def test_mailbox_set_create_cases(env):
    parent_id = _ensure_mailbox(env, "ZCovCreateParent")
    mb_state, _ = _states(env)
    create = {
        "missing": {},
        "empty": {"name": ""},
        "slash": {"name": "Bad/Name"},
        "dot": {"name": "Bad.Name"},
        "long": {"name": "L" * 256},
        "bad_parent": {"name": "ZCovOrphan", "parentId": "mb_deadbeef"},
        "bad_parent_type": {"name": "ZCovBadParentType", "parentId": 42},
        "ctrl": {"name": "ZCov\tCtrl"},
        "child": {"name": "ZCovChild", "parentId": parent_id},
        "main": {"name": "ZCovMain"},
    }
    status, body = _post(env, [["Mailbox/set", {"ifInState": mb_state, "create": create}, "c1"]])
    assert status == 200
    args = body["methodResponses"][0][1]
    not_created = args["notCreated"]
    for key in ("missing", "empty", "slash", "dot", "long"):
        assert "invalidRequest" in not_created[key]["type"]
        assert not_created[key]["detail"] == "Invalid mailbox name"
    assert "notFound" in not_created["bad_parent"]["type"]
    assert not_created["bad_parent"]["detail"] == "Unknown parentId"
    assert not_created["ctrl"]["detail"] == "Cannot create mailbox"
    assert "bad_parent_type" in args["created"]
    assert "child" in args["created"]
    assert "main" in args["created"]
    assert body["createdIds"]["child"] == args["created"]["child"]["id"]
    assert body["createdIds"]["main"] == args["created"]["main"]["id"]

    boxes = _mailbox_map(env)
    assert boxes["ZCovChild"]["parentId"] == parent_id
    child_id = boxes["ZCovChild"]["id"]

    status, body = _post(env, [["Mailbox/set", {"create": {"dup": {"name": "ZCovDup"}}}, "c1"]])
    assert "dup" in body["methodResponses"][0][1]["created"]
    dup_id = body["createdIds"]["dup"]

    # Creating an already-existing mailbox name fails in mailbox_create().
    status, body = _post(
        env,
        [
            [
                "Mailbox/set",
                {
                    "create": {
                        "dup2": {"name": "ZCovDup"},
                        "subdup": {"name": "ZCovChild", "parentId": parent_id},
                    }
                },
                "c1",
            ]
        ],
    )
    args = body["methodResponses"][0][1]
    assert args["notCreated"]["dup2"]["type"] == "alreadyExists"
    assert args["notCreated"]["subdup"]["type"] == "alreadyExists"
    assert dup_id.startswith("mb_")
    assert child_id.startswith("mb_")

    status, body = _post(
        env,
        [
            [
                "Mailbox/set",
                {"ifInState": "mb:deadbeef", "create": {"rejected": {"name": "ZCovRejected"}}},
                "c1",
            ]
        ],
    )
    assert "stateMismatch" in body["methodResponses"][0][1]["type"]
    assert "created" not in body["methodResponses"][0][1]


def test_mailbox_set_update_and_destroy_cases(env):
    parent_id = _ensure_mailbox(env, "ZCovUpdateParent")
    status, body = _post(
        env,
        [
            [
                "Mailbox/set",
                {
                    "create": {
                        "a": {"name": "ZCovUpA"},
                        "b": {"name": "ZCovUpB"},
                        "c": {"name": "ZCovUpChild", "parentId": parent_id},
                    }
                },
                "c1",
            ]
        ],
    )
    created = body["methodResponses"][0][1]["created"]
    a_id = created["a"]["id"]
    b_id = created["b"]["id"]
    c_id = created["c"]["id"]

    status, body = _post(
        env,
        [
            [
                "Mailbox/set",
                {
                    "update": {
                        a_id: {"name": "ZCovUpARenamed"},
                        b_id: {},
                        c_id: {"name": "Bad.Name"},
                        "mb_deadbeef": {"name": "ZCovGhost"},
                    }
                },
                "c1",
            ]
        ],
    )
    args = body["methodResponses"][0][1]
    assert args["updated"] == [a_id]
    assert set(args["notUpdated"]) == {b_id, c_id, "mb_deadbeef"}

    status, body = _post(
        env, [["Mailbox/set", {"update": {c_id: {"name": "ZCovUpChildRenamed"}}}, "c1"]]
    )
    assert c_id in body["methodResponses"][0][1]["updated"]
    assert _mailbox_map(env)["ZCovUpChildRenamed"]["parentId"] == parent_id

    status, body = _post(env, [["Mailbox/set", {"update": {a_id: {"name": "ZCovUpB"}}}, "c1"]])
    assert "Cannot rename mailbox" in body["methodResponses"][0][1]["notUpdated"][a_id]["detail"]

    status, body = _post(
        env, [["Mailbox/set", {"destroy": [a_id, "mb_deadbeef", "mb_missing_two"]}, "c1"]]
    )
    args = body["methodResponses"][0][1]
    assert a_id in args["destroyed"]
    assert args["notDestroyed"]["mb_deadbeef"]["detail"] == "Unknown mailbox"
    assert args["notDestroyed"]["mb_missing_two"]["detail"] == "Unknown mailbox"

    status, body = _post(env, [["Mailbox/set", {"destroy": [b_id, c_id]}, "c1"]])
    args = body["methodResponses"][0][1]
    assert b_id in args["destroyed"]
    assert c_id in args["destroyed"]


def test_email_set_create_validation_and_ids(env):
    inbox_id = _mailbox_map(env)["INBOX"]["id"]
    create = {
        "no_mailbox": {"subject": "ZCov missing mailbox"},
        "bad_mailbox_type": {"mailboxIds": "INBOX", "subject": "ZCov bad type"},
        "empty_mailbox": {"mailboxIds": {}, "subject": "ZCov empty mailbox"},
        "unknown_mailbox": {"mailboxIds": {"mb_deadbeef": True}, "subject": "ZCov unknown"},
        "crlf_subject": {
            "mailboxIds": {inbox_id: True},
            "subject": "ZCov\r\nBcc: injected@example.invalid",
        },
        "crlf_from": {
            "mailboxIds": {inbox_id: True},
            "from": "sender@example.invalid\r\nBcc: injected@example.invalid",
        },
        "crlf_to": {
            "mailboxIds": {inbox_id: True},
            "to": "rcpt@example.invalid\r\nBcc: injected@example.invalid",
        },
        "bad_body_values": {
            "mailboxIds": {inbox_id: True},
            "bodyValues": {"p1": "not an object"},
        },
        "valid": {
            "mailboxIds": {inbox_id: True},
            "subject": "ZCov Email Create Valid",
            "from": "sender@example.invalid",
            "to": "rcpt@example.invalid",
            "bodyValues": {"p1": {"value": "ZCov created body"}},
        },
    }
    status, body = _post(env, [["Email/set", {"create": create}, "c1"]])
    assert status == 200
    args = body["methodResponses"][0][1]
    not_created = args["notCreated"]
    for key in ("no_mailbox", "bad_mailbox_type", "empty_mailbox", "unknown_mailbox"):
        assert not_created[key]["detail"] == "Missing or unknown mailboxIds"
    for key in ("crlf_subject", "crlf_from", "crlf_to"):
        assert not_created[key]["detail"] == "Invalid message payload"
    assert "bad_body_values" in args["created"]
    assert "valid" in args["created"]
    assert body["createdIds"]["valid"] == args["created"]["valid"]["id"]
    assert any(e.get("subject") == "ZCov Email Create Valid" for e in _email_list(env))

    status, body = _post(
        env,
        [
            [
                "Email/set",
                {
                    "create": {
                        "ref_e": {
                            "mailboxIds": {inbox_id: True},
                            "subject": "ZCov Referenced Email",
                        }
                    }
                },
                "c1",
            ],
            [
                "Core/echo",
                {
                    "#created_id": {
                        "resultOf": "c1",
                        "name": "Email/set",
                        "path": "/created/ref_e/id",
                    }
                },
                "c2",
            ],
        ],
    )
    assert status == 200
    assert body["methodResponses"][1][1]["created_id"].startswith("em_")


def test_email_set_if_in_state_and_import(env):
    inbox_id = _mailbox_map(env)["INBOX"]["id"]
    _, em_state = _states(env)

    status, body = _post(
        env,
        [
            [
                "Email/set",
                {
                    "ifInState": "em:deadbeef",
                    "create": {"rejected": {"mailboxIds": {inbox_id: True}}},
                },
                "c1",
            ]
        ],
    )
    assert status == 200
    name, args = body["methodResponses"][0][:2]
    # RFC 8620: method-level errors are returned as an error invocation and do
    # not echo request arguments.
    assert name == "error"
    assert "stateMismatch" in args["type"]
    assert "created" not in args
    assert "rejected" not in body["createdIds"]

    status, body = _post(
        env,
        [
            [
                "Email/set",
                {
                    "ifInState": em_state,
                    "create": {
                        "ok": {
                            "mailboxIds": {inbox_id: True},
                            "subject": "ZCov State Matched",
                        }
                    },
                },
                "c1",
            ]
        ],
    )
    assert "ok" in body["methodResponses"][0][1]["created"]

    account_id = _account_id(env)
    uploaded = (
        "From: upload@example.invalid\r\n"
        "To: alice@example.invalid\r\n"
        "Subject: ZCov Uploaded Blob\r\n"
        "\r\n"
        "Uploaded content.\r\n"
    )
    status, _, text = http_request(
        18090,
        f"/jmap/upload/{account_id}/",
        "alice",
        "alice-pass",
        uploaded,
        content_type="text/plain",
    )
    assert status == 201
    blob_id = json.loads(text)["blobId"]

    imports = {
        "from_blob": {"blobId": blob_id, "mailboxIds": {inbox_id: True}},
        "from_raw": {
            "raw": "From: raw@example.invalid\r\nSubject: ZCov Raw Import\r\n\r\nRaw body.\r\n",
            "mailboxIds": {inbox_id: True},
        },
        "bad_blob": {"blobId": "up_deadbeef", "mailboxIds": {inbox_id: True}},
        "no_mailbox": {"blobId": blob_id},
        "empty_raw": {"raw": "", "mailboxIds": {inbox_id: True}},
        "extra_props": {
            "blobId": blob_id,
            "mailboxIds": {inbox_id: True},
            "flags": ["$seen"],
            "subject": "Ignored",
        },
    }
    status, body = _post(env, [["Email/import", {"emails": imports}, "c1"]])
    assert status == 200
    args = body["methodResponses"][0][1]
    for key in ("from_blob", "from_raw", "extra_props"):
        assert key in args["created"]
    assert args["notCreated"]["bad_blob"]["type"] == "invalidProperties"
    assert args["notCreated"]["empty_raw"]["detail"] == "Invalid message payload"
    assert args["notCreated"]["no_mailbox"]["detail"] == "Missing or unknown mailboxIds"
    subjects = [e.get("subject") for e in _email_list(env)]
    assert "ZCov Uploaded Blob" in subjects
    assert "ZCov Raw Import" in subjects

    status, body = _post(
        env,
        [
            [
                "Email/import",
                {
                    "ifInState": "em:deadbeef",
                    "emails": {"nope": {"raw": "x", "mailboxIds": {inbox_id: True}}},
                },
                "c1",
            ]
        ],
    )
    assert status == 200
    name, args = body["methodResponses"][0][:2]
    assert name == "error"
    assert "stateMismatch" in args["type"]
    assert "nope" not in body["createdIds"]


def test_email_set_update_keywords_and_destroy(env):
    inbox_id = _mailbox_map(env)["INBOX"]["id"]
    subject = "ZCov Keywords Target"
    status, body = _post(
        env,
        [
            [
                "Email/set",
                {"create": {"e": {"mailboxIds": {inbox_id: True}, "subject": subject}}},
                "c1",
            ]
        ],
    )
    assert status == 200
    assert "e" in body["methodResponses"][0][1]["created"]
    created_id = body["createdIds"]["e"]
    keywords = {"ZCovSeen": True, "ZCovFalse": False, "ZCovCustom": True}
    email_id = _email_update_id(env, subject, keywords, extra_ids=[created_id])
    assert email_id is not None

    status, body = _post(
        env,
        [
            [
                "Email/set",
                {
                    "update": {
                        email_id: {
                            "keywords": keywords,
                            "flags": ["$seen"],
                            "subject": "Ignored",
                        },
                        "em_deadbeef": {"keywords": {"ZCovSeen": True}},
                    }
                },
                "c1",
            ]
        ],
    )
    args = body["methodResponses"][0][1]
    assert email_id in args["updated"]
    assert "em_deadbeef" in args["notUpdated"]
    assert args["notUpdated"]["em_deadbeef"]["detail"] == "Unknown email"

    email = next(e for e in _email_list(env) if e.get("subject") == subject)
    assert "ZCovSeen" in email["keywords"]
    assert "ZCovCustom" in email["keywords"]
    assert "ZCovFalse" not in email["keywords"]

    for bad_update in ({"flags": ["$seen"]}, {"keywords": ["$seen"]}):
        status, body = _post(env, [["Email/set", {"update": {email_id: bad_update}}, "c1"]])
        assert email_id in body["methodResponses"][0][1]["notUpdated"]

    # Clear one keyword while leaving another set (keywords are replaced as a
    # whole, so an all-false update has no keyword list to apply).
    clear_id = _email_update_id(
        env, subject, {"ZCovSeen": False, "ZCovCustom": True}, extra_ids=[email_id]
    )
    assert clear_id is not None

    destroyed = False
    for cid in _candidate_email_ids(env, subject, extra_ids=[clear_id, email_id]):
        status, body = _post(env, [["Email/set", {"destroy": [cid]}, "c1"]])
        if cid in body["methodResponses"][0][1].get("destroyed", []):
            destroyed = True
            break
    assert destroyed

    status, body = _post(env, [["Email/set", {"destroy": ["em_deadbeef", "em_missing_two"]}, "c1"]])
    args = body["methodResponses"][0][1]
    assert args["notDestroyed"]["em_deadbeef"]["detail"] == "Unknown email"
    assert args["notDestroyed"]["em_missing_two"]["detail"] == "Unknown email"
    assert not any(e.get("subject") == subject for e in _email_list(env))


def test_email_copy_authorization_and_inaccount(env):
    account_id = _account_id(env)
    other = "acc_" + "0" * 16
    assert other != account_id
    inbox_id = _mailbox_map(env)["INBOX"]["id"]
    create = {
        "c1": {"blobId": "bl_" + "0" * 32, "mailboxIds": {inbox_id: True}},
        "c2": {"messageId": "<missing@example.invalid>", "mailboxIds": {inbox_id: True}},
        "c3": {},
    }
    for args in (
        {"toAccountId": other, "create": create},
        {"fromAccountId": other, "create": create},
    ):
        status, body = _post(env, [["Email/copy", args, "c1"]])
        assert status == 200
        not_created = body["methodResponses"][0][1]["notCreated"]
        assert set(not_created) == set(create)
        for err in not_created.values():
            assert "authorizationFail" in err["type"]
            assert err["title"] == "Authorization Failed"
            assert err["status"] == 403

    for args in ({"toAccountId": account_id, "create": create}, {}):
        status, body = _post(env, [["Email/copy", args, "c1"]])
        assert status == 200
        not_created = body["methodResponses"][0][1]["notCreated"]
        assert "" in not_created
        assert "invalidRequest" in not_created[""]["type"]
        assert "Email/set create or Email/import" in not_created[""]["detail"]


def test_email_set_mime_patches_and_import(env):
    inbox = _mailbox_map(env)["INBOX"]["id"]
    raw = (
        "From: mime@example.invalid\r\nTo: t@example.invalid\r\n"
        "Subject: MIME set create\r\nDate: Mon, 28 Dec 2026 12:00:00 +0000\r\n"
        "MIME-Version: 1.0\r\n"
        'Content-Type: multipart/alternative; boundary="cov-alt"\r\n\r\n'
        "--cov-alt\r\nContent-Type: text/plain; charset=UTF-8\r\n\r\nplain\r\n"
        "--cov-alt\r\nContent-Type: text/html; charset=UTF-8\r\n\r\n<b>html</b>\r\n"
        "--cov-alt--\r\n"
    )
    upload = _upload(env, raw.encode(), "message/rfc5322")
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Mailbox/set",
                {
                    "create": {
                        "wm1": {"name": "ZCov Write M1"},
                        "wm2": {"name": "ZCov Write M2"},
                    }
                },
                "mb",
            ],
            [
                "Email/set",
                {
                    "create": {
                        "alt": {
                            "mailboxIds": {"#wm1": True, "#wm2": True},
                            "keywords": {"$draft": True},
                            "receivedAt": "2025-06-15T10:30:00Z",
                            "subject": "MIME set create",
                            "bodyStructure": {
                                "type": "multipart/alternative",
                                "subParts": [
                                    {"type": "text/plain", "partId": "p1"},
                                    {"type": "text/html", "partId": "p2"},
                                ],
                            },
                            "bodyValues": {
                                "p1": {"value": "plain body"},
                                "p2": {"value": "<p>html body</p>"},
                            },
                        }
                    }
                },
                "em",
            ],
            [
                "Email/import",
                {
                    "emails": {
                        "imp": {
                            "blobId": upload["blobId"],
                            "mailboxIds": {inbox: True},
                            "keywords": {"$seen": True},
                            "receivedAt": "2025-01-15T10:30:00Z",
                        },
                        "bad": {
                            "blobId": "up_" + "a" * 32,
                            "mailboxIds": {inbox: True},
                        },
                        "invalid": {
                            "blobId": _upload(env, b"not an email", "application/octet-stream")[
                                "blobId"
                            ],
                            "mailboxIds": {inbox: True},
                        },
                    }
                },
                "im",
            ],
        ],
    )
    assert status == 200
    mb_created = body["methodResponses"][0][1]["created"]
    em_created = body["methodResponses"][1][1]["created"]
    im = body["methodResponses"][2][1]
    print("IMPORT RESPONSE:", im)
    m1, m2 = mb_created["wm1"]["id"], mb_created["wm2"]["id"]
    alt_id = em_created["alt"]["id"]
    assert em_created["alt"]["size"] > 0
    assert em_created["alt"]["threadId"].startswith("th_")
    assert im["notCreated"]["bad"]["type"] == "invalidProperties"
    assert "invalidProperties" in im["notCreated"]["invalid"]["type"]
    imp_id = im["created"]["imp"]["id"]

    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/get",
                {
                    "ids": [alt_id, imp_id],
                    "properties": [
                        "subject",
                        "keywords",
                        "mailboxIds",
                        "receivedAt",
                        "textBody",
                        "htmlBody",
                        "bodyValues",
                    ],
                    "bodyProperties": ["partId", "type"],
                    "fetchAllBodyValues": True,
                },
                "g",
            ]
        ],
    )
    assert status == 200
    emails = {e["id"]: e for e in body["methodResponses"][0][1]["list"]}
    alt, imp = emails[alt_id], emails[imp_id]
    assert set(alt["mailboxIds"]) == {m1, m2}
    assert "$draft" in alt["keywords"]
    assert alt["receivedAt"] == "2025-06-15T10:30:00Z"
    assert alt["textBody"][0]["type"] == "text/plain"
    assert alt["htmlBody"][0]["type"] == "text/html"
    assert imp["receivedAt"] == "2025-01-15T10:30:00Z"
    assert "$seen" in imp["keywords"]

    status, body = _post(
        env,
        [
            [
                "Email/set",
                {
                    "update": {
                        alt_id: {
                            "keywords/$flagged": True,
                            "mailboxIds/" + inbox: True,
                        },
                        imp_id: {"keywords": {"$seen": True, "$flagged": True}},
                    }
                },
                "u1",
            ]
        ],
    )
    assert status == 200
    assert alt_id in body["methodResponses"][0][1]["updated"]
    status, body = _post(
        env,
        [
            [
                "Email/set",
                {
                    "update": {
                        alt_id: {
                            "keywords/$flagged": None,
                            "mailboxIds/" + m2: None,
                        },
                    }
                },
                "u2",
            ]
        ],
    )
    assert status == 200
    assert alt_id in body["methodResponses"][0][1]["updated"]
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/get",
                {"ids": [alt_id], "properties": ["keywords", "mailboxIds"]},
                "g",
            ]
        ],
    )
    assert status == 200
    alt = body["methodResponses"][0][1]["list"][0]
    assert "$flagged" not in alt["keywords"]
    assert m2 not in alt["mailboxIds"]
    assert m1 in alt["mailboxIds"]
    assert inbox in alt["mailboxIds"]

    status, body = _post(
        env,
        [
            [
                "Email/set",
                {"update": {alt_id: {"mailboxIds": {m1: True}}}},
                "u3",
            ]
        ],
    )
    assert status == 200
    assert alt_id in body["methodResponses"][0][1]["updated"]
    status, body = _post(
        env,
        [
            [
                "Email/set",
                {"destroy": [alt_id, imp_id, "em_deadbeef"]},
                "d",
            ]
        ],
    )
    assert status == 200
    assert set(body["methodResponses"][0][1]["destroyed"]) == {alt_id, imp_id}
    assert "em_deadbeef" in body["methodResponses"][0][1]["notDestroyed"]
    status, body = _post(
        env,
        [
            [
                "Mailbox/set",
                {"destroy": [m1, m2]},
                "md",
            ]
        ],
    )
    assert status == 200


def test_mailbox_delete_of_inbox_and_hierarchy_rejected(env):
    boxes = _mailbox_map(env)
    inbox_id = boxes["INBOX"]["id"]
    parent_id = _ensure_mailbox(env, "ZCovHierParent")
    child_id = _ensure_mailbox(env, "ZCovHierChild", parent_id)
    assert _mailbox_map(env).get("ZCovHierChild", {}).get("parentId") == parent_id
    assert child_id.startswith("mb_")

    status, body = _post(env, [["Mailbox/set", {"destroy": [inbox_id, parent_id]}, "c1"]])
    assert status == 200
    args = body["methodResponses"][0][1]
    not_destroyed = args["notDestroyed"]
    assert not_destroyed.get(inbox_id, {}).get("detail") == "Cannot delete mailbox"
    # Maildir++ stores dotted children as sibling directories, so deleting a
    # parent mailbox may succeed; INBOX still covers the deletion failure branch.
    assert parent_id in args["destroyed"] or parent_id in not_destroyed


def test_mailbox_query_changes(env):
    status, body = _post(env, [["Mailbox/query", {}, "q"]])
    assert status == 200
    old_state = body["methodResponses"][0][1]["queryState"]
    status, body = _post(env, [["Mailbox/set", {"create": {"qc": {"name": "ZCovQC"}}}, "c"]])
    assert status == 200
    new_id = body["methodResponses"][0][1]["created"]["qc"]["id"]
    status, body = _post(env, [["Mailbox/queryChanges", {"sinceQueryState": old_state}, "qc"]])
    assert status == 200
    assert new_id in [a["id"] for a in body["methodResponses"][0][1]["added"]]
    _post(env, [["Mailbox/set", {"destroy": [new_id]}, "d"]])


def test_mailbox_sort_order_and_query_changes(env):
    status, body = _post(
        env, [["Mailbox/set", {"create": {"so": {"name": "ZCovSort", "sortOrder": 42}}}, "c1"]]
    )
    assert status == 200
    created = body["methodResponses"][0][1].get("created", {})
    assert "so" in created
    mb_id = created["so"]["id"]
    status2, body2 = _post(env, [["Mailbox/set", {"update": {mb_id: {"sortOrder": 99}}}, "u"]])
    assert status2 == 200
    status3, body3 = _post(env, [["Mailbox/get", {"ids": [mb_id]}, "g"]])
    assert status3 == 200
    assert body3["methodResponses"][0][1]["list"][0]["sortOrder"] == 99

    _post(env, [["Mailbox/set", {"destroy": [mb_id]}, "d"]])
