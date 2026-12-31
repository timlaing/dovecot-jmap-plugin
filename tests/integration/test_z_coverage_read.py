# The MIT License (MIT)
#
# Copyright (c) 2026 Tim Laing
"""Synthetic coverage tests for JMAP read methods and filters (container-only)."""

import json

from conftest import http_request

CORE = "urn:ietf:params:jmap:core"
MAIL = "urn:ietf:params:jmap:mail"
SUB = "urn:ietf:params:jmap:submission"
ALL_CAPS = [CORE, MAIL, SUB]


def _inbox_id(env):
    status, body = env.post(ALL_CAPS, [["Mailbox/get", {}, "m"]])
    assert status == 200
    return next(m["id"] for m in body["methodResponses"][0][1]["list"] if m["name"] == "INBOX")


def _mailbox_state(env):
    status, body = env.post(ALL_CAPS, [["Mailbox/query", {}, "q"]])
    assert status == 200
    return body["methodResponses"][0][1]["state"]


def _email_state(env):
    status, body = env.post(ALL_CAPS, [["Email/query", {}, "q"]])
    assert status == 200
    return body["methodResponses"][0][1]["state"]


def _email_ids(env, subject):
    """Real email IDs as computed by jmap_email_list (createdIds may differ)."""
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/query",
                {"filter": {"field": "subject", "operator": "eq", "value": subject}},
                "q",
            ]
        ],
    )
    assert status == 200
    return body["methodResponses"][0][1]["ids"]


def test_z_mailbox_get_ids_not_found_and_references(env):
    status, body = env.post(
        ALL_CAPS,
        [
            ["Mailbox/get", {"ids": "not-an-array"}, "a"],
            ["Mailbox/get", {"ids": ["mb_missing_identifier", "mb_other_missing"]}, "b"],
            ["Mailbox/get", {"ids": []}, "c"],
            ["Mailbox/get", {"ids": [123, {}, None]}, "d"],
        ],
    )
    assert status == 200
    responses = body["methodResponses"]
    assert len(responses) == 4
    assert responses[0][0] == "error"
    assert "invalidArguments" in responses[0][1]["type"]
    assert responses[0][2] == "a"
    assert "mb_missing_identifier" in responses[1][1]["notFound"]
    assert "mb_other_missing" in responses[1][1]["notFound"]
    assert isinstance(responses[1][1]["list"], list)
    # RFC 8621: an empty ids array selects no objects.
    assert responses[2][1]["list"] == []
    assert responses[2][1]["notFound"] == []
    assert responses[3][0] == "error"
    assert "invalidArguments" in responses[3][1]["type"]

    status, body = env.post(
        ALL_CAPS,
        [
            ["Mailbox/query", {}, "q"],
            ["Mailbox/get", {"ids": "#q/1/ids"}, "g"],
            ["Mailbox/get", {"ids": "#q/1/ids/0"}, "badref"],
            ["Mailbox/changes", {"sinceState": "#q/1/state"}, "ch"],
        ],
    )
    assert status == 200
    q, g, badref, ch = body["methodResponses"]
    assert q[0] == "Mailbox/query"
    assert sorted(m["id"] for m in g[1]["list"]) == sorted(q[1]["ids"])
    assert g[1]["notFound"] == []
    assert badref[0] == "error"
    assert "invalidArguments" in badref[1]["type"] or "invalidResultReference" in badref[1]["type"]
    assert ch[1]["oldState"] == q[1]["state"]
    assert ch[1]["hasMoreChanges"] is False
    assert ch[1]["created"] == []


def test_z_email_and_thread_get_shapes(env):
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/get",
                {
                    "ids": ["em_missing", "em_missing_too"],
                    "properties": ["id", "subject"],
                    "bodyProperties": ["value"],
                    "fetchAllBodyValues": True,
                    "maxBodyValueBytes": 16,
                },
                "e",
            ],
            ["Email/get", {}, "real"],
            ["Thread/get", {"ids": ["th_missing", "th_missing_too"]}, "t"],
            ["Thread/changes", {}, "tc1"],
            ["Thread/changes", {"sinceState": "th:deadbeefdeadbeef", "maxChanges": 1}, "tc2"],
            ["Thread/changes", {"sinceState": 42}, "tc3"],
        ],
    )
    assert status == 200
    e, real, t, tc1, tc2, tc3 = body["methodResponses"]
    assert e[0] == "Email/get"
    assert isinstance(e[1]["list"], list)
    assert isinstance(e[1]["notFound"], list)
    assert len(e[1]["list"]) == 0
    assert set(e[1]["notFound"]) == {"em_missing", "em_missing_too"}
    assert real[0] == "Email/get"
    assert len(real[1]["list"]) >= 1
    email = real[1]["list"][0]
    for key in ("id", "blobId", "threadId", "size", "receivedAt", "headers"):
        assert key in email
    assert "bodyStructure" in email
    assert "bodyValues" in email
    assert "keywords" in email
    assert "mailboxIds" in email
    assert "hasAttachment" in email
    assert t[0] == "Thread/get"
    assert isinstance(t[1]["list"], list)
    assert isinstance(t[1]["notFound"], list)
    assert all("emailIds" in thread for thread in t[1]["list"])
    assert tc1[1]["hasMoreChanges"] is False
    assert "cannotCalculateChanges" in tc2[1]["type"]
    assert tc3[1]["hasMoreChanges"] is False


def test_z_mailbox_changes_with_valid_since_state(env):
    state = _mailbox_state(env)
    status, body = env.post(
        ALL_CAPS,
        [
            ["Mailbox/changes", {"sinceState": "mb:deadbeefdeadbeef"}, "bad"],
            ["Mailbox/changes", {"sinceState": 123, "maxChanges": "x"}, "wrong"],
            ["Mailbox/changes", {"sinceState": None, "maxChanges": -1}, "null"],
        ],
    )
    assert status == 200
    assert "cannotCalculateChanges" in body["methodResponses"][0][1]["type"]
    assert body["methodResponses"][1][1]["oldState"] == body["methodResponses"][1][1]["newState"]
    assert body["methodResponses"][2][1]["hasMoreChanges"] is False

    status, body = env.post(
        ALL_CAPS, [["Mailbox/set", {"create": {"m1": {"name": "CoverageChanges"}}}, "s"]]
    )
    assert status == 200
    created_id = body["createdIds"]["m1"]

    status, body = env.post(
        ALL_CAPS,
        [
            ["Mailbox/changes", {"sinceState": state, "maxChanges": 1}, "c1"],
            ["Mailbox/changes", {"sinceState": ""}, "c2"],
            ["Mailbox/changes", {"sinceState": state, "maxChanges": 0}, "c3"],
        ],
    )
    assert status == 200
    c1, c2, c3 = body["methodResponses"]
    assert c1[1]["oldState"] == state
    assert c1[1]["newState"] != state
    assert created_id in c1[1]["created"] or c1[1]["hasMoreChanges"] is True
    assert isinstance(c1[1]["hasMoreChanges"], bool)
    assert "cannotCalculateChanges" in c2[1]["type"]
    assert "hasMoreChanges" in c3[1]

    status, body = env.post(ALL_CAPS, [["Mailbox/set", {"destroy": [created_id]}, "d"]])
    assert status == 200
    assert created_id in body["methodResponses"][0][1]["destroyed"]


def test_z_mailbox_query_invalid_filters(env):
    cond = {"field": "name", "operator": "eq", "value": "INBOX"}
    bad_filters = [
        "string-filter",
        ["array"],
        42,
        True,
        {"field": "unknownField", "operator": "eq", "value": "x"},
        {"field": "name", "operator": "eq", "value": 5},
        {"field": "name", "operator": 8, "value": "INBOX"},
        {"field": 5, "operator": "eq", "value": "INBOX"},
        {"field": "name", "operator": "eq", "value": "a\r\nb"},
        {"field": "name", "operator": "eq", "value": "x" * 1100},
        {"conditions": [cond]},
        {"operator": "and", "conditions": cond},
        {"operator": "and", "conditions": [cond]},
        {"operator": "or", "conditions": [cond]},
        {"operator": "xor", "conditions": [cond, cond]},
        {"operator": "not", "conditions": [cond, cond]},
        {"operator": "not", "conditions": [{"operator": "xor", "conditions": [cond, cond]}]},
        {
            "operator": "and",
            "conditions": [
                {"operator": "or", "conditions": [cond, {"field": "name", "operator": "eq"}]},
                cond,
            ],
        },
    ]
    calls = [["Mailbox/query", {"filter": f}, f"f{i}"] for i, f in enumerate(bad_filters)]
    status, body = env.post(ALL_CAPS, calls)
    assert status == 200
    responses = body["methodResponses"]
    assert len(responses) == len(bad_filters)
    for i, resp in enumerate(responses):
        assert "invalidRequest" in resp[1]["type"], (i, resp)
        assert resp[2] == f"f{i}"


def test_z_mailbox_query_all_filter_fields_and_operators(env):
    filters = [
        {"field": "name", "operator": "contains", "value": "IN"},
        {"field": "name", "operator": "notContains", "value": "zzz"},
        {"field": "name", "operator": "eq", "value": "INBOX"},
        {"field": "name", "operator": "ne", "value": "zzz"},
        {"field": "name", "operator": "gt", "value": "A"},
        {"field": "name", "operator": "ge", "value": "A"},
        {"field": "name", "operator": "lt", "value": "zzz"},
        {"field": "name", "operator": "le", "value": "zzz"},
        {"field": "name", "operator": "unknownOp", "value": "INBOX"},
        {"field": "role", "operator": "eq", "value": "inbox"},
        {"field": "role", "operator": "eq", "value": ""},
        {"field": "parentId", "operator": "ne", "value": "zzz"},
        {"field": "parentId", "operator": "eq", "value": ""},
        {"field": "isSubscribed", "operator": "eq", "value": "true"},
        {"field": "isSubscribed", "operator": "eq", "value": "false"},
        {"field": "totalEmails", "operator": "eq", "value": "0"},
        {"field": "totalEmails", "operator": "ne", "value": "999"},
        {"field": "totalEmails", "operator": "gt", "value": "0"},
        {"field": "totalEmails", "operator": "ge", "value": "0"},
        {"field": "totalEmails", "operator": "lt", "value": "999"},
        {"field": "totalEmails", "operator": "le", "value": "999"},
        {"field": "unreadEmails", "operator": "ge", "value": "0"},
        {"field": "totalThreads", "operator": "le", "value": "999"},
        {"field": "unreadThreads", "operator": "gt", "value": "0"},
        {"field": "sortOrder", "operator": "ge", "value": "0"},
        {"field": "subject", "operator": "eq", "value": "Synthetic"},
        {
            "operator": "and",
            "conditions": [
                {"field": "name", "operator": "eq", "value": "INBOX"},
                {"field": "totalEmails", "operator": "ge", "value": "0"},
            ],
        },
        {
            "operator": "or",
            "conditions": [
                {"field": "name", "operator": "eq", "value": "INBOX"},
                {"field": "name", "operator": "eq", "value": "NoSuchMailbox"},
            ],
        },
        {
            "operator": "not",
            "conditions": [{"field": "name", "operator": "eq", "value": "INBOX"}],
        },
    ]
    calls = [["Mailbox/query", {"filter": f}, f"m{i}"] for i, f in enumerate(filters)]
    status, body = env.post(ALL_CAPS, calls)
    assert status == 200
    responses = body["methodResponses"]
    assert len(responses) == len(filters)
    for resp in responses:
        assert "state" in resp[1], resp
        assert "ids" in resp[1], resp
    assert responses[0][1]["total"] >= 1
    assert responses[9][1]["total"] >= 1
    assert responses[25][1]["total"] == 0


def test_z_mailbox_query_pagination_and_anchor(env):
    status, body = env.post(ALL_CAPS, [["Mailbox/query", {"limit": 1}, "first"]])
    assert status == 200
    first_id = body["methodResponses"][0][1]["ids"][0]

    status, body = env.post(
        ALL_CAPS,
        [
            ["Mailbox/query", {"position": 0, "limit": 1}, "p0"],
            ["Mailbox/query", {"position": 1, "limit": 1}, "p1"],
            ["Mailbox/query", {"position": -1, "limit": 2}, "pneg"],
            ["Mailbox/query", {"position": -100, "limit": 999}, "pnegbig"],
            ["Mailbox/query", {"position": 2000000, "limit": 300}, "pout"],
            ["Mailbox/query", {"position": -2000000, "limit": -5}, "poutneg"],
            ["Mailbox/query", {"position": "bad", "limit": "bad", "anchor": 5}, "ptype"],
            ["Mailbox/query", {"anchor": first_id, "position": 99, "limit": 1}, "pfound"],
            ["Mailbox/query", {"anchor": "mb_unknown_anchor", "limit": 0}, "pmiss"],
            [
                "Mailbox/query",
                {"sort": [{"property": "name", "isAscending": True}], "position": -2},
                "psort",
            ],
        ],
    )
    assert status == 200
    p0, p1, pneg, pnegbig, pout, poutneg, ptype, pfound, pmiss, psort = body["methodResponses"]
    expected = p0[1]["ids"]
    assert expected == [first_id]
    total = p0[1]["total"]
    assert p1[1]["ids"] == pnegbig[1]["ids"][1:2]
    assert pneg[1]["ids"] == pnegbig[1]["ids"][-1:]
    assert pnegbig[1]["total"] == total
    assert pout[1]["ids"] == []
    assert poutneg[1]["total"] == total
    assert ptype[1]["total"] == total
    assert pfound[1]["ids"] == [first_id]
    assert pmiss[0] == "error"
    assert "anchorNotFound" in pmiss[1]["type"]
    assert psort[1]["total"] == total


def test_z_mailbox_query_changes_branches(env):
    state = _mailbox_state(env)
    status, body = env.post(
        ALL_CAPS,
        [
            ["Mailbox/queryChanges", {}, "qc0"],
            ["Mailbox/queryChanges", {"sinceQueryState": state}, "qcsame"],
            [
                "Mailbox/queryChanges",
                {"filter": {"field": "name", "operator": "eq", "value": "INBOX"}},
                "qcf",
            ],
            ["Mailbox/queryChanges", {"filter": "bad"}, "qcbad"],
            ["Mailbox/queryChanges", {"sinceQueryState": "mb:deadbeefdeadbeef"}, "qcunk"],
        ],
    )
    assert status == 200
    qc0, qcsame, qcf, qcbad, qcunk = body["methodResponses"]
    assert qc0[1]["oldQueryState"] == qc0[1]["newQueryState"]
    assert qc0[1]["added"] == []
    assert qc0[1]["removed"] == []
    assert qc0[1]["canCalculateChanges"] is True
    assert qcsame[1]["oldQueryState"] == state
    assert qcsame[1]["canCalculateChanges"] is True
    assert qcf[1]["canCalculateChanges"] is True
    assert "invalidRequest" in qcbad[1]["type"]
    assert "cannotCalculateChanges" in qcunk[1]["type"]

    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Mailbox/set",
                {"create": {"a": {"name": "CoverageQC1"}, "b": {"name": "CoverageQC2"}}},
                "s",
            ]
        ],
    )
    assert status == 200
    id1 = body["createdIds"]["a"]
    id2 = body["createdIds"]["b"]
    # Capture a snapshot containing both mailboxes before destroying id2 so
    # queryChanges can report a genuine removal from that sinceQueryState.
    state_created = _mailbox_state(env)
    status, body = env.post(ALL_CAPS, [["Mailbox/set", {"destroy": [id2]}, "d"]])
    assert status == 200
    assert id2 in body["methodResponses"][0][1]["destroyed"]

    status, body = env.post(
        ALL_CAPS,
        [
            ["Mailbox/queryChanges", {"sinceQueryState": state, "maxChanges": 1}, "qc1"],
            ["Mailbox/queryChanges", {"sinceQueryState": state, "maxChanges": 0}, "qc2"],
            ["Mailbox/queryChanges", {"sinceQueryState": state, "maxChanges": "bad"}, "qc3"],
            ["Mailbox/queryChanges", {"sinceQueryState": state_created}, "qcrem"],
        ],
    )
    assert status == 200
    qc1, qc2, qc3, qcrem = body["methodResponses"]
    assert qc1[1]["oldQueryState"] == state
    assert isinstance(qc1[1]["total"], int)
    assert qc1[1]["canCalculateChanges"] is True
    assert id1 in [item["id"] for item in qc1[1]["added"]]
    assert qc1[1]["removed"] == []
    assert qc2[1]["canCalculateChanges"] is True
    assert isinstance(qc2[1]["added"], list)
    assert isinstance(qc2[1]["removed"], list)
    assert len(qc3[1]["added"]) + len(qc3[1]["removed"]) >= 1
    assert qcrem[1]["oldQueryState"] == state_created
    assert qcrem[1]["canCalculateChanges"] is True
    assert qcrem[1]["added"] == []
    assert id2 in qcrem[1]["removed"]

    status, body = env.post(ALL_CAPS, [["Mailbox/set", {"destroy": [id1]}, "d2"]])
    assert status == 200
    assert id1 in body["methodResponses"][0][1]["destroyed"]


def test_z_email_changes_and_query_changes_branches(env):
    inbox = _inbox_id(env)
    state = _email_state(env)
    status, body = env.post(
        ALL_CAPS,
        [
            ["Email/changes", {}, "ec0"],
            ["Email/changes", {"sinceState": state}, "ecsame"],
            ["Email/changes", {"sinceState": "em:deadbeefdeadbeef"}, "ecbad"],
            ["Email/queryChanges", {}, "eqc0"],
            ["Email/queryChanges", {"sinceQueryState": state}, "eqcsame"],
            ["Email/queryChanges", {"sinceQueryState": "em:deadbeefdeadbeef"}, "eqcbad"],
            [
                "Email/queryChanges",
                {"filter": {"field": "subject", "operator": "eq", "value": "x"}},
                "eqcf",
            ],
            ["Email/queryChanges", {"filter": 7}, "eqcfbad"],
        ],
    )
    assert status == 200
    ec0, ecsame, ecbad, eqc0, eqcsame, eqcbad, eqcf, eqcfbad = body["methodResponses"]
    assert ec0[1]["hasMoreChanges"] is False
    assert ecsame[1]["oldState"] == state
    assert ecsame[1]["hasMoreChanges"] is False
    assert "cannotCalculateChanges" in ecbad[1]["type"]
    assert eqc0[1]["oldQueryState"] == eqc0[1]["newQueryState"]
    assert eqc0[1]["canCalculateChanges"] is True
    assert eqcsame[1]["oldQueryState"] == state
    assert "cannotCalculateChanges" in eqcbad[1]["type"]
    assert eqcf[1]["canCalculateChanges"] is True
    assert isinstance(eqcf[1]["total"], int)
    assert "invalidRequest" in eqcfbad[1]["type"]

    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/set",
                {
                    "create": {
                        "e1": {
                            "mailboxIds": {inbox: True},
                            "subject": "Coverage email changes",
                            "bodyValues": {"p1": {"value": "Coverage body"}},
                        }
                    }
                },
                "s",
            ]
        ],
    )
    assert status == 200
    email_ids = _email_ids(env, "Coverage email changes")
    assert len(email_ids) == 1
    email_id = email_ids[0]

    status, body = env.post(
        ALL_CAPS,
        [
            ["Email/changes", {"sinceState": state, "maxChanges": 2}, "ec1"],
            ["Email/queryChanges", {"sinceQueryState": state}, "eqc1"],
        ],
    )
    assert status == 200
    ec1, eqc1 = body["methodResponses"]
    assert ec1[1]["oldState"] == state
    assert email_id in ec1[1]["created"]
    assert any(item["id"] == email_id for item in eqc1[1]["added"])
    assert isinstance(eqc1[1]["total"], int)

    state2 = _email_state(env)
    status, body = env.post(ALL_CAPS, [["Email/set", {"destroy": [email_id]}, "d"]])
    assert status == 200
    assert email_id in body["methodResponses"][0][1]["destroyed"]

    status, body = env.post(
        ALL_CAPS,
        [
            ["Email/changes", {"sinceState": state2}, "ec2"],
            ["Email/queryChanges", {"sinceQueryState": state2}, "eqc2"],
        ],
    )
    assert status == 200
    ec2, eqc2 = body["methodResponses"]
    assert email_id in ec2[1]["destroyed"]
    assert email_id in eqc2[1]["removed"]


def test_z_email_query_invalid_filters(env):
    cond = {"field": "subject", "operator": "contains", "value": "Synthetic"}
    bad_filters = [
        "bad",
        [cond],
        12,
        False,
        {"field": "noSuchField", "operator": "eq", "value": "x"},
        {"field": "subject", "operator": "eq", "value": None},
        {"field": "subject", "operator": "eq", "value": "y" * 1100},
        {"field": "subject", "operator": "eq", "value": "line\r\nbreak"},
        {"conditions": [cond]},
        {"operator": "and", "conditions": [cond]},
        {"operator": "not", "conditions": [cond, cond]},
        {"operator": "bogus", "conditions": [cond, cond]},
        {
            "operator": "and",
            "conditions": [{"operator": "or", "conditions": [cond, cond]}, {"field": "subject"}],
        },
    ]
    status, body = env.post(
        ALL_CAPS, [["Email/query", {"filter": f}, f"e{i}"] for i, f in enumerate(bad_filters)]
    )
    assert status == 200
    assert len(body["methodResponses"]) == len(bad_filters)
    for resp in body["methodResponses"]:
        assert "invalidRequest" in resp[1]["type"], resp


def test_z_email_query_all_filter_fields_and_operators(env):
    inbox = _inbox_id(env)
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/set",
                {
                    "create": {
                        "k1": {"mailboxIds": {inbox: True}, "subject": "Coverage keyword email"}
                    }
                },
                "c",
            ]
        ],
    )
    assert status == 200
    email_ids = _email_ids(env, "Coverage keyword email")
    assert len(email_ids) == 1
    email_id = email_ids[0]
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/set",
                {"update": {email_id: {"keywords": {"CoverageLabel": True, "CoverageTag": True}}}},
                "u",
            ]
        ],
    )
    assert status == 200
    assert email_id in body["methodResponses"][0][1]["updated"]

    filters = [
        {"field": "from", "operator": "contains", "value": "synthetic@example.invalid"},
        {"field": "from", "operator": "notContains", "value": "zzz"},
        {"field": "to", "operator": "contains", "value": "alice@example.invalid"},
        {"field": "subject", "operator": "contains", "value": "Synthetic"},
        {"field": "subject", "operator": "notContains", "value": "zzz"},
        {"field": "subject", "operator": "eq", "value": "Synthetic fixture message"},
        {"field": "subject", "operator": "ne", "value": "zzz"},
        {"field": "subject", "operator": "gt", "value": "A"},
        {"field": "subject", "operator": "ge", "value": "A"},
        {"field": "subject", "operator": "lt", "value": "zzz"},
        {"field": "subject", "operator": "le", "value": "zzz"},
        {"field": "subject", "operator": "unknownOp", "value": "Synthetic fixture message"},
        {"field": "body", "operator": "contains", "value": "Synthetic body"},
        {"field": "body", "operator": "notContains", "value": "zzz"},
        {"field": "size", "operator": "eq", "value": "0"},
        {"field": "size", "operator": "ne", "value": "999999"},
        {"field": "size", "operator": "gt", "value": "0"},
        {"field": "size", "operator": "ge", "value": "0"},
        {"field": "size", "operator": "lt", "value": "999999"},
        {"field": "size", "operator": "le", "value": "999999"},
        {"field": "receivedAt", "operator": "ge", "value": "0"},
        {"field": "receivedAt", "operator": "lt", "value": "9999999999"},
        {"field": "hasAttachment", "operator": "eq", "value": "false"},
        {"field": "hasAttachment", "operator": "eq", "value": "true"},
        {"field": "keywords", "operator": "eq", "value": "CoverageLabel"},
        {"field": "keywords", "operator": "ne", "value": "$Flagged"},
        {"field": "keywords", "operator": "ne", "value": "NoSuchKeyword"},
        {"field": "mailboxIds", "operator": "eq", "value": "INBOX"},
        {"field": "mailboxIds", "operator": "ne", "value": "INBOX"},
        {"field": "mailboxIds", "operator": "ne", "value": "NoSuchMailbox"},
        {
            "operator": "and",
            "conditions": [
                {"field": "subject", "operator": "contains", "value": "Synthetic"},
                {"field": "hasAttachment", "operator": "eq", "value": "false"},
            ],
        },
        {
            "operator": "or",
            "conditions": [
                {"field": "subject", "operator": "eq", "value": "Synthetic fixture message"},
                {"field": "subject", "operator": "eq", "value": "Coverage keyword email"},
            ],
        },
        {
            "operator": "not",
            "conditions": [
                {"field": "subject", "operator": "eq", "value": "Synthetic fixture message"}
            ],
        },
    ]
    calls = [["Email/query", {"filter": f}, f"q{i}"] for i, f in enumerate(filters)]
    status, body = env.post(ALL_CAPS, calls)
    assert status == 200
    responses = body["methodResponses"]
    assert len(responses) == len(filters)
    for resp in responses:
        assert "state" in resp[1], resp
        assert "ids" in resp[1], resp
    assert responses[5][1]["total"] >= 1
    assert responses[24][1]["total"] >= 1
    assert email_id in responses[24][1]["ids"]
    assert responses[27][1]["total"] >= 1

    status, body = env.post(ALL_CAPS, [["Email/set", {"destroy": [email_id]}, "d"]])
    assert status == 200
    assert email_id in body["methodResponses"][0][1]["destroyed"]


def test_z_email_query_pagination_and_anchor(env):
    status, body = env.post(ALL_CAPS, [["Email/query", {"limit": 1}, "first"]])
    assert status == 200
    first_id = body["methodResponses"][0][1]["ids"][0]

    status, body = env.post(
        ALL_CAPS,
        [
            ["Email/query", {"position": 0, "limit": 1}, "p0"],
            ["Email/query", {"position": -1, "limit": 2}, "pneg"],
            ["Email/query", {"position": -500, "limit": 999}, "pnegbig"],
            ["Email/query", {"position": 2000000, "limit": 300}, "pout"],
            ["Email/query", {"position": -2000000, "limit": "bad"}, "poutneg"],
            ["Email/query", {"anchor": first_id, "position": 50, "limit": 1}, "pfound"],
            ["Email/query", {"anchor": "em_unknown_anchor", "limit": 0}, "pmiss"],
            ["Email/query", {"sort": [{"property": "receivedAt", "isAscending": False}]}, "psort"],
        ],
    )
    assert status == 200
    p0, pneg, pnegbig, pout, poutneg, pfound, pmiss, psort = body["methodResponses"]
    expected = p0[1]["ids"]
    assert expected == [first_id]
    total = p0[1]["total"]
    assert pneg[1]["ids"] == pnegbig[1]["ids"][-1:]
    assert pnegbig[1]["total"] == total
    assert pout[1]["ids"] == []
    assert poutneg[1]["total"] == total
    assert pfound[1]["ids"] == [first_id]
    assert pmiss[0] == "error"
    assert "anchorNotFound" in pmiss[1]["type"]
    assert set(psort[1]["ids"]) == set(pnegbig[1]["ids"][:64])


def test_z_search_snippet_get_filters(env):
    status, body = env.post(
        ALL_CAPS,
        [
            ["SearchSnippet/get", {}, "s0"],
            ["SearchSnippet/get", {"filter": "bad"}, "s1"],
            [
                "SearchSnippet/get",
                {"filter": {"field": "subject", "operator": "contains", "value": "Synthetic"}},
                "s2",
            ],
            [
                "SearchSnippet/get",
                {"filter": {"field": "body", "operator": "contains", "value": "Synthetic body"}},
                "s3",
            ],
            [
                "SearchSnippet/get",
                {"filter": {"field": "from", "operator": "contains", "value": "synthetic"}},
                "s4",
            ],
            [
                "SearchSnippet/get",
                {"filter": {"field": "to", "operator": "contains", "value": "alice"}},
                "s5",
            ],
            [
                "SearchSnippet/get",
                {"filter": {"field": "size", "operator": "gt", "value": "0"}},
                "s6",
            ],
            [
                "SearchSnippet/get",
                {"filter": {"field": "receivedAt", "operator": "ge", "value": "0"}},
                "s7",
            ],
            [
                "SearchSnippet/get",
                {"filter": {"field": "hasAttachment", "operator": "eq", "value": "false"}},
                "s8",
            ],
            [
                "SearchSnippet/get",
                {"filter": {"field": "mailboxIds", "operator": "eq", "value": "INBOX"}},
                "s9",
            ],
            [
                "SearchSnippet/get",
                {"filter": {"field": "subject", "operator": "contains", "value": "NoSuchSubject"}},
                "s10",
            ],
            [
                "SearchSnippet/get",
                {
                    "filter": {
                        "operator": "not",
                        "conditions": [{"field": "subject", "operator": "eq", "value": "zzz"}],
                    }
                },
                "s11",
            ],
        ],
    )
    assert status == 200
    responses = body["methodResponses"]
    assert "invalidRequest" in responses[0][1]["type"]
    assert "invalidRequest" in responses[1][1]["type"]
    for resp in responses[2:]:
        assert "list" in resp[1], resp
    matches = [
        item
        for item in responses[2][1]["list"]
        if item["subject"][0]["value"] == "Synthetic fixture message"
    ]
    assert len(matches) == 1
    snippet = matches[0]
    assert "emailId" in snippet
    assert snippet["subject"][0]["from"] == 0
    assert "Synthetic body" in snippet["body"][0]["value"]
    assert responses[10][1]["list"] == []

    # Email with no Subject header exercises empty-snippet fallback.
    inbox = _inbox_id(env)
    raw = (
        "From: synthetic@example.invalid\r\n"
        "To: alice@example.invalid\r\n"
        "Message-ID: <coverage-no-subject@example.invalid>\r\n"
        "Date: Mon, 28 Dec 2026 12:00:00 +0000\r\n"
        "\r\n"
        "Coverage body without subject header.\r\n"
    )
    status, body = env.post(
        ALL_CAPS,
        [["Email/import", {"emails": {"n": {"mailboxIds": {inbox: True}, "raw": raw}}}, "imp"]],
    )
    assert status == 200
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "SearchSnippet/get",
                {"filter": {"field": "body", "operator": "contains", "value": "without subject"}},
                "s12",
            ]
        ],
    )
    assert status == 200
    items = body["methodResponses"][0][1]["list"]
    assert len(items) == 1
    imported_id = items[0]["emailId"]
    assert items[0]["subject"][0]["value"] == ""
    status, body = env.post(ALL_CAPS, [["Email/set", {"destroy": [imported_id]}, "d"]])
    assert status == 200
    assert imported_id in body["methodResponses"][0][1]["destroyed"]


def test_z_email_attachments_keywords_and_multipart(env):
    inbox = _inbox_id(env)
    status, body = env.post(ALL_CAPS, [["Mailbox/get", {}, "m"]])
    assert status == 200
    archive = next(m["id"] for m in body["methodResponses"][0][1]["list"] if m["name"] == "Archive")

    attachment_msg = (
        "From: synthetic@example.invalid\r\n"
        "To: alice@example.invalid\r\n"
        "Subject: Coverage attachment message\r\n"
        "Message-ID: <coverage-attachment@example.invalid>\r\n"
        "Date: Mon, 28 Dec 2026 12:00:00 +0000\r\n"
        'Content-Type: multipart/mixed; boundary="cb"\r\n'
        'Content-Disposition: attachment; filename="note.txt"\r\n'
        "\r\n"
        "--cb\r\n"
        "Content-Type: text/plain\r\n"
        "\r\n"
        "Attachment text.\r\n"
        "--cb--\r\n"
    )
    nested_msg = (
        "From: synthetic@example.invalid\r\n"
        "To: alice@example.invalid\r\n"
        "Subject: Coverage nested multipart message\r\n"
        "Message-ID: <coverage-nested@example.invalid>\r\n"
        "Date: Mon, 28 Dec 2026 12:00:00 +0000\r\n"
        'Content-Type: multipart/mixed; boundary="nb"\r\n'
        "\r\n"
        "--nb\r\n"
        "Content-Type: text/plain\r\n"
        'Content-Disposition: attachment; filename="inner.txt"\r\n'
        "\r\n"
        "Inner attachment text.\r\n"
        "--nb--\r\n"
    )
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/import",
                {
                    "emails": {
                        "a1": {"mailboxIds": {inbox: True}, "raw": attachment_msg},
                        "a2": {"mailboxIds": {inbox: True}, "raw": nested_msg},
                        "a3": {"mailboxIds": {archive: True}, "raw": attachment_msg},
                    }
                },
                "imp",
            ]
        ],
    )
    assert status == 200
    attachment_ids = _email_ids(env, "Coverage attachment message")
    nested_ids = _email_ids(env, "Coverage nested multipart message")
    assert len(attachment_ids) >= 1
    assert len(nested_ids) >= 1
    real_id = attachment_ids[0]

    status, body = env.post(
        ALL_CAPS,
        [["Email/set", {"update": {real_id: {"keywords": {"CoverageLabel": True}}}}, "u"]],
    )
    assert status == 200
    assert real_id in body["methodResponses"][0][1]["updated"]

    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/query",
                {"filter": {"field": "hasAttachment", "operator": "eq", "value": "true"}},
                "att",
            ],
            [
                "Email/query",
                {"filter": {"field": "keywords", "operator": "eq", "value": "CoverageLabel"}},
                "kw",
            ],
            ["Email/get", {"ids": [real_id, nested_ids[0]]}, "get"],
        ],
    )
    assert status == 200
    att, kw, get = body["methodResponses"]
    assert att[1]["total"] >= 1
    assert real_id in kw[1]["ids"]
    assert len(get[1]["list"]) >= 1

    status, body = env.post(
        ALL_CAPS,
        [["Email/set", {"destroy": attachment_ids + nested_ids}, "d"]],
    )
    assert status == 200
    assert len(body["methodResponses"][0][1]["destroyed"]) >= 1

    # Upload a bounded payload and import it as a raw email to exercise blob import.
    status, _, text = http_request(18090, "/jmap/session", "alice", "alice-pass")
    account_id = json.loads(text)["primaryAccounts"][MAIL]
    payload = (
        "From: synthetic@example.invalid\r\n"
        "To: alice@example.invalid\r\n"
        "Subject: Coverage uploaded body\r\n"
        "Message-ID: <coverage-upload@example.invalid>\r\n"
        "Date: Mon, 28 Dec 2026 12:00:00 +0000\r\n"
        "\r\n" + "B" * 3600 + "\r\n"
    )
    status, _, text = http_request(
        18090,
        f"/jmap/upload/{account_id}/",
        "alice",
        "alice-pass",
        payload,
        content_type="text/plain",
    )
    assert status == 201
    blob_id = json.loads(text)["blobId"]
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/import",
                {"emails": {"b1": {"mailboxIds": {inbox: True}, "blobId": blob_id}}},
                "imp2",
            ]
        ],
    )
    assert status == 200
    uploaded_ids = _email_ids(env, "Coverage uploaded body")
    assert len(uploaded_ids) == 1
    uploaded_id = uploaded_ids[0]
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "SearchSnippet/get",
                {
                    "filter": {
                        "field": "subject",
                        "operator": "eq",
                        "value": "Coverage uploaded body",
                    }
                },
                "sn",
            ],
            ["Email/set", {"destroy": [uploaded_id]}, "d2"],
        ],
    )
    assert status == 200
    assert any(item["emailId"] == uploaded_id for item in body["methodResponses"][0][1]["list"])
    assert uploaded_id in body["methodResponses"][1][1]["destroyed"]


def test_z_result_references_and_multicall(env):
    status, body = env.post(
        ALL_CAPS,
        [
            ["Mailbox/query", {}, "m"],
            ["Email/query", {}, "e"],
            ["Core/echo", {"mbState": "#m/1/state", "firstEmail": "#e/1/ids/0"}, "echo"],
            ["Mailbox/get", {"ids": "#m/1/ids"}, "mg"],
            ["Email/get", {"ids": "#e/1/ids"}, "eg"],
        ],
    )
    assert status == 200
    m, e, echo, mg, eg = body["methodResponses"]
    assert echo[1]["mbState"] == m[1]["state"]
    assert sorted(item["id"] for item in mg[1]["list"]) == sorted(m[1]["ids"])
    assert e[1]["ids"][0] in [item["id"] for item in eg[1]["list"]]

    status, body = env.post(
        ALL_CAPS,
        [
            ["Mailbox/get", {}, "known"],
            ["Core/echo", {"x": "#missing/1/list"}, "bad1"],
            ["Core/echo", {"x": "#known/nopath"}, "bad2"],
            ["Core/echo", {"x": "#known/1/ids/0"}, "bad3"],
            ["Mailbox/set", {"ifInState": "mb:deadbeef", "destroy": []}, "mismatch"],
        ],
    )
    assert status == 200
    bad1, bad2, bad3, mismatch = body["methodResponses"][1:]
    assert "invalidResultReference" in bad1[1]["type"]
    assert "invalidResultReference" in bad2[1]["type"]
    assert "invalidResultReference" in bad3[1]["type"]
    assert "stateMismatch" in mismatch[1]["type"]


def test_z_read_methods_wrong_argument_types(env):
    calls = [
        ["Mailbox/changes", {"sinceState": {}, "maxChanges": None}, "mbc1"],
        ["Mailbox/changes", {"sinceState": True, "maxChanges": 999}, "mbc2"],
        ["Mailbox/query", {"position": 1.5, "limit": -5}, "mbq1"],
        ["Mailbox/query", {"anchor": {}, "sort": "bad", "filter": {"field": "name"}}, "mbq2"],
        ["Mailbox/queryChanges", {"sinceQueryState": 9, "maxChanges": -1}, "mbqc1"],
        ["Email/changes", {"sinceState": ["state"], "maxChanges": "x"}, "emc1"],
        ["Email/query", {"position": None, "limit": True}, "emq1"],
        ["Email/queryChanges", {"sinceQueryState": {}, "filter": []}, "emqc1"],
        ["Thread/changes", {"sinceState": "", "maxChanges": 1.5}, "thc1"],
        ["Thread/get", {"ids": "bad"}, "thg1"],
        ["Email/get", {"ids": {}, "properties": "subject", "bodyProperties": 1}, "emg1"],
        ["SearchSnippet/get", {"filter": True, "emailIds": 5}, "sn1"],
        [
            "Mailbox/queryChanges",
            {"filter": {"field": "name", "operator": "eq", "value": "INBOX"}, "maxChanges": 0},
            "mbqc2",
        ],
    ]
    status, body = env.post(ALL_CAPS, calls)
    assert status == 200
    assert len(body["methodResponses"]) == len(calls)
    types = {resp[2]: resp[1].get("type", "") for resp in body["methodResponses"]}
    assert "cannotCalculateChanges" in types["thc1"]
    assert "invalidRequest" in types["mbq2"]
    assert "invalidRequest" in types["emqc1"]
    assert "invalidRequest" in types["sn1"]
    assert "cannotCalculateChanges" not in types.get("mbqc2", "")
    for call_id in ("mbc1", "mbc2", "mbq1", "mbqc1", "emc1", "emq1", "thg1", "emg1"):
        assert "serverError" not in types[call_id], (call_id, types[call_id])


def test_z_email_query_sort_collapse_and_query_changes(env):
    inbox = _inbox_id(env)
    raw1 = (
        "From: a@example.invalid\r\nTo: t@example.invalid\r\n"
        "Subject: Sort Alpha\r\nDate: Mon, 28 Dec 2026 10:00:00 +0000\r\n"
        "Message-ID: <sort-1@example.invalid>\r\n\r\nshort body\r\n"
    )
    raw2 = (
        "From: b@example.invalid\r\nTo: t@example.invalid\r\n"
        "Subject: Sort Beta\r\nDate: Mon, 28 Dec 2026 12:00:00 +0000\r\n"
        "Message-ID: <sort-2@example.invalid>\r\n"
        "In-Reply-To: <sort-1@example.invalid>\r\n\r\na longer body\r\n"
    )
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/import",
                {
                    "emails": {
                        "i1": {"mailboxIds": {inbox: True}, "raw": raw1},
                        "i2": {"mailboxIds": {inbox: True}, "raw": raw2},
                    }
                },
                "imp",
            ],
            ["Mailbox/query", {"sort": [{"property": "name", "isAscending": True}]}, "msort"],
            [
                "Mailbox/query",
                {"sort": [{"property": "sortOrder", "isAscending": True}]},
                "mstorder",
            ],
        ],
    )
    assert status == 200
    imp, msort, mstorder = body["methodResponses"]
    assert "created" in imp[1]
    assert isinstance(msort[1]["total"], int)
    assert isinstance(mstorder[1]["total"], int)

    props = [
        "receivedAt",
        "sentAt",
        "size",
        "subject",
        "from",
        "to",
        "id",
        "hasAttachment",
        "hasKeyword",
    ]
    calls = []
    for i, prop in enumerate(props):
        crit = {"property": prop, "isAscending": i % 2 == 0}
        if prop == "hasKeyword":
            crit["keyword"] = "$flagged"
        calls.append(["Email/query", {"sort": [crit]}, "s" + str(i)])
    calls.extend(
        [
            [
                "Email/query",
                {
                    "sort": [{"property": "subject", "isAscending": False}],
                    "collapseThreads": True,
                    "calculateTotal": True,
                },
                "collapsed",
            ],
            [
                "Email/query",
                {
                    "sort": [{"property": "subject", "isAscending": False}],
                    "collapseThreads": False,
                    "calculateTotal": True,
                },
                "expanded",
            ],
        ]
    )
    status, body = env.post(ALL_CAPS, calls)
    assert status == 200
    responses = {r[2]: r[1] for r in body["methodResponses"]}
    for i in range(len(props)):
        assert isinstance(responses["s" + str(i)]["total"], int)
    assert responses["collapsed"]["total"] < responses["expanded"]["total"]
    collapsed_ids = responses["collapsed"]["ids"]
    status, body = env.post(
        ALL_CAPS,
        [["Email/get", {"ids": collapsed_ids, "properties": ["threadId"]}, "g"]],
    )
    assert status == 200
    threads = [e["threadId"] for e in body["methodResponses"][0][1]["list"]]
    assert len(threads) == len(set(threads))

    qargs = {
        "filter": {"field": "subject", "operator": "contains", "value": "Sort"},
        "sort": [{"property": "sentAt", "isAscending": True}],
        "collapseThreads": True,
    }
    status, body = env.post(ALL_CAPS, [["Email/query", qargs, "q"]])
    assert status == 200
    assert body["methodResponses"][0][1]["canCalculateChanges"] is True
    qstate = body["methodResponses"][0][1]["queryState"]
    changes_args = dict(qargs, sinceQueryState=qstate)
    status, body = env.post(ALL_CAPS, [["Email/queryChanges", changes_args, "qc"]])
    assert status == 200
    qc = body["methodResponses"][0][1]
    assert qc["oldQueryState"] == qstate
    assert qc["added"] == []
    assert qc["removed"] == []

    mb_state = _mailbox_state(env)
    status, body = env.post(
        ALL_CAPS,
        [["Mailbox/queryChanges", {"sinceQueryState": mb_state}, "mc"]],
    )
    assert status == 200
    assert body["methodResponses"][0][1]["canCalculateChanges"] is True

    korean_b64 = "xde9usauIMDMuN7Az8DUtM+02Q=="
    raw_mime = (
        "From: Sender <s@example.invalid>\r\n"
        "To: t@example.invalid\r\n"
        "Subject: MIME Coverage\r\n"
        "Date: Mon, 28 Dec 2026 12:00:00 +0000\r\n"
        "Message-ID: <mime-cov-1@example.invalid>\r\n"
        "MIME-Version: 1.0\r\n"
        'Content-Type: multipart/mixed; boundary="cov-bound"\r\n'
        "Content-Language: en\r\n"
        "Content-Location: https://example.invalid/cov\r\n"
        "\r\n"
        "--cov-bound\r\n"
        'Content-Type: text/plain; charset="UTF-8"; name="note.txt"\r\n'
        "Content-Transfer-Encoding: quoted-printable\r\n"
        'Content-Disposition: inline; filename="note.txt"\r\n'
        "Content-ID: <inline-1@example.invalid>\r\n"
        "Content-Language: fr\r\n"
        "Content-Location: https://example.invalid/note\r\n"
        "\r\n"
        "Caf=C3=A9 =3D test=\r\n soft break\r\n"
        "--cov-bound\r\n"
        "Content-Type: text/plain; charset=EUC-KR\r\n"
        "Content-Transfer-Encoding: base64\r\n"
        'Content-Disposition: attachment; filename="korean.txt"\r\n'
        "\r\n" + korean_b64 + "\r\n"
        "--cov-bound--\r\n"
    )
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/import",
                {"emails": {"mime": {"mailboxIds": {inbox: True}, "raw": raw_mime}}},
                "mi",
            ]
        ],
    )
    assert status == 200
    mime_id = body["methodResponses"][0][1]["created"]["mime"]["id"]
    full_props = [
        "partId",
        "blobId",
        "type",
        "name",
        "disposition",
        "cid",
        "language",
        "location",
        "charset",
        "size",
        "isEncodingProblem",
        "isTruncated",
        "subParts",
    ]
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/get",
                {
                    "ids": [mime_id],
                    "properties": [
                        "bodyStructure",
                        "textBody",
                        "htmlBody",
                        "attachments",
                        "bodyValues",
                    ],
                    "bodyProperties": full_props,
                    "fetchAllBodyValues": True,
                    "maxBodyValueBytes": 5,
                },
                "full",
            ],
            [
                "Email/get",
                {
                    "ids": [mime_id],
                    "properties": ["bodyStructure"],
                    "bodyProperties": ["partId", "type"],
                },
                "filtered",
            ],
        ],
    )
    assert status == 200
    full, filtered = body["methodResponses"]
    email = full[1]["list"][0]
    assert email["bodyStructure"]["type"] == "multipart/mixed"
    assert len(email["bodyStructure"]["subParts"]) == 2
    assert email["textBody"][0]["cid"] == "inline-1@example.invalid"
    assert email["textBody"][0]["language"] == "fr"
    assert email["textBody"][0]["location"] == "https://example.invalid/note"
    assert email["attachments"][0]["name"] == "korean.txt"
    assert email["attachments"][0]["blobId"].startswith("bl_")
    assert email["bodyValues"]["1"]["isTruncated"] is True
    assert "Caf" in email["bodyValues"]["1"]["value"]
    assert email["bodyValues"]["2"]["isEncodingProblem"] is False
    assert "partId" not in filtered[1]["list"][0]["bodyStructure"]
    assert "subParts" not in filtered[1]["list"][0]["bodyStructure"]


def test_z_email_parse(env):
    raw = (
        "From: Parser Test <parse@example.invalid>\r\n"
        "To: t@example.invalid\r\n"
        "Cc: c@example.invalid\r\n"
        "Bcc: b@example.invalid\r\n"
        "Subject: Folded parse subject\r\n"
        "  continued\r\n"
        "Date: Mon, 01 Jan 2026 12:00:00 +0000\r\n"
        "Message-ID: <parse-cov@test>\r\n"
        "In-Reply-To: <parse-root@test>\r\n"
        "References: <parse-root@test>\r\n"
        "MIME-Version: 1.0\r\n"
        "Content-Type: text/plain; charset=UTF-8\r\n"
        "\r\n"
        "Parsed body content here.\r\n"
    )
    account_id = env.account_ids["alice"]
    status, _, text = http_request(
        18090, f"/jmap/upload/{account_id}", "alice", "alice-pass", raw.encode(), "message/rfc5322"
    )
    assert status == 201
    blob_id = json.loads(text)["blobId"]

    status, _, text = http_request(
        18090,
        f"/jmap/upload/{account_id}",
        "alice",
        "alice-pass",
        b"just random text without headers",
        "application/octet-stream",
    )
    assert status == 201
    bad_id = json.loads(text)["blobId"]

    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/parse",
                {
                    "blobIds": [blob_id, bad_id, "up_nonexistentblob00000000"],
                    "properties": [
                        "id",
                        "blobId",
                        "threadId",
                        "mailboxIds",
                        "keywords",
                        "receivedAt",
                        "sentAt",
                        "subject",
                        "from",
                        "to",
                        "cc",
                        "bcc",
                        "textBody",
                        "bodyValues",
                    ],
                    "bodyProperties": ["partId", "type", "size"],
                    "fetchTextBodyValues": True,
                    "maxBodyValueBytes": 10,
                },
                "p",
            ]
        ],
    )
    assert status == 200
    res = body["methodResponses"][0][1]
    assert res["accountId"] == account_id
    assert res["notFound"] == ["up_nonexistentblob00000000"]
    assert res["notParsable"] == [bad_id]
    parsed = res["parsed"][blob_id]
    assert parsed["id"] is None
    assert parsed["threadId"] is None
    assert parsed["mailboxIds"] is None
    assert parsed["keywords"] is None
    assert parsed["receivedAt"] is None
    assert parsed["sentAt"] == "2026-01-01T12:00:00Z"
    assert parsed["subject"] == "Folded parse subject continued"
    assert parsed["from"][0]["email"] == "parse@example.invalid"
    assert parsed["textBody"][0]["type"] == "text/plain"
    assert "Parsed bod" in parsed["bodyValues"]["1"]["value"]
    assert parsed["bodyValues"]["1"]["isTruncated"] is True
