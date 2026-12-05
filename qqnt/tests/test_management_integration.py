"""Isolated black-box test of the optional QQNT management listener."""
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time
import unittest
import urllib.error
import urllib.request


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


@unittest.skipUnless(os.environ.get("QQNT_ONEBOT_BIN"), "set QQNT_ONEBOT_BIN to the built executable")
class ManagementIntegrationTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = Path(self.tmp.name) / "config.json"
        self.port, endpoint_port = free_port(), free_port()
        self.config = {"onebot": {"endpoints": [{"name": "api", "type": "http",
                        "host": "127.0.0.1", "port": endpoint_port, "access_token": "fixture-onebot"}]},
                       "qq": {"guid": "00112233445566778899aabbccddeeff", "msf_host": "127.0.0.1",
                              "msf_port": 9, "sign_url": "http://127.0.0.1:9/sign", "auto_login": False},
                       "qr": {"file": str(Path(self.tmp.name) / "qr.png")}}
        self.path.write_text(json.dumps(self.config), encoding="utf-8")
        env = dict(os.environ, DEEPSUKI_QQNT_MANAGEMENT_TOKEN="fixture-management-token",
                   DEEPSUKI_QQNT_MANAGEMENT_PORT=str(self.port))
        args = [os.environ["QQNT_ONEBOT_BIN"], "--config", str(self.path)]
        if self._testMethodName == "test_suki_startup_override_is_respected":
            args.append("--no-suki-command")
        if self._testMethodName == "test_status_reports_redacted_startup_override":
            args.extend(["--sign-url", "http://127.0.0.1:10/sign?token=fixture-secret"])
        self.proc = subprocess.Popen(args,
                                     cwd=self.tmp.name, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            try:
                self.request("status")
                break
            except (urllib.error.URLError, TimeoutError):
                if self.proc.poll() is not None:
                    self.fail("qqnt_onebot exited before management listener became available")
                time.sleep(.05)
        else:
            self.fail("management listener did not start")

    def tearDown(self):
        self.proc.terminate()
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait(timeout=5)
        self.tmp.cleanup()

    def request(self, action, data=None, token="fixture-management-token"):
        headers = {"Authorization": "Bearer " + token} if token else {}
        body = None if data is None else json.dumps(data).encode()
        if body is not None:
            headers["Content-Type"] = "application/json"
        req = urllib.request.Request(f"http://127.0.0.1:{self.port}/management/{action}", data=body, headers=headers)
        with urllib.request.urlopen(req, timeout=2) as response:
            return json.load(response)

    def test_management_logs_are_structured_and_exclude_credentials(self):
        for _ in range(50):
            data = self.request("logs")["data"]
            if data["items"]:
                break
            time.sleep(.1)
        self.assertGreater(len(data["items"]), 0)
        event = data["items"][-1]
        self.assertIn("time_ms", event)
        self.assertEqual(event["source"], "qqnt")
        self.assertEqual(event["category"], "session")
        self.assertIn("sequence", event)
        self.assertNotIn("fixture-onebot", json.dumps(data))
        self.assertNotIn("fixture-management-token", json.dumps(data))

    def test_config_auth_redaction_validation_and_save(self):
        with self.assertRaises(urllib.error.HTTPError) as unauthorized:
            self.request("config", token="")
        self.assertEqual(unauthorized.exception.code, 401)
        current = self.request("config")["data"]
        self.assertTrue(current["endpoints"][0]["access_token_set"])
        self.assertNotIn("access_token", current["endpoints"][0])
        current["endpoints"][0]["port"] = free_port()
        self.assertTrue(self.request("validate", current)["data"]["valid"])
        self.assertEqual(self.request("save", current)["status"], "ok")
        stored = json.loads(self.path.read_text(encoding="utf-8"))
        self.assertEqual(stored["qq"]["guid"], self.config["qq"]["guid"])
        self.assertEqual(stored["onebot"]["endpoints"][0]["access_token"], "fixture-onebot")
        self.assertEqual(self.request("save", current)["status"], "failed")

    def test_management_listener_survives_failed_login(self):
        time.sleep(.5)
        self.assertIsNone(self.proc.poll())
        self.assertEqual(self.request("status")["status"], "ok")

    def test_status_reports_effective_sign_url_without_secrets(self):
        result = self.request("status")["data"]
        self.assertEqual(result["sign_url"], "http://127.0.0.1:9/sign")
        self.assertFalse(result["sign_url_from_cli"])
        self.assertFalse(result["sign_url_hidden"])

    def test_status_reports_redacted_startup_override(self):
        result = self.request("status")["data"]
        self.assertEqual(result["sign_url"], "http://127.0.0.1:10/sign")
        self.assertTrue(result["sign_url_from_cli"])
        self.assertTrue(result["sign_url_hidden"])
        self.assertNotIn("fixture-secret", json.dumps(result))

    def test_logout_can_leave_login_idle(self):
        self.assertEqual(self.request("logout", {"start_login": False})["status"], "ok")
        time.sleep(.1)
        self.assertEqual(self.request("status")["data"]["state"], "idle")

    def test_sign_setting_save_preserves_endpoints_and_device(self):
        current = self.request("config")["data"]
        payload = {"revision": current["revision"], "endpoints": current["endpoints"],
                   "sign_url": "http://127.0.0.1:18080/sign", "sign_api_key": "fixture-new-key"}
        self.assertTrue(self.request("validate", payload)["data"]["valid"])
        self.assertEqual(self.request("save", payload)["status"], "ok")
        stored = json.loads(self.path.read_text(encoding="utf-8"))
        self.assertEqual(stored["qq"]["guid"], self.config["qq"]["guid"])
        self.assertEqual(stored["qq"]["sign_url"], "http://127.0.0.1:18080/sign")
        self.assertEqual(stored["onebot"]["endpoints"][0]["access_token"], "fixture-onebot")
        self.assertEqual(self.request("save", payload)["status"], "failed")

    def test_suki_setting_is_saved_and_applied_immediately(self):
        current = self.request("suki")["data"]
        self.assertTrue(current["active"])
        payload = {"revision": current["revision"], "enabled": False}
        result = self.request("suki/save", payload)["data"]
        self.assertFalse(result["active"])
        self.assertFalse(json.loads(self.path.read_text(encoding="utf-8"))["qq"]["suki_command"])
        self.assertEqual(self.request("suki/save", payload)["status"], "failed")
        result = self.request("suki/save", {"revision": result["revision"], "enabled": True})["data"]
        self.assertTrue(result["active"])

    def test_suki_startup_override_is_respected(self):
        current = self.request("suki")["data"]
        self.assertTrue(current["forced_off"])
        self.assertFalse(current["active"])
        result = self.request("suki/save", {"revision": current["revision"], "enabled": True})
        self.assertEqual(result["status"], "failed")
        self.assertNotIn("suki_command", json.loads(self.path.read_text(encoding="utf-8"))["qq"])


if __name__ == "__main__":
    unittest.main()
