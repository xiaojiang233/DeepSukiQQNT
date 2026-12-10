import os
import hashlib
import io
from pathlib import Path
import tempfile
import unittest
from unittest import mock
import zipfile
from aiohttp import web
from aiohttp.test_utils import TestServer

import qsign_install


class CapabilityTests(unittest.TestCase):
    def test_only_native_windows_x64_and_loopback_are_supported(self):
        with mock.patch.object(qsign_install.sys, "platform", "win32"), \
             mock.patch.object(qsign_install.platform, "machine", return_value="AMD64"), \
             mock.patch.object(qsign_install, "RELEASE_QQ_VERSION", qsign_install.REQUIRED_QQ_VERSION), \
             mock.patch.dict(os.environ, {"PROCESSOR_ARCHITEW6432": ""}):
            self.assertTrue(qsign_install.capability("http://127.0.0.1:18080")["supported"])
            for url in ("http://qsign:18080", "http://127.0.0.1", "http://localhost:5700", "https://localhost:18080"):
                self.assertFalse(qsign_install.capability(url)["supported"])
        with mock.patch.object(qsign_install.sys, "platform", "linux"):
            self.assertFalse(qsign_install.capability("http://127.0.0.1:18080")["supported"])

    def test_unmatched_release_cannot_auto_install(self):
        with mock.patch.object(qsign_install.sys, "platform", "win32"), \
             mock.patch.object(qsign_install.platform, "machine", return_value="AMD64"), \
             mock.patch.object(qsign_install, "RELEASE_QQ_VERSION", "9.9.37-54395"), \
             mock.patch.dict(os.environ, {"PROCESSOR_ARCHITEW6432": ""}):
            result = qsign_install.capability("http://127.0.0.1:18080")
        self.assertFalse(result["supported"])
        self.assertIn(qsign_install.REQUIRED_QQ_VERSION, result["reason"])

    def test_rejects_arm64_emulation(self):
        with mock.patch.object(qsign_install.sys, "platform", "win32"), \
             mock.patch.dict(os.environ, {"PROCESSOR_ARCHITEW6432": "ARM64"}):
            self.assertFalse(qsign_install.capability("http://localhost:18080")["supported"])


class ExtractionTests(unittest.TestCase):
    def test_existing_installation_is_checked_and_tampering_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            archive = root / "release.zip"
            with zipfile.ZipFile(archive, "w") as z:
                z.writestr("DeepSuki-QSign/DeepSuki-QSign.exe", b"test-binary")
                z.writestr("DeepSuki-QSign/_internal/dependency.dll", b"test-dependency")
            app = qsign_install._extract_verified(archive, root / "apps")
            self.assertEqual(app.read_bytes(), b"test-binary")
            self.assertEqual(qsign_install._extract_verified(archive, root / "apps"), app)
            app.write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "differs"):
                qsign_install._extract_verified(archive, root / "apps")
            self.assertEqual(app.read_bytes(), b"changed")

    def test_windows_zip_separators_are_normalized(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            archive = root / "release.zip"
            with zipfile.ZipFile(archive, "w") as z:
                z.writestr(r"DeepSuki-QSign\DeepSuki-QSign.exe", b"fixture")
            self.assertEqual(qsign_install._extract_verified(archive, root / "apps").read_bytes(), b"fixture")
            with zipfile.ZipFile(archive, "a") as z:
                z.writestr(r"DeepSuki-QSign\..\outside", b"unsafe")
            with self.assertRaisesRegex(ValueError, "invalid release archive path"):
                qsign_install._extract_verified(archive, root / "apps")
            self.assertFalse((root / "outside").exists())

    def test_archive_cannot_escape_install_directory(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            archive = root / "release.zip"
            with zipfile.ZipFile(archive, "w") as z:
                z.writestr("DeepSuki-QSign/DeepSuki-QSign.exe", b"fixture")
                z.writestr("DeepSuki-QSign/../../outside", b"unsafe")
            with self.assertRaises(ValueError):
                qsign_install._extract_verified(archive, root / "apps")
            self.assertFalse((root / "outside").exists())


class InstallationTests(unittest.IsolatedAsyncioTestCase):
    async def test_unsupported_platform_cannot_start_installation(self):
        with tempfile.TemporaryDirectory() as temp:
            installer = qsign_install.Installer(Path(temp), "http://qsign:18080", "")
            with mock.patch.object(qsign_install, "capability", return_value={"supported": False, "reason": "unsupported"}), \
                 mock.patch.object(qsign_install.subprocess, "Popen") as spawn:
                with self.assertRaises(ValueError):
                    await installer.begin()
                self.assertIsNone(installer.task)
                spawn.assert_not_called()

    async def test_verified_download_is_installed_and_launched_without_webui_secrets(self):
        contents = io.BytesIO()
        with zipfile.ZipFile(contents, "w") as z:
            z.writestr("DeepSuki-QSign/DeepSuki-QSign.exe", b"fixture")
        payload = contents.getvalue()
        app = web.Application()
        async def download(_request):
            return web.Response(body=payload)
        app.router.add_get("/release.zip", download)
        server = TestServer(app)
        await server.start_server()
        try:
            with tempfile.TemporaryDirectory() as temp:
                installer = qsign_install.Installer(Path(temp), "http://127.0.0.1:18080", "")
                runtime = installer.runtime_wrapper()
                runtime.parent.mkdir(parents=True)
                runtime.write_bytes(b"existing fixture")
                process = mock.Mock()
                process.poll.return_value = None
                with mock.patch.object(qsign_install, "RELEASE_MIRRORS", [("fixture", str(server.make_url('/release.zip')))]), \
                     mock.patch.object(qsign_install, "RELEASE_SHA256", hashlib.sha256(payload).hexdigest()), \
                     mock.patch.object(qsign_install, "RELEASE_SIZE", len(payload)), \
                     mock.patch.object(qsign_install, "capability", return_value={"supported": True, "reason": ""}), \
                     mock.patch.object(installer, "_health", new_callable=mock.AsyncMock, side_effect=[False, True]), \
                     mock.patch.object(qsign_install.subprocess, "Popen", return_value=process) as spawn, \
                     mock.patch.object(qsign_install.subprocess, "DETACHED_PROCESS", 8, create=True), \
                     mock.patch.object(qsign_install.subprocess, "CREATE_NEW_PROCESS_GROUP", 512, create=True), \
                     mock.patch.object(qsign_install.subprocess, "CREATE_NO_WINDOW", 134217728, create=True), \
                     mock.patch.dict(os.environ, {"DEEPSUKI_WEBUI_PASSWORD": "private-fixture", "DEEPSUKI_ONEBOT_TOKEN": "private-token"}):
                    await installer.begin()
                    await installer.task
                self.assertEqual(installer.state, "ready")
                command = spawn.call_args.args[0]
                self.assertEqual(Path(command[0]).read_bytes(), b"fixture")
                child_env = spawn.call_args.kwargs["env"]
                self.assertNotIn("DEEPSUKI_WEBUI_PASSWORD", child_env)
                self.assertNotIn("DEEPSUKI_ONEBOT_TOKEN", child_env)
                self.assertGreaterEqual(len(child_env["DEEPSUKI_QSIGN_MANAGEMENT_TOKEN"]), 16)
                restarted = qsign_install.Installer(Path(temp), "http://127.0.0.1:18080", "")
                self.assertEqual(restarted.management_token, child_env["DEEPSUKI_QSIGN_MANAGEMENT_TOKEN"])
        finally:
            await server.close()


    async def test_installed_signer_starts_without_downloading_again(self):
        with tempfile.TemporaryDirectory() as temp:
            data = Path(temp)
            executable = data / "qsign-app" / qsign_install.VERSION / "DeepSuki-QSign.exe"
            executable.parent.mkdir(parents=True)
            executable.write_bytes(b"fixture")
            runtime = data / qsign_install.RUNTIME_WRAPPER
            runtime.parent.mkdir(parents=True)
            runtime.write_bytes(b"existing fixture")
            events = []
            installer = qsign_install.Installer(data, "http://127.0.0.1:18080", "", lambda level, message: events.append((level, message)))
            process = mock.Mock()
            process.poll.return_value = None
            with mock.patch.object(qsign_install, "capability", return_value={"supported": True, "reason": ""}), \
                 mock.patch.object(installer, "_health", new_callable=mock.AsyncMock, side_effect=[False, True]), \
                 mock.patch.object(qsign_install, "download", new_callable=mock.AsyncMock) as download, \
                 mock.patch.object(qsign_install.subprocess, "Popen", return_value=process) as spawn, \
                 mock.patch.object(qsign_install.subprocess, "DETACHED_PROCESS", 8, create=True), \
                 mock.patch.object(qsign_install.subprocess, "CREATE_NEW_PROCESS_GROUP", 512, create=True), \
                 mock.patch.object(qsign_install.subprocess, "CREATE_NO_WINDOW", 134217728, create=True):
                await installer.ensure_running()
                await installer.task
            self.assertEqual(installer.state, "ready")
            self.assertTrue(any("健康检查通过" in message for _, message in events))
            download.assert_not_awaited()
            self.assertEqual(spawn.call_args.args[0], [str(executable)])
            self.assertTrue(installer.installed())

    async def test_startup_timeout_stops_unready_child_and_reports_timeout(self):
        with tempfile.TemporaryDirectory() as temp:
            data = Path(temp)
            executable = data / "qsign-app" / qsign_install.VERSION / "DeepSuki-QSign.exe"
            executable.parent.mkdir(parents=True)
            executable.write_bytes(b"fixture")
            runtime = data / qsign_install.RUNTIME_WRAPPER
            runtime.parent.mkdir(parents=True)
            runtime.write_bytes(b"fixture")
            installer = qsign_install.Installer(data, "http://127.0.0.1:18080", "")
            process = mock.Mock()
            process.poll.return_value = None
            with mock.patch.object(qsign_install, "capability", return_value={"supported": True, "reason": ""}), \
                 mock.patch.object(installer, "_health", new_callable=mock.AsyncMock, return_value=False), \
                 mock.patch.object(qsign_install, "STARTUP_ATTEMPTS", 0), \
                 mock.patch.object(qsign_install.subprocess, "Popen", return_value=process), \
                 mock.patch.object(qsign_install.subprocess, "DETACHED_PROCESS", 8, create=True), \
                 mock.patch.object(qsign_install.subprocess, "CREATE_NEW_PROCESS_GROUP", 512, create=True), \
                 mock.patch.object(qsign_install.subprocess, "CREATE_NO_WINDOW", 134217728, create=True):
                await installer.ensure_running()
                await installer.task
            self.assertEqual(installer.state, "failed")
            self.assertIn("启动超时", installer.message)
            process.terminate.assert_called_once()
            process.wait.assert_called_once()

    async def test_auto_start_does_nothing_without_an_installation(self):
        with tempfile.TemporaryDirectory() as temp:
            installer = qsign_install.Installer(Path(temp), "http://127.0.0.1:18080", "")
            with mock.patch.object(qsign_install, "capability", return_value={"supported": True, "reason": ""}), \
                 mock.patch.object(qsign_install.subprocess, "Popen") as spawn:
                await installer.ensure_running()
                self.assertIsNone(installer.task)
                self.assertEqual(installer.state, "idle")
                spawn.assert_not_called()

    async def test_auto_start_does_not_redownload_the_qq_runtime(self):
        with tempfile.TemporaryDirectory() as temp:
            data = Path(temp)
            executable = data / "qsign-app" / qsign_install.VERSION / "DeepSuki-QSign.exe"
            executable.parent.mkdir(parents=True)
            executable.write_bytes(b"fixture")
            installer = qsign_install.Installer(data, "http://127.0.0.1:18080", "")
            with mock.patch.object(qsign_install, "capability", return_value={"supported": True, "reason": ""}), \
                 mock.patch.object(installer, "_health", new_callable=mock.AsyncMock, return_value=False), \
                 mock.patch.object(qsign_install, "download", new_callable=mock.AsyncMock) as download, \
                 mock.patch.object(qsign_install.subprocess, "Popen") as spawn:
                await installer.ensure_running()
                self.assertIsNone(installer.task)
                self.assertEqual(installer.state, "idle")
                download.assert_not_awaited()
                spawn.assert_not_called()

    async def test_installed_signer_with_cached_runtime_starts(self):
        with tempfile.TemporaryDirectory() as temp:
            data = Path(temp)
            executable = data / "qsign-app" / qsign_install.VERSION / "DeepSuki-QSign.exe"
            executable.parent.mkdir(parents=True)
            executable.write_bytes(b"fixture")
            cached = data / "qsign-runtime" / "installer" / "qq-setup.exe"
            cached.parent.mkdir(parents=True)
            cached.write_bytes(b"installer")
            installer = qsign_install.Installer(data, "http://127.0.0.1:18080", "")
            process = mock.Mock()
            process.poll.return_value = None
            with mock.patch.object(qsign_install, "capability", return_value={"supported": True, "reason": ""}), \
                 mock.patch.object(installer, "_health", new_callable=mock.AsyncMock, side_effect=[False, True]), \
                 mock.patch.object(qsign_install, "QQ_INSTALLER_SIZE", len(b"installer")), \
                 mock.patch.object(qsign_install, "QQ_INSTALLER_SHA256", hashlib.sha256(b"installer").hexdigest()), \
                 mock.patch.object(qsign_install, "download", new_callable=mock.AsyncMock) as download, \
                 mock.patch.object(qsign_install.subprocess, "Popen", return_value=process) as spawn, \
                 mock.patch.object(qsign_install.subprocess, "DETACHED_PROCESS", 8, create=True), \
                 mock.patch.object(qsign_install.subprocess, "CREATE_NEW_PROCESS_GROUP", 512, create=True), \
                 mock.patch.object(qsign_install.subprocess, "CREATE_NO_WINDOW", 134217728, create=True):
                await installer.ensure_running()
                await installer.task
            self.assertEqual(installer.state, "ready")
            download.assert_not_awaited()
            self.assertEqual(spawn.call_args.args[0][1:], ["--installer", str(cached)])


if __name__ == "__main__":
    unittest.main()
