"""Start a local QQNT and WebUI trial without changing existing installations."""
import importlib.util
import json
import os
from pathlib import Path
import secrets
import socket
import subprocess
import sys
import time
import webbrowser
import ctypes
from ctypes import wintypes

ROOT = Path(__file__).resolve().parent
DATA = ROOT / "data"
CONFIG = DATA / "config.json"
SECRETS = DATA / "trial-secrets.json"
EXE = ROOT / "qqnt_onebot.exe"

_CONSOLE_DIR = ROOT / "webui" if (ROOT / "webui" / "console_log.py").is_file() else ROOT.parent.parent / "webui"
if str(_CONSOLE_DIR) not in sys.path:
    sys.path.insert(0, str(_CONSOLE_DIR))
import console_log

LOGGER = console_log.get_logger("deepsuki.trial", tag="trial")


def create_job():
    class BasicLimits(ctypes.Structure):
        _fields_ = [("process_time", ctypes.c_int64), ("job_time", ctypes.c_int64), ("flags", wintypes.DWORD),
                    ("min_ws", ctypes.c_size_t), ("max_ws", ctypes.c_size_t), ("active_limit", wintypes.DWORD),
                    ("affinity", ctypes.c_size_t), ("priority", wintypes.DWORD), ("scheduling", wintypes.DWORD)]
    class IoCounters(ctypes.Structure):
        _fields_ = [(name, ctypes.c_uint64) for name in ("read_ops", "write_ops", "other_ops", "read_bytes", "write_bytes", "other_bytes")]
    class ExtendedLimits(ctypes.Structure):
        _fields_ = [("basic", BasicLimits), ("io", IoCounters), ("process_memory", ctypes.c_size_t),
                    ("job_memory", ctypes.c_size_t), ("peak_process", ctypes.c_size_t), ("peak_job", ctypes.c_size_t)]
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateJobObjectW.restype = wintypes.HANDLE
    kernel.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    kernel.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.CreateJobObjectW(None, None)
    limits = ExtendedLimits()
    limits.basic.flags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    if not handle or not kernel.SetInformationJobObject(handle, 9, ctypes.byref(limits), ctypes.sizeof(limits)):
        if handle: kernel.CloseHandle(handle)
        raise ctypes.WinError(ctypes.get_last_error())
    return kernel, handle


def write_new(path, content):
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as file:
        json.dump(content, file, ensure_ascii=False, indent=2)
        file.write("\n")


def prepare():
    DATA.mkdir(exist_ok=True)
    if CONFIG.exists() and not SECRETS.exists():
        raise RuntimeError("Existing configuration found but trial-secrets.json is missing; configuration was not changed.")
    if SECRETS.exists():
        credentials = json.loads(SECRETS.read_text(encoding="utf-8"))
    else:
        credentials = {"webui_password": secrets.token_urlsafe(18), "onebot_token": secrets.token_urlsafe(24),
                       "management_token": secrets.token_urlsafe(24)}
        write_new(SECRETS, credentials)
    if not CONFIG.exists():
        temp = DATA / ("init-" + secrets.token_hex(12) + ".json")
        try:
            subprocess.run([str(EXE), "--init-config", str(temp)], cwd=ROOT, check=True)
            config = json.loads(temp.read_text(encoding="utf-8"))
            config["qq"]["platform"] = "windows-latest"
            config["qq"]["sign_url"] = "http://127.0.0.1:18080/sign"
            config["qq"]["keystore"] = "data/keystore.json"
            config["qr"]["file"] = "data/qrcode.png"
            config["onebot"]["endpoints"] = [{"name": "local", "type": "http_ws", "enabled": True,
                "host": "127.0.0.1", "port": 5700, "access_token": credentials["onebot_token"],
                "post_format": "array", "heartbeat_ms": 30000, "report_self_message": False}]
            write_new(CONFIG, config)
        finally:
            temp.unlink(missing_ok=True)
    return credentials


def require_ports():
    for port in (5700, 6098, 6099):
        with socket.socket() as sock:
            try:
                sock.bind(("127.0.0.1", port))
            except OSError as error:
                raise RuntimeError(f"Port {port} is already in use. Stop the other service before starting this trial.") from error


def wait_for_port(port: int, webui_process: subprocess.Popen, timeout: float = 2.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if webui_process.poll() is not None:
            return
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.1):
                return
        except OSError:
            time.sleep(0.05)


def main():
    console_log.init_console()
    if sys.version_info < (3, 10):
        raise RuntimeError("Python 3.10 or newer is required.")
    if importlib.util.find_spec("aiohttp") is None:
        LOGGER.info("Installing the WebUI Python dependency...")
        subprocess.run([sys.executable, "-m", "pip", "install", "--user", "-r", str(ROOT / "webui" / "requirements.txt")], check=True)
    require_ports()
    credentials = prepare()
    environment = dict(os.environ, DEEPSUKI_QQNT_MANAGEMENT_TOKEN=credentials["management_token"],
        DEEPSUKI_QQNT_MANAGEMENT_HOST="127.0.0.1", DEEPSUKI_WEBUI_PASSWORD=credentials["webui_password"],
        DEEPSUKI_WEBUI_HOST="127.0.0.1", DEEPSUKI_WEBUI_PORT="6099",
        DEEPSUKI_WEBUI_DATA=str(DATA / "webui"), DEEPSUKI_ONEBOT_URL="http://127.0.0.1:5700",
        DEEPSUKI_ONEBOT_TOKEN=credentials["onebot_token"], DEEPSUKI_QQNT_MANAGEMENT_URL="http://127.0.0.1:6098",
        DEEPSUKI_QSIGN_URL="http://127.0.0.1:18080", DEEPSUKI_WEBUI_QUIET_BANNER="1",
        PYTHONIOENCODING="utf-8", PYTHONUTF8="1")
    for name in ("DEEPSUKI_QSIGN_API_TOKEN", "DEEPSUKI_QSIGN_MANAGEMENT_TOKEN"):
        environment.pop(name, None)
    processes = []
    kernel, job = create_job()
    try:
        for command, cwd in (([str(EXE), "--config", str(CONFIG), "--defer-login"], ROOT),
                             ([sys.executable, str(ROOT / "webui" / "server.py")], ROOT / "webui")):
            process = subprocess.Popen(command, cwd=cwd, env=environment, stdin=subprocess.DEVNULL)
            processes.append(process)
            if not kernel.AssignProcessToJobObject(job, wintypes.HANDLE(process._handle)):
                raise ctypes.WinError(ctypes.get_last_error())
        wait_for_port(6099, processes[1])
        LOGGER.success("QQNT 与 WebUI 已启动。")
        console_log.print_webui_login_card(
            url="http://127.0.0.1:6099",
            password=credentials["webui_password"],
            secret_file="data/trial-secrets.json",
            footer="保持此窗口打开；关闭窗口或按 Ctrl+C 将同时停止 QQNT 与 WebUI。",
        )
        webbrowser.open("http://127.0.0.1:6099")
        while all(process.poll() is None for process in processes):
            time.sleep(1)
        for name, process in zip(("QQNT", "WebUI"), processes):
            code = process.poll()
            if code is not None:
                LOGGER.error(f"{name} exited with code {code} (0x{code & 0xffffffff:08X}); see its output above.")
        raise RuntimeError("A service exited; the other service has been stopped.")
    except KeyboardInterrupt:
        LOGGER.warning("Stopping QQNT and WebUI...")
    finally:
        for process in processes:
            if process.poll() is None:
                process.terminate()
        for process in processes:
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
        kernel.CloseHandle(job)


if __name__ == "__main__":
    console_log.init_console()
    try:
        main()
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.SubprocessError) as error:
        LOGGER.error(f"Cannot start trial: {error}")
        raise SystemExit(1)
