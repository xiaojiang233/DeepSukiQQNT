import importlib.util
import os
from pathlib import Path
from types import SimpleNamespace
import unittest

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


if __name__ == "__main__":
    unittest.main()
