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
             mock.patch.dict(os.environ, {"PROCESSOR_ARCHITEW6432": ""}):
            self.assertTrue(qsign_install.capability("http://127.0.0.1:18080")["supported"])
            for url in ("http://qsign:18080", "http://127.0.0.1", "http://localhost:5700", "https://localhost:18080"):
                self.assertFalse(qsign_install.capability(url)["supported"])
        with mock.patch.object(qsign_install.sys, "platform", "linux"):
            self.assertFalse(qsign_install.capability("http://127.0.0.1:18080")["supported"])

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
                runtime = Path(temp) / "qsign-runtime/runtime/9.9.37-54395/resources/app/wrapper.node"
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


if __name__ == "__main__":
    unittest.main()
