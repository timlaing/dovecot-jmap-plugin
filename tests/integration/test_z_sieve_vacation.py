# The MIT License (MIT)
#
# Copyright (c) 2026 Tim Laing
"""Verify the Pigeonhole delivery backend in the synthetic Docker fixture."""

import os
from pathlib import Path
import subprocess

import pytest

from conftest import BUILD_DIR, stop_proc, wait_port


def test_sieve_vacation_delivers_once(env):
    if not Path("/usr/lib/dovecot/modules/lib90_sieve_plugin.so").is_file():
        pytest.skip("Dovecot Pigeonhole Sieve plugin is not installed")

    mail_root = Path(env.mail_root)
    script = mail_root / "bob" / "jmap-vacation.sieve"
    script.write_text(
        'require "vacation";\n'
        'vacation :subject "Synthetic vacation reply" "Synthetic away message.";\n',
        encoding="utf-8",
    )
    os.chown(script, 1001, 1001)
    conf = Path(env.root) / "dovecot-vacation.conf"
    conf.write_text(
        Path(env.conf).read_text(encoding="utf-8") + "protocol lda {\n"
        "  mail_plugins {\n"
        "    sieve = yes\n"
        "  }\n"
        "}\n"
        "sieve_script jmap_vacation {\n"
        "  type = before\n"
        f"  path = {mail_root}/%{{user}}/jmap-vacation.sieve\n"
        "}\n"
        "submission_host = 127.0.0.1:2526\n"
        "postmaster_address = postmaster@example.invalid\n",
        encoding="utf-8",
    )
    capture = Path(env.root) / "vacation-reply.eml"
    sink = subprocess.Popen([os.path.join(BUILD_DIR, "smtp-sink"), "2526", str(capture)])
    try:
        assert wait_port(2526), "vacation SMTP sink did not start"
        for message_id in ("vacation-first", "vacation-repeat"):
            subprocess.run(
                [
                    "/usr/lib/dovecot/dovecot-lda",
                    "-c",
                    str(conf),
                    "-d",
                    "bob",
                    "-f",
                    "sender@example.invalid",
                    "-a",
                    "bob@example.invalid",
                ],
                input=(
                    "From: sender@example.invalid\r\n"
                    "To: bob@example.invalid\r\n"
                    f"Message-ID: <{message_id}@example.invalid>\r\n"
                    "Subject: Synthetic incoming message\r\n\r\n"
                    "Synthetic body.\r\n"
                ),
                text=True,
                check=True,
                timeout=15,
            )
            if message_id == "vacation-first":
                reply = capture.read_text(encoding="utf-8")
                assert "Subject: Synthetic vacation reply" in reply
                assert "Synthetic away message." in reply
                capture.unlink()
            else:
                assert not capture.exists(), "duplicate delivery sent a second reply"
    finally:
        stop_proc(sink)
