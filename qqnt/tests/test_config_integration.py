"""Exercise configuration generation and validation without network access."""
import json
import pathlib
import os
import subprocess
import sys
import tempfile
import unittest

EXE = sys.argv.pop(1)


class ConfigIntegration(unittest.TestCase):
    def test_template_and_validation(self):
        with tempfile.TemporaryDirectory() as temp:
            env = dict(os.environ)
            env.pop("DEEPSUKI_QSIGN_API_TOKEN", None)
            path = pathlib.Path(temp) / "config.json"
            created = subprocess.run([EXE, "--init-config", str(path)], env=env, capture_output=True, timeout=10)
            self.assertEqual(created.returncode, 0, created.stderr)
            data = json.loads(path.read_text(encoding="utf-8"))
            self.assertEqual(len(data["onebot"]["endpoints"]), 4)
            checked = subprocess.run([EXE, "--config", str(path), "--check-config"], env=env, capture_output=True, timeout=10)
            self.assertEqual(checked.returncode, 0, checked.stderr)
            self.assertEqual(data["qq"]["sign_api_key"], "")
            data["qq"]["sign_api_key"] = "bad\nheader"
            path.write_text(json.dumps(data), encoding="utf-8")
            rejected = subprocess.run([EXE, "--config", str(path), "--check-config"], env=env, capture_output=True, timeout=10)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertNotIn(b"bad", rejected.stderr)
            env["DEEPSUKI_QSIGN_API_TOKEN"] = "fixture-override"
            checked = subprocess.run([EXE, "--config", str(path), "--check-config"], env=env, capture_output=True, timeout=10)
            self.assertEqual(checked.returncode, 0, checked.stderr)
            data["onebot"]["endpoints"][0]["port"] = 99999
            path.write_text(json.dumps(data), encoding="utf-8")
            checked = subprocess.run([EXE, "--config", str(path), "--check-config"], env=env, capture_output=True, timeout=10)
            self.assertNotEqual(checked.returncode, 0)
            self.assertIn(b"port", checked.stderr)


if __name__ == "__main__":
    unittest.main()
