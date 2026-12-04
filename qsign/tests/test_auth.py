import importlib.util
import os
from pathlib import Path
from types import SimpleNamespace
import unittest
import json
import tempfile
import threading
import urllib.error
import urllib.request
from http.server import ThreadingHTTPServer

SERVER = Path(__file__).resolve().parents[1] / "qsign_server.py"
os.environ["DEEPSUKI_QSIGN_API_TOKEN"] = "fixture-signing-key"
spec = importlib.util.spec_from_file_location("signing_server", SERVER)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class AuthenticationTests(unittest.TestCase):
    def test_bearer_required(self):
        for header in ("", "Bearer wrong", "Bearer \u00e9", "fixture-signing-key"):
            self.assertFalse(module.Handler._authorized(SimpleNamespace(headers={"Authorization": header})))
        self.assertTrue(module.Handler._authorized(SimpleNamespace(headers={"Authorization": "Bearer fixture-signing-key"})))

    def test_missing_key_keeps_auth_optional(self):
        previous = module.API_TOKEN
        try:
            module.API_TOKEN = ""
            self.assertTrue(module.Handler._authorized(SimpleNamespace(headers={})))
        finally:
            module.API_TOKEN = previous

    def test_management_auth_is_independent_and_disabled_without_key(self):
        previous = module.MANAGEMENT_TOKEN
        try:
            module.MANAGEMENT_TOKEN = ""
            self.assertFalse(module.Handler._management_authorized(SimpleNamespace(headers={})))
            module.MANAGEMENT_TOKEN = "fixture-admin-key"
            self.assertFalse(module.Handler._management_authorized(SimpleNamespace(headers={"Authorization": "Bearer fixture-signing-key"})))
            self.assertTrue(module.Handler._management_authorized(SimpleNamespace(headers={"Authorization": "Bearer fixture-admin-key"})))
        finally:
            module.MANAGEMENT_TOKEN = previous


class ManagementConfigTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.old_path, self.old_token = module.MANAGEMENT_CONFIG, module.MANAGEMENT_TOKEN
        module.MANAGEMENT_CONFIG = str(Path(self.tmp.name) / "settings.json")
        module.MANAGEMENT_TOKEN = "fixture-admin-key"
        self.http = ThreadingHTTPServer(("127.0.0.1", 0), module.Handler)
        self.thread = threading.Thread(target=self.http.serve_forever, daemon=True)
        self.thread.start()

    def tearDown(self):
        self.http.shutdown()
        self.http.server_close()
        self.thread.join()
        module.MANAGEMENT_CONFIG, module.MANAGEMENT_TOKEN = self.old_path, self.old_token
        self.tmp.cleanup()

    def request(self, endpoint, body=None, token="fixture-admin-key"):
        headers = {"Authorization": "Bearer " + token, "Content-Type": "application/json"}
        data = None if body is None else json.dumps(body).encode()
        req = urllib.request.Request(f"http://127.0.0.1:{self.http.server_port}/management/v1/{endpoint}",
                                     data=data, headers=headers)
        with urllib.request.urlopen(req, timeout=3) as response:
            return json.load(response)

    def test_configuration_requires_management_key_and_detects_conflict(self):
        with self.assertRaises(urllib.error.HTTPError) as denied:
            self.request("config", token="fixture-signing-key")
        self.assertEqual(denied.exception.code, 401)
        current = self.request("config")
        current["settings"]["max_workers"] = 8
        self.assertTrue(self.request("validate", current)["restart_required"])
        self.assertEqual(self.request("save", current)["settings"]["max_workers"], 8)
        with self.assertRaises(urllib.error.HTTPError) as conflict:
            self.request("save", current)
        self.assertEqual(conflict.exception.code, 409)
        self.assertEqual(self.request("config")["settings"]["max_workers"], 8)


if __name__ == "__main__":
    unittest.main()
