import importlib.util
import os
from pathlib import Path
from types import SimpleNamespace
from unittest import mock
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


class SecurityStateTests(unittest.TestCase):
    def test_channel_close_preserves_device_security_state(self):
        with tempfile.TemporaryDirectory() as tmp:
            previous = module.BASE_DATA_DIR
            module.BASE_DATA_DIR = tmp
            try:
                pool = module.WorkerPool()
                machine = "0" * 31 + "1"
                worker = pool.get(machine)
                directory = Path(worker.data_dir)
                directory.mkdir()
                state = directory / "security_data"
                state.write_bytes(b"synthetic security state")
                pool.close_worker(machine)
                self.assertIsNone(pool.get(machine, create=False))
                self.assertEqual(state.read_bytes(), b"synthetic security state")
                replacement = pool.get(machine)
                self.assertEqual(Path(replacement.data_dir), directory)
                self.assertEqual(state.read_bytes(), b"synthetic security state")
                pool.close_all()
            finally:
                module.BASE_DATA_DIR = previous


class WorkerIdentityTests(unittest.TestCase):
    def test_identity_transition_restarts_worker_without_erasing_state(self):
        worker = module.WorkerHandle("0" * 32)
        worker.initialized = True
        worker.cur_uin = "0"
        worker.cur_qimei = ""
        worker.proc = mock.Mock()
        worker.proc.poll.return_value = None
        with mock.patch.object(worker, "close_locked") as close, \
             mock.patch.object(worker, "_rpc_locked", return_value={"ok": True, "requests": [{"id": 1}]}) as rpc:
            result = worker.ensure_init("10001", "")
        close.assert_called_once_with(remove_dir=False)
        self.assertTrue(rpc.call_args.args[0].startswith("INIT 10001 "))
        self.assertEqual(result["requests"], [{"id": 1}])

    def test_same_identity_polls_without_restarting(self):
        worker = module.WorkerHandle("0" * 32)
        worker.initialized = True
        worker.cur_uin = "10001"
        worker.cur_qimei = ""
        worker.proc = mock.Mock()
        worker.proc.poll.return_value = None
        with mock.patch.object(worker, "close_locked") as close, \
             mock.patch.object(worker, "_rpc_locked", return_value={"ok": True, "requests": []}) as rpc:
            worker.ensure_init("10001", "")
        close.assert_not_called()
        self.assertTrue(rpc.call_args.args[0].startswith("POLL "))

    def test_sign_identity_transition_restarts_worker(self):
        worker = module.WorkerHandle("0" * 32)
        worker.initialized = True
        worker.cur_uin = "0"
        worker.cur_qimei = ""
        worker.proc = mock.Mock()
        worker.proc.poll.return_value = None
        with mock.patch.object(worker, "close_locked") as close, \
             mock.patch.object(worker, "_rpc_locked", side_effect=[{"ok": True, "requests": [{"id": 1}]},
                                                                    {"ok": True, "requests": []}]) as rpc:
            result = worker.sign("test.command", 1, "00", "10001", "")
        close.assert_called_once_with(remove_dir=False)
        self.assertTrue(rpc.call_args_list[0].args[0].startswith("INIT 10001 "))
        self.assertEqual(result["channel_requests"], [{"id": 1}])


class ChannelRequestIdentityTests(unittest.TestCase):
    def test_old_completion_cannot_complete_new_worker_request_with_same_native_id(self):
        worker = module.WorkerHandle("0" * 32)
        first = mock.Mock()
        first.poll.return_value = None
        first.stdout.readline.return_value = json.dumps({"ok": True, "requests": [{"id": 1, "cmd": "test.old", "data": "00"}]})
        worker.proc = first
        worker.initialized = True
        previous = worker._rpc_locked("POLL 0")["requests"][0]["id"]
        worker.close_locked(remove_dir=False)
        second = mock.Mock()
        second.poll.return_value = None
        second.stdout.readline.side_effect = [
            json.dumps({"ok": True, "requests": [{"id": 1, "cmd": "test.new", "data": "00"}]}),
            json.dumps({"ok": True, "requests": []}),
        ]
        worker.proc = second
        worker.initialized = True
        current = worker._rpc_locked("POLL 0")["requests"][0]["id"]
        self.assertNotEqual(previous, current)
        with self.assertRaisesRegex(RuntimeError, "unknown channel request"):
            worker.complete(previous, True, "test.old", "00")
        self.assertTrue(worker.complete(current, True, "test.new", "00")["ok"])
        self.assertTrue(any(call.args[0].startswith("COMPLETE 1 ") for call in second.stdin.write.call_args_list))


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
