# The MIT License (MIT)
#
# Copyright (c) 2026 Tim Laing
"""Additional synthetic blob upload/download coverage."""

import base64
import hashlib
import json
import os
import socket
import time

from conftest import http_request

CORE = "urn:ietf:params:jmap:core"
MAIL = "urn:ietf:params:jmap:mail"
ALL_CAPS = [CORE, MAIL]


def _account_id(env):
    status, _, text = http_request(18090, "/jmap/session", "alice", "alice-pass")
    assert status == 200
    return json.loads(text)["primaryAccounts"][MAIL]


def _upload_dir(env, account_id):
    digest = hashlib.sha256(account_id.encode()).hexdigest()[:16]
    return os.path.join(env.root, "run", "jmap-uploads", digest)


def _blob_id(account_id, payload):
    digest = hashlib.sha256((account_id + "\n").encode() + payload).hexdigest()[:32]
    return "up_" + digest


def _raw_get(port, path, user="alice", password="alice-pass"):
    token = base64.b64encode(f"{user}:{password}".encode()).decode()
    req = (
        f"GET {path} HTTP/1.1\r\n"
        f"Host: 127.0.0.1\r\n"
        f"Authorization: Basic {token}\r\n"
        "Connection: close\r\n"
        "\r\n"
    )
    with socket.create_connection(("127.0.0.1", port), timeout=10) as sock:
        sock.sendall(req.encode())
        chunks = []
        while True:
            try:
                chunk = sock.recv(65536)
            except (ConnectionResetError, OSError):
                break
            if not chunk:
                break
            chunks.append(chunk)
    return b"".join(chunks)


def test_download_message_blob_and_accept(env):
    account_id = _account_id(env)
    status, body = env.post(ALL_CAPS, [["Email/get", {}, "c1"]])
    assert status == 200
    blob_id = body["methodResponses"][0][1]["list"][0]["blobId"]
    assert blob_id.startswith("bl_")
    status, headers, text = http_request(
        18090,
        f"/jmap/download/{account_id}/{blob_id}/message.eml?accept=text",
        "alice",
        "alice-pass",
    )
    assert status == 200
    assert "charset=utf-8" in headers.get("Content-Type", "")
    assert "Synthetic fixture message" in text
    assert headers.get("Content-Disposition") == ('attachment; filename="message.eml"')


def test_upload_expiry_and_non_regular_upload_files(env):
    account_id = _account_id(env)
    directory = _upload_dir(env, account_id)
    os.makedirs(directory, exist_ok=True)
    stale_id = "up_" + "a" * 32
    stale = os.path.join(directory, stale_id)
    with open(stale, "wb") as out:
        out.write(b"expired-upload-payload")
    old = time.time() - 7200
    os.utime(stale, (old, old))

    # An expired upload remains readable until the next upload sweeps it.
    status, _, body = http_request(
        18090,
        f"/jmap/download/{account_id}/{stale_id}/old.txt",
        "alice",
        "alice-pass",
    )
    assert status == 200
    assert body == "expired-upload-payload"

    payload = b"synthetic-blob-expiry-trigger-2026"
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
    assert blob_id == _blob_id(account_id, payload)
    assert not os.path.exists(stale)
    status, _, _ = http_request(
        18090,
        f"/jmap/download/{account_id}/{stale_id}/old.txt",
        "alice",
        "alice-pass",
    )
    assert status == 404

    # A directory masquerading as an upload blob is not a regular file.
    dir_blob = "up_" + "b" * 32
    os.makedirs(os.path.join(directory, dir_blob), exist_ok=True)
    status, _, _ = http_request(
        18090,
        f"/jmap/download/{account_id}/{dir_blob}/dir.txt",
        "alice",
        "alice-pass",
    )
    assert status == 404

    # A leftover partial file at the content-addressed path is repaired by
    # atomic publication, and re-uploading the same payload is idempotent.
    payload = b"synthetic-collision-payload"
    collision = _blob_id(account_id, payload)
    collision_path = os.path.join(directory, collision)
    with open(collision_path, "wb") as out:
        out.write(b"existing")
    try:
        status, _, text = http_request(
            18090,
            f"/jmap/upload/{account_id}/",
            "alice",
            "alice-pass",
            payload,
            content_type="text/plain",
        )
        assert status == 201
        assert collision in text
        status, _, downloaded = http_request(
            18090,
            f"/jmap/download/{account_id}/{collision}/note.txt",
            "alice",
            "alice-pass",
        )
        assert status == 200
        assert downloaded.encode() == payload
    finally:
        os.unlink(collision_path)
        os.rmdir(os.path.join(directory, dir_blob))


def test_download_id_and_filename_validation(env):
    account_id = _account_id(env)
    for blob_id in (
        "bl_short",
        "xx_" + "a" * 32,
        "up_" + "a" * 31,
        "up_" + "a" * 32 + "0",
        "up_" + "g" * 32,
        "",
    ):
        status, _, _ = http_request(
            18090,
            f"/jmap/download/{account_id}/{blob_id}/file.txt",
            "alice",
            "alice-pass",
        )
        assert status == 404

    # Unsafe filename characters must be rejected by jmap_name_is_safe.
    for name in (
        "bad%20name.txt",
        "bad\\name.txt",
        'bad"name.txt',
        "bad<name>.txt",
        "bad>name.txt",
        "bad..name.txt",
        "",
    ):
        raw = _raw_get(
            18090,
            f"/jmap/download/{account_id}/{'up_' + 'c' * 32}/{name}",
        )
        assert b"HTTP/1.1 404" in raw


def test_download_url_and_upload_bound_errors(env):
    account_id = _account_id(env)
    token = base64.b64encode(b"alice:alice-pass").decode()
    auth = f"Authorization: Basic {token}\r\n"

    # Incomplete download URLs and nonexistent message blobs.
    for path in (
        f"/jmap/download/{account_id}",
        f"/jmap/download/{account_id}/{'up_' + 'c' * 32}",
        f"/jmap/download/{account_id}/{'bl_' + 'd' * 32}/missing.eml",
    ):
        assert b"HTTP/1.1 404" in _raw_get(18090, path)

    # Empty and oversized upload bodies are rejected with 413.
    for payload in (b"", b"x" * 20000):
        req = (
            f"POST /jmap/upload/{account_id}/ HTTP/1.1\r\n{auth}"
            f"Content-Length: {len(payload)}\r\nConnection: close\r\n\r\n"
        ).encode() + payload
        with socket.create_connection(("127.0.0.1", 18090), timeout=10) as sock:
            try:
                sock.sendall(req)
            except OSError:
                pass
            chunks = []
            while True:
                try:
                    chunk = sock.recv(65536)
                except OSError:
                    break
                if not chunk:
                    break
                chunks.append(chunk)
            assert b"HTTP/1.1 413" in b"".join(chunks)
