"""Install the pinned Windows QSign release on the WebUI machine."""
from __future__ import annotations

import asyncio
import hashlib
import os
from pathlib import Path, PurePosixPath
import platform
import secrets
import shutil
import stat
import subprocess
import sys
import tempfile
from urllib.parse import urlsplit
import zipfile

from aiohttp import ClientSession, ClientTimeout
from qsign_download import download

VERSION = "v0.1.4"
RELEASE_QQ_VERSION = "9.9.38-55398"
REQUIRED_QQ_VERSION = "9.9.38-55398"
RELEASE_URL = "https://github.com/xiaojiang233/DeepSuki-QSign/releases/download/v0.1.4/DeepSuki-QSign-windows-x64.zip"
RELEASE_SHA256 = "d350a8f2e7133770f0d39331d711022068767d9b5b8174222315fe7f548790f4"
RELEASE_SIZE = 10368938
RELEASE_MIRRORS = [("GitHub 官方", RELEASE_URL),
                   ("GHFast 镜像", "https://ghfast.top/" + RELEASE_URL),
                   ("GHProxy 镜像", "https://ghproxy.net/" + RELEASE_URL),
                   ("GH-Proxy 镜像", "https://gh-proxy.com/" + RELEASE_URL)]
QQ_INSTALLER_URL = "https://qqdl.gtimg.cn/qqfile/qqntv2/9.9.38/release/35c0ae46/QQ_9.9.38_261207_x64_01.exe"
QQ_INSTALLER_SHA256 = "5696a689401cfd722d9e2e6008e887e19c26b95420b198c06b7d982f57c279d7"
MAX_DOWNLOAD = 32 * 1024 * 1024
MAX_UNPACKED = 128 * 1024 * 1024
QQ_INSTALLER_SIZE = 334427824
STARTUP_ATTEMPTS = 450
RUNTIME_WRAPPER = (Path("qsign-runtime") / "runtime" / RELEASE_QQ_VERSION
                   / "resources" / "app" / "wrapper.node")


def capability(url: str) -> dict:
    machine = os.environ.get("PROCESSOR_ARCHITEW6432") or platform.machine()
    if sys.platform != "win32" or machine.lower() not in ("amd64", "x86_64"):
        return {"supported": False, "reason": "自动安装目前支持原生 Windows x64。容器及其他平台请按部署指南操作。"}
    try:
        parsed = urlsplit(url)
        if (parsed.scheme != "http" or parsed.hostname not in ("127.0.0.1", "localhost") or parsed.port != 18080
                or parsed.path not in ("", "/") or parsed.username or parsed.password or parsed.query or parsed.fragment):
            return {"supported": False, "reason": "自动安装要求 WebUI 的签名服务地址为本机 127.0.0.1:18080。"}
    except ValueError:
        return {"supported": False, "reason": "签名服务地址无效。"}
    if RELEASE_QQ_VERSION != REQUIRED_QQ_VERSION:
        return {
            "supported": False,
            "reason": f"已校验的 {VERSION} 发布包对应 QQ {RELEASE_QQ_VERSION}。"
                      f"请手动启动适配 QQ {REQUIRED_QQ_VERSION} 的 DeepSuki-QSign。",
        }
    return {"supported": True, "reason": "安装在 WebUI 所在的 Windows 电脑上。"}


def _extract_verified(archive: Path, root: Path) -> Path:
    """Validate every archive path and reuse an existing installation only if identical."""
    target = root / VERSION
    with zipfile.ZipFile(archive) as package:
        total, files, seen = 0, [], set()
        for item in package.infolist():
            # Windows Compress-Archive can store backslash separators.
            name = item.filename.replace("\\", "/")
            parts = name.removesuffix("/").split("/")
            if (parts[0] != "DeepSuki-QSign"
                    or any(not part or part in (".", "..") or ":" in part for part in parts)):
                raise ValueError("invalid release archive path")
            path = PurePosixPath(*parts)
            if stat.S_ISLNK(item.external_attr >> 16):
                raise ValueError("invalid release archive link")
            if name.endswith("/"):
                continue
            relative = Path(*path.parts[1:])
            key = str(relative).casefold()
            if key in seen:
                raise ValueError("duplicate release archive path")
            seen.add(key)
            total += item.file_size
            if total > MAX_UNPACKED or len(seen) > 2000:
                raise ValueError("release archive is too large")
            files.append((item, relative))
        if Path("DeepSuki-QSign.exe") not in [name for _, name in files]:
            raise ValueError("release executable missing")
        if target.is_symlink():
            raise ValueError("existing installation is a link")
        if target.exists():
            actual = {str(p.relative_to(target)).casefold() for p in target.rglob("*") if p.is_file()}
            if actual != seen:
                raise ValueError("existing installation differs from release")
            for item, relative in files:
                path = target / relative
                if path.is_symlink() or hashlib.sha256(path.read_bytes()).digest() != hashlib.sha256(package.read(item)).digest():
                    raise ValueError("existing installation differs from release")
            return target / "DeepSuki-QSign.exe"
        root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix=".qsign-", dir=root) as temp:
            staging = Path(temp) / "install"
            staging.mkdir()
            for item, relative in files:
                destination = staging / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                with package.open(item) as source, destination.open("xb") as output:
                    shutil.copyfileobj(source, output, length=1024 * 1024)
            staging.rename(target)
    return target / "DeepSuki-QSign.exe"


class Installer:
    def __init__(self, data: Path, url: str, management_token: str, event_callback=None):
        self.data, self.url, self.management_token = data, url, management_token
        self.event_callback = event_callback
        self.token_file = data / "qsign-management.token"
        if not self.management_token and self.token_file.is_file():
            try:
                token = self.token_file.read_text(encoding="ascii").strip()
                if 16 <= len(token) <= 512 and all(0x21 <= ord(c) <= 0x7e for c in token):
                    self.management_token = token
            except (OSError, UnicodeError):
                pass
        self.state, self.message = "idle", ""
        self.phase, self.downloaded, self.total = "", 0, None
        self.source = ""
        self.task = None

    def _event(self, level: str, message: str) -> None:
        if self.event_callback:
            self.event_callback(level, message)

    def executable(self) -> Path:
        return self.data / "qsign-app" / VERSION / "DeepSuki-QSign.exe"

    def runtime_wrapper(self) -> Path:
        return self.data / RUNTIME_WRAPPER

    def cached_installer(self) -> Path:
        return self.data / "qsign-runtime" / "installer" / "qq-setup.exe"

    def installed(self) -> bool:
        return self.executable().is_file()

    def snapshot(self) -> dict:
        return {**capability(self.url), "state": self.state, "message": self.message, "version": VERSION,
                "phase": self.phase, "downloaded_bytes": self.downloaded, "total_bytes": self.total,
                "source": self.source, "installed": self.installed()}

    async def ensure_running(self) -> None:
        """Start an already installed signer; never downloads the release by itself."""
        if not capability(self.url)["supported"] or not self.installed():
            return
        if self.task and not self.task.done():
            return
        if self.state in ("downloading", "installing", "starting"):
            return
        if not self.runtime_wrapper().is_file() and not self.cached_installer().is_file():
            self.state = "idle"
            self.message = "签名服务已安装，但缺少官方 QQ 运行时；请在签名服务页面点击一键部署。"
            return
        self.state, self.message = "starting", "正在启动已安装的签名服务。"
        self.phase, self.downloaded, self.total, self.source = "runtime_start", 0, None, ""
        self._event("info", "正在自动启动已安装的签名服务")
        self.task = asyncio.create_task(self._run(start_only=True))

    async def begin(self) -> None:
        if not capability(self.url)["supported"]:
            raise ValueError("当前环境不支持自动安装")
        if self.task and not self.task.done():
            raise ValueError("安装正在进行")
        if self.installed():
            self.state, self.message = "starting", "正在启动已安装的签名服务。"
            self.phase, self.downloaded, self.total, self.source = "runtime_start", 0, None, ""
        else:
            self.state, self.message = "downloading", "正在下载并校验 DeepSuki-QSign。"
            self.phase, self.downloaded, self.total = "qsign_download", 0, None
            self.source = ""
        self._event("info", "开始部署或启动签名服务")
        self.task = asyncio.create_task(self._run())

    async def _health(self) -> bool:
        try:
            async with ClientSession(timeout=ClientTimeout(total=3)) as session:
                async with session.get(self.url.rstrip("/") + "/healthz") as response:
                    if response.status != 200:
                        return False
                    result = await response.json(content_type=None)
                    return isinstance(result, dict) and result.get("ok") is True
        except Exception:
            return False

    async def _run(self, start_only: bool = False) -> None:
        proc = None
        ready = False
        try:
            if await self._health():
                self._event("info", "签名服务健康检查通过")
                self.state, self.message = "ready", "签名服务已经运行。"
                self.phase, self.downloaded, self.total = "", 0, None
                return
            executable = self.executable()
            if not executable.is_file():
                if start_only:
                    self.state, self.message = "idle", ""
                    return
                self.data.mkdir(parents=True, exist_ok=True)
                with tempfile.TemporaryDirectory(prefix="qsign-download-", dir=self.data) as temp:
                    archive = Path(temp) / "release.zip"
                    self.message = "正在测速 GitHub 官方与镜像线路。"
                    await download(RELEASE_MIRRORS, archive, RELEASE_SIZE, RELEASE_SHA256,
                                   lambda done, total, source, phase: self._progress("qsign_download", done, total, source, phase))
                    self.state, self.message = "installing", "下载已校验，正在安装。"
                    self.phase, self.downloaded, self.total = "qsign_extract", 0, None
                    executable = await asyncio.to_thread(_extract_verified, archive, self.data / "qsign-app")
            installer = None
            runtime = self.runtime_wrapper()
            if not runtime.is_file():
                self.state, self.message = "starting", "正在准备官方 QQ 运行时。"
                self.phase, self.downloaded, self.total = "runtime_download", 0, None
                installer = self.cached_installer()
                installer.parent.mkdir(parents=True, exist_ok=True)
                if installer.exists():
                    def hash_cached():
                        h = hashlib.sha256()
                        with installer.open("rb") as stream:
                            for block in iter(lambda: stream.read(1024 * 1024), b""):
                                h.update(block)
                        return h.hexdigest()
                    if installer.stat().st_size != QQ_INSTALLER_SIZE or await asyncio.to_thread(hash_cached) != QQ_INSTALLER_SHA256:
                        raise ValueError("cached QQ installer failed verification")
                elif start_only:
                    self.state = "idle"
                    self.message = "签名服务已安装，但缺少官方 QQ 运行时；请在签名服务页面点击一键部署。"
                    self.phase, self.downloaded, self.total = "", 0, None
                    return
                else:
                    with tempfile.TemporaryDirectory(prefix="qq-download-", dir=installer.parent) as temp:
                        pending = Path(temp) / "download.exe"
                        await download([("腾讯官方", QQ_INSTALLER_URL)], pending, QQ_INSTALLER_SIZE, QQ_INSTALLER_SHA256,
                                       lambda done, total, source, phase: self._progress("runtime_download", done, total, source, phase))
                        try:
                            os.link(pending, installer)
                        except FileExistsError:
                            raise
                        except OSError:
                            fd = os.open(installer, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
                            try:
                                with pending.open("rb") as source, os.fdopen(fd, "wb") as output:
                                    shutil.copyfileobj(source, output, length=1024 * 1024)
                            except BaseException:
                                installer.unlink(missing_ok=True)
                                raise
            env = {key: os.environ[key] for key in ("SYSTEMROOT", "WINDIR", "PATH", "TEMP", "TMP", "LOCALAPPDATA", "USERPROFILE", "HOMEDRIVE", "HOMEPATH") if key in os.environ}
            env["DEEPSUKI_QSIGN_HOME"] = str(self.data / "qsign-runtime")
            env["PYTHONIOENCODING"] = "utf-8"
            if not self.management_token:
                token = secrets.token_urlsafe(32)
                fd = os.open(self.token_file, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
                with os.fdopen(fd, "w", encoding="ascii") as stream:
                    stream.write(token)
                self.management_token = token
            if self.management_token:
                env["DEEPSUKI_QSIGN_MANAGEMENT_TOKEN"] = self.management_token
            api_token = os.environ.get("DEEPSUKI_QSIGN_API_TOKEN", "")
            if api_token:
                env["DEEPSUKI_QSIGN_API_TOKEN"] = api_token
            log_path = self.data / "qsign-install.log"
            log_start = log_path.stat().st_size if log_path.exists() else 0
            with log_path.open("ab") as log:
                command = [str(executable)] + (["--installer", str(installer)] if installer else [])
                proc = subprocess.Popen(command, cwd=str(executable.parent), env=env,
                    stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
                    creationflags=subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP | subprocess.CREATE_NO_WINDOW)
            self.state, self.message = "starting", (
                "正在准备官方 QQ 运行时，首次启动可能需要几分钟。" if installer else "正在启动签名服务。")
            self.phase, self.downloaded, self.total = "runtime_start", 0, None
            self.source = ""
            for _ in range(STARTUP_ATTEMPTS):
                if proc.poll() is not None:
                    raise RuntimeError("QSign exited before ready")
                if await self._health():
                    ready = True
                    self._event("info", "签名服务已启动，健康检查通过")
                    self.state, self.message = "ready", "签名服务已启动。请检查 QQNT 的签名地址。"
                    self.phase, self.downloaded, self.total = "", 0, None
                    return
                try:
                    with log_path.open("rb") as log:
                        log.seek(log_start)
                        output = log.read(65536).decode("utf-8", errors="replace")
                    if "正在提取官方运行时" in output:
                        self.phase, self.downloaded, self.total = "runtime_extract", 0, None
                        self.message = "官方 QQ 下载完成，正在校验并提取运行时。"
                    elif "正在下载腾讯官方 QQ" in output:
                        candidates = list((self.data / "qsign-runtime" / "runtime").glob("qq-runtime-*/qq-setup.exe"))
                        if candidates:
                            self.phase = "runtime_download"
                            self.downloaded = min(candidates[0].stat().st_size, QQ_INSTALLER_SIZE)
                            self.total = QQ_INSTALLER_SIZE
                            self.message = "正在下载官方 QQ 运行时。"
                except OSError:
                    pass
                await asyncio.sleep(2)
            raise TimeoutError("QSign startup timed out")
        except Exception as error:
            if isinstance(error, TimeoutError):
                detail = "签名服务启动超时。"
            elif proc is not None and proc.poll() is not None:
                detail = f"签名服务提前退出（退出码 {proc.returncode}）。"
            else:
                detail = "下载、校验或启动失败。"
            self._event("error", "签名服务部署或启动失败：" + detail)
            self.state, self.message = "failed", detail + "请检查网络及 WebUI 数据目录中的 qsign-install.log，或使用手动部署。"
            self.phase, self.downloaded, self.total, self.source = "", 0, None, ""
        finally:
            # Only clean up a process this installer started and that never became ready.
            if proc is not None and not ready and proc.poll() is None:
                try:
                    proc.terminate()
                    try:
                        await asyncio.to_thread(proc.wait, timeout=5)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        await asyncio.to_thread(proc.wait)
                except OSError:
                    pass

    def _progress(self, stage, done, total, source, phase):
        self.phase, self.downloaded, self.total, self.source = stage, done, total, source
        name = "DeepSuki-QSign" if stage == "qsign_download" else "官方 QQ 安装包"
        self.message = f"正在{'校验' if phase == 'verify' else '下载'}{name}。"
