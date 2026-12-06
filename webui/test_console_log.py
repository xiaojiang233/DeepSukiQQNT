"""Tests for unified colored console logging and highlighted WebUI login banners."""
from __future__ import annotations

import contextlib
import io
import os
from pathlib import Path
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import console_log  # noqa: E402


class ConsoleLogTests(unittest.TestCase):
    def test_format_console_line_plain_and_colored(self) -> None:
        plain = console_log.format_console_line(
            "webui", "ready", console_log.logging.INFO, use_color=False, timestamp="12:34:56"
        )
        self.assertEqual(plain, "12:34:56 [webui] ready")
        self.assertNotIn("\x1b[", plain)

        colored_ok = console_log.format_console_line(
            "deploy", "up", console_log.SUCCESS_LEVEL, use_color=True, timestamp="12:34:56"
        )
        self.assertIn("\x1b[1;32m[deploy]\x1b[0m", colored_ok)

        colored_err = console_log.format_console_line(
            "webui", "failed", console_log.logging.ERROR, use_color=True, timestamp="12:34:56"
        )
        self.assertIn("\x1b[1;31m[webui]\x1b[0m", colored_err)
        self.assertIn("\x1b[1;31mfailed\x1b[0m", colored_err)

    def test_logger_routes_stdout_and_stderr(self) -> None:
        out, err = io.StringIO(), io.StringIO()
        logger = console_log.get_logger("test.unified", tag="webui", force_color=False)
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            logger.info("started")
            logger.success("ok")
            logger.warning("caution")
            logger.error("boom")
        self.assertIn("[webui] started", out.getvalue())
        self.assertIn("[webui] ok", out.getvalue())
        self.assertIn("[webui] caution", err.getvalue())
        self.assertIn("[webui] boom", err.getvalue())
        self.assertNotIn("boom", out.getvalue())

    def test_env_color_overrides(self) -> None:
        fake_tty = io.StringIO()
        fake_tty.isatty = lambda: True  # type: ignore[method-assign]
        with mock.patch.dict(os.environ, {"NO_COLOR": "1", "CLICOLOR_FORCE": "1"}, clear=False):
            self.assertFalse(console_log.stream_supports_color(fake_tty))
        with mock.patch.dict(os.environ, {"NO_COLOR": "", "CLICOLOR_FORCE": "1"}, clear=False):
            self.assertTrue(console_log.stream_supports_color(io.StringIO()))

    def test_login_card_highlights_password_or_env_file_without_leaking_secrets(self) -> None:
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            console_log.print_webui_login_card(
                url="http://127.0.0.1:6099",
                password="local-trial-password",
                secret_file="data/trial-secrets.json",
                force_color=True,
            )
        rendered = buf.getvalue()
        self.assertIn("http://127.0.0.1:6099", rendered)
        self.assertIn("\x1b[30;103m local-trial-password \x1b[0m", rendered)
        self.assertIn("data/trial-secrets.json", rendered)
        self.assertNotIn("无需用户名", rendered)

        env_buf = io.StringIO()
        with contextlib.redirect_stdout(env_buf):
            console_log.print_webui_login_card(
                url="http://127.0.0.1:6099",
                password="stack-admin-password",
                env_file=".env.stack",
                force_color=False,
            )
        env_rendered = env_buf.getvalue()
        self.assertIn("stack-admin-password", env_rendered)
        self.assertIn(".env.stack (DEEPSUKI_WEBUI_PASSWORD)", env_rendered)
        self.assertNotIn("\x1b[", env_rendered)


if __name__ == "__main__":
    unittest.main()
