# The MIT License (MIT)
#
# Copyright (c) 2026 Tim Laing
"""Additional synthetic HTTP worker edge-case coverage."""

import base64
import socket
import time


def _send_raw(port, data, pause=0.0):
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


def _auth():
    token = base64.b64encode(b"alice:alice-pass").decode()
    return f"Authorization: Basic {token}\r\n"


def test_worker_method_and_size_limits(env):
    # Unsupported HTTP method is rejected by the HTTP parser (400).
    raw = _send_raw(
        18090,
        f"PUT /jmap/ HTTP/1.1\r\n{_auth()}Content-Length: 0\r\nConnection: close\r\n\r\n",
    )
    assert b"HTTP/1.1 400" in raw

    # Body larger than jmap_max_request_size (4096) -> 413.
    raw = _send_raw(
        18090,
        (
            f"POST /jmap/ HTTP/1.1\r\n{_auth()}Content-Length: 5000\r\nConnection: close\r\n\r\n"
        ).encode()
        + b"x" * 5000,
    )
    assert b"HTTP/1.1 413" in raw

    # Trailing bytes beyond the body + max body size are rejected; the client
    # keeps writing after close, which must not SIGPIPE the worker.
    raw = _send_raw(
        18090,
        (
            f"POST /jmap/ HTTP/1.1\r\n{_auth()}Content-Length: 5\r\nConnection: close\r\n\r\n"
        ).encode()
        + b"x" * 20000,
    )
    assert b"HTTP/1.1 400" in raw


def test_worker_connection_limit(env):
    # Open more connections than jmap_max_concurrent_requests (64) and leave
    # them waiting for headers; the worker must fail closed with 503.
    sockets = []
    try:
        for _ in range(70):
            sock = socket.create_connection(("127.0.0.1", 18090), timeout=5)
            sock.sendall(b"GET /jmap/session HTTP/1.1\r\n")
            sockets.append(sock)
        time.sleep(0.3)
        raw = _send_raw(
            18090,
            f"GET /jmap/session HTTP/1.1\r\n{_auth()}Connection: close\r\n\r\n",
        )
        assert b"HTTP/1.1 503" in raw
        assert b"Too Many Requests" in raw
    finally:
        for sock in sockets:
            sock.close()


def test_worker_idle_timeout_and_abort(env):
    # Incomplete request headers hit the idle timeout callback (408).
    raw = _send_raw(
        18090,
        "GET /jmap/session HTTP/1.1\r\nX-Incomplete: yes\r\n",
        pause=11.0,
    )
    assert b"HTTP/1.1 408" in raw

    # Aborting while the request is being read must not leak connections.
    for _ in range(5):
        with socket.create_connection(("127.0.0.1", 18090), timeout=5) as sock:
            sock.sendall(b"POST /jmap/ HTTP/1.1\r\n")
            sock.close()
