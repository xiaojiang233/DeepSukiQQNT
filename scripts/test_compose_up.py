import importlib.util
import json
from pathlib import Path
import tempfile
import types
import unittest
from unittest import mock

spec = importlib.util.spec_from_file_location("compose_up", Path(__file__).with_name("compose_up.py"))
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class ComposeSetupTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.data = self.root / "deploy" / "qqnt" / "data"
        self.config = self.data / "config.json"
        self.env = self.root / ".env.stack"
        self.patches = [mock.patch.object(module, "ROOT", self.root), mock.patch.object(module, "DATA", self.data),
                        mock.patch.object(module, "CONFIG", self.config), mock.patch.object(module, "ENV_FILE", self.env),
                        mock.patch.object(module.platform, "machine", return_value="x86_64")]
        if hasattr(module.os, "geteuid"):
            self.patches.append(mock.patch.object(module.os, "geteuid", return_value=0))
        for patch in self.patches:
            patch.start()
        self.addCleanup(self.tmp.cleanup)
        for patch in self.patches:
            self.addCleanup(patch.stop)
        self.commands = []

    def run_command(self, command, **kwargs):
        self.commands.append(command)
        if "--env-file" in command:
            for key in module.KEYS:
                self.assertNotIn(key, kwargs["env"])
        if command[-2:] == ["version", "--short"]:
            return types.SimpleNamespace(stdout="2.30.0")
        if "--init-config" in command:
            path = self.data / Path(command[-1]).name
            path.write_text(json.dumps({"qq": {"guid": "device-kept"}, "onebot": {"endpoints": []}}))
        return types.SimpleNamespace(stdout="")

    def test_new_setup_and_restart_preserve_configuration(self):
        with mock.patch.object(module.subprocess, "run", side_effect=self.run_command):
            self.assertEqual(module.main(), 0)
            original = self.config.read_bytes()
            env = module.read_env(self.env)
            config = json.loads(original)
            self.assertEqual(config["qq"]["guid"], "device-kept")
            self.assertEqual(module.endpoint_token(config), env["DEEPSUKI_ONEBOT_TOKEN"])
            self.assertEqual(module.main(), 0)
        self.assertEqual(self.config.read_bytes(), original)
        self.assertEqual(sum("--init-config" in cmd for cmd in self.commands), 1)
        self.assertEqual(sum("--check-config" in cmd for cmd in self.commands), 2)

    def test_existing_configuration_reuses_token_without_rewrite(self):
        self.data.mkdir(parents=True)
        token = "existing_token_1234567890"
        self.config.write_text(json.dumps(module.prepare_config({"qq": {"guid": "unchanged"}, "onebot": {}}, token)))
        original = self.config.read_bytes()
        with mock.patch.object(module.subprocess, "run", side_effect=self.run_command):
            self.assertEqual(module.main(), 0)
        self.assertEqual(self.config.read_bytes(), original)
        self.assertEqual(module.read_env(self.env)["DEEPSUKI_ONEBOT_TOKEN"], token)
        self.assertFalse(any("--init-config" in cmd for cmd in self.commands))

    def test_conflicting_existing_token_stops_before_docker_run(self):
        self.data.mkdir(parents=True)
        self.config.write_text(json.dumps(module.prepare_config({"onebot": {}}, "existing_token_1234567890")))
        module.create_env(self.env, None)
        original = self.config.read_bytes()
        with mock.patch.object(module.subprocess, "run", side_effect=self.run_command):
            with self.assertRaisesRegex(ValueError, "不一致"):
                module.main()
        self.assertEqual(self.config.read_bytes(), original)
        self.assertFalse(any("--init-config" in cmd or "up" in cmd for cmd in self.commands))

    def test_incompatible_existing_config_is_not_changed(self):
        self.data.mkdir(parents=True)
        self.config.write_text(json.dumps({"qq": {"guid": "unchanged"}, "onebot": {"endpoints": []}}))
        original = self.config.read_bytes()
        with mock.patch.object(module.subprocess, "run", side_effect=self.run_command):
            with self.assertRaisesRegex(ValueError, "配置未被修改"):
                module.main()
        self.assertEqual(self.config.read_bytes(), original)
        self.assertFalse(self.env.exists())


if __name__ == "__main__":
    unittest.main()
