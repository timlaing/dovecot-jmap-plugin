# The MIT License (MIT)
#
# Copyright (c) 2026 Tim Laing
"""Synthetic CORS allowlist tests (container-only, no real mail)."""

import json
import socket
import time

from conftest import _send_raw, http_request, wait_port

ALLOWED = "https://client.example.invalid"
ALLOWED_PORT = "https://app.example.invalid:8443"
ALLOWED_IPV6 = "https://[::1]:8443"
DISALLOWED = "https://evil.example.invalid"


def _header(headers, name):
    lower = name.lower()
    for key, value in headers.items():
        if key.lower() == lower:
            return value
    return None


def _has_cors(headers):
    return any(key.lower().startswith("access-control-") for key in headers)


def _raw_headers(raw):
    head = raw.split(b"\r\n\r\n", 1)[0].decode("latin-1")
    return dict(line.split(": ", 1) for line in head.split("\r\n")[1:] if ": " in line)


def _preflight(port, path, origin=None):
    headers = {
        "Access-Control-Request-Method": "POST",
        "Access-Control-Request-Headers": "authorization,content-type",
    }
    if origin is not None:
        headers["Origin"] = origin
    return http_request(port, path, method="OPTIONS", headers=headers)


def _assert_preflight_headers(headers, origin):
    assert _header(headers, "Access-Control-Allow-Origin") == origin
    assert _header(headers, "Access-Control-Allow-Credentials") == "true"
    assert "Origin" in (_header(headers, "Vary") or "")
    methods = _header(headers, "Access-Control-Allow-Methods") or ""
    assert {"GET", "POST", "OPTIONS"}.issubset({item.strip() for item in methods.split(",")})
    allowed_headers = _header(headers, "Access-Control-Allow-Headers") or ""
    assert {"Authorization", "Content-Type"}.issubset(
        {item.strip() for item in allowed_headers.split(",")}
    )
    max_age = int(_header(headers, "Access-Control-Max-Age"))
    assert 0 < max_age <= 600


def test_preflight_allowed_origin(env):
    for port, path, origin in (
        (18090, "/.well-known/jmap", ALLOWED),
        (18090, "/jmap/", ALLOWED),
        (18090, "/jmap/session", ALLOWED_PORT),
        (18090, "/jmap/session", ALLOWED_IPV6),
        (18090, "/jmap/upload/acc_x/", ALLOWED),
    ):
        status, headers, _ = _preflight(port, path, origin)
        assert status == 204, (port, path, status)
        _assert_preflight_headers(headers, origin)
        assert "*" not in (_header(headers, "Access-Control-Allow-Origin") or "")


def test_preflight_fail_closed(env):
    for port in (18090, 18091):
        for path in ("/.well-known/jmap", "/jmap/"):
            for origin in (
                None,
                DISALLOWED,
                "*",
                "http://client.example.invalid",
                ALLOWED + "/",
                "https://" + ALLOWED.split("//")[1] + ":9443",
            ):
                status, headers, _ = _preflight(port, path, origin)
                assert status in (400, 405), (port, path, origin, status)
                assert not _has_cors(headers), (port, path, origin, headers)
                assert "Origin" in (_header(headers, "Vary") or "")

    # An allowed origin cannot preflight an unrelated path (no preflight
    # Allow-Methods/Allow-Headers on the 405 error response).
    status, headers, _ = _preflight(18090, "/other", ALLOWED)
    assert status in (400, 405)
    assert _header(headers, "Access-Control-Allow-Methods") is None
    assert _header(headers, "Access-Control-Allow-Headers") is None


def test_allowed_origin_success_and_error_responses(env):
    for origin in (ALLOWED, ALLOWED_PORT, ALLOWED_IPV6):
        # 302 well-known redirect
        status, headers, _ = http_request(
            18090,
            "/.well-known/jmap",
            "alice",
            "alice-pass",
            headers={"Origin": origin},
        )
        assert status == 302
        assert _header(headers, "Access-Control-Allow-Origin") == origin
        assert _header(headers, "Access-Control-Allow-Credentials") == "true"

        # 200 authenticated session
        status, headers, text = http_request(
            18090,
            "/jmap/session",
            "alice",
            "alice-pass",
            headers={"Origin": origin},
        )
        assert status == 200
        assert _header(headers, "Access-Control-Allow-Origin") == origin

        # 200 SSE stream
        account_id = json.loads(text)["primaryAccounts"]["urn:ietf:params:jmap:mail"]
        status, headers, text = http_request(
            18090,
            f"/jmap/eventsource/{account_id}",
            "alice",
            "alice-pass",
            headers={"Origin": origin},
        )
        assert status == 200
        assert "event: state" in text
        assert _header(headers, "Access-Control-Allow-Origin") == origin

        # 401 unauthenticated
        status, headers, _ = http_request(18090, "/jmap/session", headers={"Origin": origin})
        assert status == 401
        assert _header(headers, "Access-Control-Allow-Origin") == origin

        # 400 malformed body
        status, headers, _ = http_request(
            18090,
            "/jmap/",
            "alice",
            "alice-pass",
            "{not json",
            headers={"Origin": origin},
        )
        assert status == 400
        assert _header(headers, "Access-Control-Allow-Origin") == origin

        # 404 unknown account stream and 503 disabled worker
        status, headers, _ = http_request(
            18090,
            "/jmap/eventsource/acc_unknown",
            "alice",
            "alice-pass",
            headers={"Origin": origin},
        )
        assert status == 404
        assert _header(headers, "Access-Control-Allow-Origin") == origin

        status, headers, _ = http_request(
            18091,
            "/jmap/session",
            "alice",
            "alice-pass",
            headers={"Origin": origin},
        )
        assert status == 503
        assert _header(headers, "Access-Control-Allow-Origin") == origin


def test_disallowed_origin_error_responses_have_no_cors(env):
    for path in ("/jmap/session", "/jmap/"):
        status, headers, _ = http_request(18090, path, headers={"Origin": DISALLOWED})
        assert status in (400, 401)
        assert not _has_cors(headers)
    status, headers, _ = http_request(18090, "/jmap/session")
    assert status == 401
    assert not _has_cors(headers)


def test_default_empty_setting_disables_cors(env):
    # Port 18092 uses the default empty jmap_cors_origins.
    status, headers, _ = _preflight(18092, "/jmap/", ALLOWED)
    assert status in (400, 405)
    assert not _has_cors(headers)
    status, headers, _ = http_request(
        18092, "/jmap/session", "alice", "alice-pass", headers={"Origin": ALLOWED}
    )
    assert status == 503
    assert not _has_cors(headers)


def test_early_parse_errors_best_effort_cors(env):
    # Malformed header name after an allowed Origin: pre-parse 400.
    raw = _send_raw(
        18090,
        f"GET /jmap/session HTTP/1.1\r\nOrigin: {ALLOWED}\r\nBad Name: x\r\n\r\n",
    )
    assert b"HTTP/1.1 400" in raw
    headers = _raw_headers(raw)
    assert _header(headers, "Access-Control-Allow-Origin") == ALLOWED
    assert _header(headers, "Access-Control-Allow-Credentials") == "true"
    assert "Origin" in (_header(headers, "Vary") or "")

    # Too many headers after an allowed Origin: pre-parse 400.
    many = "".join(f"X-Pad-{i}: v\r\n" for i in range(70))
    raw = _send_raw(
        18090,
        f"GET /jmap/session HTTP/1.1\r\nOrigin: {ALLOWED_IPV6}\r\n{many}\r\n",
    )
    assert b"HTTP/1.1 400" in raw
    assert _header(_raw_headers(raw), "Access-Control-Allow-Origin") == ALLOWED_IPV6

    # Oversized declared body with an allowed Origin: 413 parse bound.
    raw = _send_raw(
        18090,
        f"POST /jmap/ HTTP/1.1\r\nOrigin: {ALLOWED}\r\nContent-Length: 20000\r\n\r\n",
    )
    assert b"HTTP/1.1 413" in raw
    assert _header(_raw_headers(raw), "Access-Control-Allow-Origin") == ALLOWED

    # Disallowed origin on the same malformed framing fails closed.
    raw = _send_raw(
        18090,
        f"GET /jmap/session HTTP/1.1\r\nOrigin: {DISALLOWED}\r\nBad Name: x\r\n\r\n",
    )
    assert b"HTTP/1.1 400" in raw
    assert not _has_cors(_raw_headers(raw))


def test_early_timeout_best_effort_cors(env):
    # Incomplete request with an allowed Origin hits the 11s idle timeout.
    raw = _send_raw(
        18090,
        f"GET /jmap/session HTTP/1.1\r\nOrigin: {ALLOWED_PORT}\r\nX-Partial: yes\r\n",
        pause=11.0,
    )
    assert b"HTTP/1.1 408" in raw
    headers = _raw_headers(raw)
    assert _header(headers, "Access-Control-Allow-Origin") == ALLOWED_PORT
    assert _header(headers, "Access-Control-Allow-Credentials") == "true"


def test_accept_limit_503_doc_exception(env):
    # accept() writes the concurrency-limit 503 before reading any request
    # bytes; per documentation it carries Vary: Origin only.
    sockets = []
    try:
        for _ in range(70):
            sock = socket.create_connection(("127.0.0.1", 18090), timeout=5)
            sock.sendall((f"GET /jmap/session HTTP/1.1\r\nOrigin: {ALLOWED}\r\n").encode())
            sockets.append(sock)
        time.sleep(0.3)
        raw = _send_raw(
            18090,
            f"GET /jmap/session HTTP/1.1\r\nOrigin: {ALLOWED}\r\nConnection: close\r\n\r\n",
        )
        assert b"HTTP/1.1 503" in raw
        headers = _raw_headers(raw)
        assert "Origin" in (_header(headers, "Vary") or "")
        assert not _has_cors(headers)
    finally:
        for sock in sockets:
            sock.close()


def test_ambiguous_origin_across_reads_fails_closed(env):
    # First TCP segment carries an allowed Origin; a second segment adds a
    # conflicting Origin plus a malformed header. Pre-parse fallback must
    # re-scan received bytes and emit no CORS headers.
    with socket.create_connection(("127.0.0.1", 18090), timeout=10) as sock:
        sock.sendall(f"GET /jmap/session HTTP/1.1\r\nOrigin: {ALLOWED}\r\n".encode())
        time.sleep(0.05)
        sock.sendall(f"Origin: {DISALLOWED}\r\nBad Name: x\r\n\r\n".encode())
        chunks = []
        while True:
            chunk = sock.recv(65536)
            if not chunk:
                break
            chunks.append(chunk)
        raw = b"".join(chunks)
    assert b"HTTP/1.1 400" in raw
    assert not _has_cors(_raw_headers(raw))


def test_malformed_header_blocks_no_use_after_free(env):
    # AddressSanitizer regression: JMAP_HTTP_ERROR destroys conn and its pool
    # before exiting conn_input; no write may follow conn_destroy().
    for payload in (
        f"GET /jmap/session HTTP/1.1\r\nOrigin: {ALLOWED}\r\nBad Name: x\r\n\r\n",
        "GET /jmap/session HTTP/1.1\r\nX-Invalid Name: v\r\n\r\n",
        "GET /jmap/session HTTP/1.1\r\n" + "X-H: v\r\n" * 70 + "\r\n",
        "POST /jmap/ HTTP/1.1\r\nContent-Length: 20000\r\n\r\n",
    ):
        raw = _send_raw(18090, payload)
        assert b"HTTP/1.1 400" in raw or b"HTTP/1.1 413" in raw
    assert env.worker.poll() is None
    assert wait_port(18090)
