"""Tests for the one-click launcher's configuration handling."""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
from unittest import mock

spec = importlib.util.spec_from_file_location("run_trial", Path(__file__).parent / "windows_bundle" / "run_trial.py")
launcher = importlib.util.module_from_spec(spec)
spec.loader.exec_module(launcher)


class PrepareTests(unittest.TestCase):
    def test_new_configuration_is_relocatable_and_reused(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            data = root / "data"
            def init(command, **_kwargs):
                Path(command[-1]).write_text(json.dumps({"qq": {}, "qr": {}, "onebot": {}}), encoding="utf-8")
            with mock.patch.multiple(launcher, ROOT=root, DATA=data, CONFIG=data / "config.json",
                                     SECRETS=data / "trial-secrets.json", EXE=root / "qqnt_onebot.exe"), \
                 mock.patch.object(launcher.subprocess, "run", side_effect=init) as run:
                credentials = launcher.prepare()
                config_bytes = launcher.CONFIG.read_bytes()
                config = json.loads(config_bytes)
                self.assertEqual(config["qq"]["keystore"], "data/keystore.json")
                self.assertEqual(config["qr"]["file"], "data/qrcode.png")
                self.assertEqual(launcher.prepare(), credentials)
                self.assertEqual(launcher.CONFIG.read_bytes(), config_bytes)
                run.assert_called_once()

    def test_existing_config_without_secrets_is_preserved(self):
        with tempfile.TemporaryDirectory() as temp:
            data = Path(temp)
            config = data / "config.json"
            config.write_text("existing", encoding="utf-8")
            with mock.patch.multiple(launcher, DATA=data, CONFIG=config, SECRETS=data / "trial-secrets.json"):
                with self.assertRaisesRegex(RuntimeError, "configuration was not changed"):
                    launcher.prepare()
            self.assertEqual(config.read_text(encoding="utf-8"), "existing")


if __name__ == "__main__":
    unittest.main()
