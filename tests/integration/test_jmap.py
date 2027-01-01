# The MIT License (MIT)
#
# Copyright (c) 2026 Tim Laing
"""End-to-end synthetic JMAP tests (container-only, no real mail)."""

import json

from conftest import http_request

CORE = "urn:ietf:params:jmap:core"
MAIL = "urn:ietf:params:jmap:mail"
SUB = "urn:ietf:params:jmap:submission"
ALL_CAPS = [CORE, MAIL, SUB]


def test_disabled_fails_closed(env):
    status, _, text = http_request(18091, "/jmap/session", "alice", "alice-pass")
    assert status == 503
    assert "disabled" in text


def test_authentication_and_identity_scope(env):
    status, _, _ = http_request(18090, "/jmap/session")
    assert status == 401
    status, _, _ = http_request(18090, "/jmap/session", "alice", "wrong")
    assert status == 401
    status, _, text = http_request(18090, "/jmap/session", "alice", "wrong", method=None)
    assert status == 401
    assert "alice" not in text


def test_well_known_and_session(env):
    status, headers, _ = http_request(18090, "/.well-known/jmap", "alice", "alice-pass")
    assert status == 302
    assert headers.get("Location") == "/jmap/session"
    status, _, text = http_request(18090, "/jmap/session", "alice", "alice-pass")
    assert status == 200
    session = json.loads(text)
    assert set(ALL_CAPS).issubset(session["capabilities"])
    assert session["username"] == "alice"
    assert session["apiUrl"] == "http://127.0.0.1:18090/jmap/"
    assert session["eventSourceUrl"] == "http://127.0.0.1:18090/jmap/eventsource/{accountId}"
    assert "{type}" in session["downloadUrl"]
    assert isinstance(session["capabilities"][CORE], dict)
    assert isinstance(
        session["accounts"][session["primaryAccounts"][MAIL]]["accountCapabilities"], dict
    )
    assert "state" in session
    account_id = session["primaryAccounts"][MAIL]
    assert account_id.startswith("acc_")
    assert "alice" not in account_id
    assert account_id in session["accounts"]
    vacation = "urn:ietf:params:jmap:vacationresponse"
    assert vacation not in session["capabilities"]
    assert vacation not in session["accounts"][account_id]["accountCapabilities"]
    assert env.root not in text
    status, _, text2 = http_request(18090, "/jmap/session", "alice", "alice-pass")
    assert json.loads(text2)["state"] == session["state"]
    status, _, text = http_request(18090, f"/jmap/eventsource/{account_id}", "alice", "alice-pass")
    assert status == 200
    assert "event: state" in text
    status, _, _ = http_request(18090, "/jmap/eventsource/acc_unknown", "alice", "alice-pass")
    assert status == 404


def test_blob_copy_rejects_same_account_and_inaccessible_accounts(env):
    status, _, session_text = http_request(18090, "/jmap/session", "alice", "alice-pass")
    assert status == 200
    account = json.loads(session_text)["primaryAccounts"][MAIL]
    status, _, bob_session = http_request(18090, "/jmap/session", "bob", "bob-pass")
    assert status == 200
    other = json.loads(bob_session)["primaryAccounts"][MAIL]
    calls = [
        [
            "Blob/copy",
            {"fromAccountId": source, "accountId": target, "blobIds": ["placeholder"]},
            str(index),
        ]
        for index, (source, target) in enumerate(
            [(account, account), (other, account), (account, other)]
        )
    ]
    status, body = env.post([CORE], calls)
    assert status == 200
    assert [response[1]["type"] for response in body["methodResponses"]] == [
        "invalidArguments",
        "fromAccountNotFound",
        "accountNotFound",
    ]


def test_core_engine_errors_and_order(env):
    status, body = env.post(
        [CORE], [["Core/echo", {"hello": "world"}, "c1"], ["No/such", {}, "c2"]]
    )
    assert status == 200
    responses = body["methodResponses"]
    assert len(responses) == 2
    assert responses[0][0] == "Core/echo"
    assert responses[0][1]["hello"] == "world"
    assert responses[0][2] == "c1"
    assert responses[1][0] == "error"
    assert "unknownMethod" in responses[1][1]["type"]
    assert responses[1][2] == "c2"

    status, _, text = http_request(18090, "/jmap/", "alice", "alice-pass", "{not json")
    assert status == 400
    assert "invalidRequest" in text
    status, body = env.post(["urn:example:unknown"], [["Core/echo", {}, "c1"]])
    assert status == 400
    assert "unknownCapability" in body["type"]

    status, body = env.post(
        [CORE],
        [["Core/echo", {"value": "hello"}, "c1"], ["Core/echo", {"copy": "#c1/1/value"}, "c2"]],
    )
    assert status == 200
    assert body["methodResponses"][1][1]["copy"] == "hello"


def test_mailbox_and_email_model(env):
    status, body = env.post(ALL_CAPS, [["Mailbox/get", {}, "c1"]])
    assert status == 200
    mailboxes = body["methodResponses"][0][1]["list"]
    by_name = {m["name"]: m for m in mailboxes}
    assert "INBOX" in by_name
    assert by_name["INBOX"]["role"] == "inbox"
    assert by_name["INBOX"]["totalEmails"] == 1
    assert by_name["INBOX"]["unreadEmails"] == 1
    assert by_name["Archive"]["role"] == "archive"
    assert by_name["Sub"]["parentId"] == by_name["Archive"]["id"]
    assert "myRights" in by_name["INBOX"]
    assert env.root not in json.dumps(mailboxes)

    status, body = env.post(ALL_CAPS, [["Email/get", {}, "c1"]])
    assert status == 200
    emails = body["methodResponses"][0][1]["list"]
    assert len(emails) == 1
    email = emails[0]
    assert email["subject"] == "Synthetic fixture message"
    assert email["blobId"].startswith("bl_")
    assert email["threadId"].startswith("th_")
    assert "bodyStructure" in email
    assert "bodyValues" in email
    assert by_name["INBOX"]["id"] in email["mailboxIds"]

    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/query",
                {
                    "filter": {
                        "operator": "and",
                        "conditions": [
                            {"field": "subject", "operator": "contains", "value": "Fixture"},
                            {"field": "hasAttachment", "operator": "eq", "value": "false"},
                        ],
                    }
                },
                "c1",
            ],
            [
                "SearchSnippet/get",
                {"filter": {"field": "subject", "operator": "contains", "value": "Synthetic"}},
                "c2",
            ],
        ],
    )
    assert status == 200
    assert body["methodResponses"][0][1]["total"] == 1
    assert body["methodResponses"][1][1]["list"][0]["subject"] == "Synthetic fixture message"


def test_read_changes_and_queries(env):
    status, body = env.post(ALL_CAPS, [["Mailbox/query", {}, "c1"]])
    assert status == 200
    state = body["methodResponses"][0][1]["state"]
    status, body = env.post(
        ALL_CAPS,
        [
            ["Mailbox/changes", {"sinceState": state}, "c1"],
            ["Mailbox/queryChanges", {"sinceQueryState": "mb:deadbeef"}, "c2"],
            ["Thread/get", {}, "c3"],
        ],
    )
    assert status == 200
    assert body["methodResponses"][0][1]["hasMoreChanges"] is False
    assert "cannotCalculateChanges" in body["methodResponses"][1][1]["type"]
    assert len(body["methodResponses"][2][1]["list"]) == 1


def test_writes_and_if_in_state(env):
    status, body = env.post(
        ALL_CAPS, [["Mailbox/set", {"create": {"c1": {"name": "IntegrationBox"}}}, "c1"]]
    )
    assert status == 200
    created = body["createdIds"]["c1"]
    assert created.startswith("mb_")
    status, body = env.post(ALL_CAPS, [["Mailbox/get", {"ids": [created]}, "c1"]])
    assert body["methodResponses"][0][1]["list"][0]["name"] == "IntegrationBox"
    status, body = env.post(
        ALL_CAPS, [["Mailbox/set", {"ifInState": "mb:deadbeef", "destroy": [created]}, "c1"]]
    )
    assert "stateMismatch" in body["methodResponses"][0][1]["type"]
    status, body = env.post(ALL_CAPS, [["Mailbox/set", {"destroy": [created]}, "c1"]])
    assert created in body["methodResponses"][0][1]["destroyed"]

    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/set",
                {
                    "create": {
                        "e1": {
                            "mailboxIds": {created: True},
                            "subject": "Created via integration test",
                            "bodyValues": {"p1": {"value": "Synthetic created body"}},
                        }
                    }
                },
                "c1",
            ]
        ],
    )
    # created mailbox was destroyed above; expect per-object failure
    assert status == 200
    assert "e1" in body["methodResponses"][0][1]["notCreated"]
    status, body = env.post(ALL_CAPS, [["Mailbox/get", {}, "c1"]])
    inbox_id = next(m["id"] for m in body["methodResponses"][0][1]["list"] if m["name"] == "INBOX")
    status, body = env.post(
        ALL_CAPS,
        [
            [
                "Email/set",
                {
                    "create": {
                        "e2": {
                            "mailboxIds": {inbox_id: True},
                            "subject": "Created via integration test",
                            "bodyValues": {"p1": {"value": "Synthetic created body"}},
                        }
                    }
                },
                "c1",
            ]
        ],
    )
    assert status == 200
    assert body["createdIds"]["e2"].startswith("em_")
    status, body = env.post(ALL_CAPS, [["Email/get", {}, "c1"]])
    subjects = [e["subject"] for e in body["methodResponses"][0][1]["list"]]
    assert "Created via integration test" in subjects


def test_upload_download_and_account_scoping(env):
    status, _, text = http_request(18090, "/jmap/session", "alice", "alice-pass")
    account_id = json.loads(text)["primaryAccounts"][MAIL]
    status, _, upload_text = http_request(
        18090,
        f"/jmap/upload/{account_id}/",
        "alice",
        "alice-pass",
        b"integration-blob-payload",
        content_type="text/plain",
    )
    assert status == 201
    blob_id = json.loads(upload_text)["blobId"]
    assert blob_id.startswith("up_")
    status, _, data = http_request(
        18090, f"/jmap/download/{account_id}/{blob_id}/note.txt", "alice", "alice-pass"
    )
    assert status == 200
    assert data == "integration-blob-payload"
    status, _, _ = http_request(
        18090, f"/jmap/download/{account_id}/{blob_id}/note.txt", "bob", "bob-pass"
    )
    assert status == 404
    status, _, _ = http_request(
        18090, f"/jmap/download/{account_id}/{blob_id}/../secret", "alice", "alice-pass"
    )
    assert status == 404


def test_submission_to_mock_sink(env):
    status, body = env.post(ALL_CAPS, [["Identity/get", {}, "c1"]])
    assert status == 200
    identity_id = body["methodResponses"][0][1]["list"][0]["id"]
    status, body = env.post(ALL_CAPS, [["Email/get", {}, "c1"]])
    email_id = body["methodResponses"][0][1]["list"][0]["id"]
    status, body = env.post(
        ALL_CAPS,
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
    )
    assert status == 200
    assert body["createdIds"]["s1"].startswith("sub_")
    with open(env.capture, encoding="utf-8") as captured:
        assert "Subject: Synthetic fixture message" in captured.read()
    status, body = env.post(ALL_CAPS, [["EmailSubmission/query", {}, "c1"]])
    assert len(body["methodResponses"][0][1]["ids"]) == 1


def test_public_url_advertised_endpoints(env):
    status, headers, text = http_request(18093, "/jmap/session", "alice", "alice-pass")
    assert status == 200
    session = json.loads(text)
    origin = "http://127.0.0.1:18093"
    assert session["apiUrl"] == f"{origin}/jmap/"
    assert session["downloadUrl"].startswith(f"{origin}/jmap/download/")
    assert session["uploadUrl"].startswith(f"{origin}/jmap/upload/")
    assert session["eventSourceUrl"].startswith(f"{origin}/jmap/eventsource/")

    account_id = session["primaryAccounts"][MAIL]
    status, _, text = http_request(
        18093,
        "/jmap/",
        "alice",
        "alice-pass",
        json.dumps(
            {"using": ALL_CAPS, "methodCalls": [["Mailbox/get", {"accountId": account_id}, "c1"]]}
        ),
    )
    assert status == 200
    assert json.loads(text)["methodResponses"][0][1]["accountId"] == account_id
