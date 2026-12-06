"""Start the self-hosted qsign, QQNT and WebUI stack using Docker Compose."""
from __future__ import annotations

import json
import os
from pathlib import Path
import platform
import re
import secrets
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT / "webui") not in sys.path:
    sys.path.insert(0, str(ROOT / "webui"))
import console_log

LOGGER = console_log.get_logger("deepsuki.deploy", tag="deploy")
ENV_FILE = ROOT / ".env.stack"
DATA = ROOT / "deploy" / "qqnt" / "data"
CONFIG = DATA / "config.json"
KEYS = ("DEEPSUKI_WEBUI_PASSWORD", "DEEPSUKI_ONEBOT_TOKEN", "DEEPSUKI_QQNT_MANAGEMENT_TOKEN",
        "DEEPSUKI_QSIGN_API_TOKEN", "DEEPSUKI_QSIGN_MANAGEMENT_TOKEN")


def endpoint_token(config: dict) -> str:
    endpoints = config.get("onebot", {}).get("endpoints", [])
    if not isinstance(endpoints, list):
        raise ValueError("现有 OneBot 端点配置无效；配置未被修改。")
    for endpoint in endpoints:
        if (isinstance(endpoint, dict) and endpoint.get("enabled", True) is True
                and endpoint.get("type") == "http_ws" and endpoint.get("host") == "0.0.0.0"
                and endpoint.get("port") == 5700 and isinstance(endpoint.get("access_token"), str)
                and endpoint["access_token"]):
            return endpoint["access_token"]
    raise ValueError("现有配置需要启用监听 0.0.0.0:5700 的 http_ws 端点并设置 access_token；配置未被修改。")


def read_env(path: Path) -> dict[str, str]:
    values = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line or line.lstrip().startswith("#"):
            continue
        key, sep, value = line.partition("=")
        if not sep or key not in KEYS or key in values or not re.fullmatch(r"[A-Za-z0-9_-]+", value):
            raise ValueError(".env.stack 格式无效；请使用脚本生成的格式。")
        values[key] = value
    if set(values) != set(KEYS) or any(len(values[k]) < 16 for k in KEYS):
        raise ValueError(".env.stack 缺少必要令牌或令牌过短。")
    return values


def create_env(path: Path, existing_token: str | None) -> dict[str, str]:
    values = {key: secrets.token_urlsafe(32) for key in KEYS}
    if existing_token is not None:
        if not re.fullmatch(r"[A-Za-z0-9_-]{16,512}", existing_token):
            raise ValueError("现有 OneBot 令牌需要为 16–512 位字母、数字、下划线或连字符；配置未被修改。")
        values["DEEPSUKI_ONEBOT_TOKEN"] = existing_token
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as out:
        for key, value in values.items():
            out.write(f"{key}={value}\n")
    return values


def load_config(path: Path) -> dict:
    obj = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(obj, dict) or not isinstance(obj.get("onebot"), dict):
        raise ValueError("现有 QQNT 配置格式无效；配置未被修改。")
    return obj


def prepare_config(config: dict, token: str) -> dict:
    config["onebot"]["endpoints"] = [{"name": "webui", "type": "http_ws", "enabled": True,
        "host": "0.0.0.0", "port": 5700, "access_token": token, "post_format": "array",
        "heartbeat_ms": 30000, "report_self_message": False}]
    return config


def main() -> int:
    if platform.machine().lower() not in {"x86_64", "amd64"}:
        raise ValueError("本地签名服务需要 x86-64；ARM64 请使用外部签名服务方案。")
    if os.name != "nt" and hasattr(os, "geteuid") and os.geteuid() != 0:
        raise ValueError("请用 sudo 运行此脚本，以便在容器调整数据目录权限后安全写入配置。")
    version = subprocess.run(["docker", "compose", "version", "--short"], cwd=ROOT,
                             check=True, capture_output=True, text=True).stdout.strip()
    match = re.match(r"v?(\d+)\.(\d+)", version)
    if not match or tuple(map(int, match.groups())) < (2, 20):
        raise ValueError("需要 Docker Compose 2.20 或更新版本。")
    subprocess.run(["docker", "info"], cwd=ROOT, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    existing = load_config(CONFIG) if CONFIG.exists() else None
    token = endpoint_token(existing) if existing is not None else None
    env = read_env(ENV_FILE) if ENV_FILE.exists() else create_env(ENV_FILE, token)
    if token is not None and token != env["DEEPSUKI_ONEBOT_TOKEN"]:
        raise ValueError("现有 OneBot 端点令牌与 .env.stack 不一致；请手动核对，两份文件均未被修改。")
    # Shell environment takes precedence over --env-file; keep both sides on the same credentials.
    compose_env = {key: value for key, value in os.environ.items() if key not in KEYS and key != "COMPOSE_FILE"}
    compose = ["docker", "compose", "-f", str(ROOT / "compose.yaml"), "--env-file", str(ENV_FILE), "--profile", "full"]
    if existing is None:
        DATA.mkdir(parents=True, exist_ok=True)
        temp = DATA / (".bootstrap-" + secrets.token_hex(16) + ".json")
        try:
            subprocess.run(compose + ["run", "--rm", "--no-deps", "--build", "qqnt", "--init-config", "/data/" + temp.name], cwd=ROOT, check=True, env=compose_env)
            config = prepare_config(load_config(temp), env["DEEPSUKI_ONEBOT_TOKEN"])
            fd = os.open(CONFIG, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as out:
                json.dump(config, out, ensure_ascii=False, indent=2)
                out.write("\n")
        finally:
            temp.unlink(missing_ok=True)
    subprocess.run(compose + ["run", "--rm", "--no-deps", "--build", "qqnt", "--config", "/data/config.json", "--check-config"], cwd=ROOT, check=True, env=compose_env)
    subprocess.run(compose + ["up", "-d", "--build"], cwd=ROOT, check=True, env=compose_env)
    console_log.init_console()
    LOGGER.success("服务已启动，请按下方信息登录 WebUI。")
    console_log.print_webui_login_card(
        url="http://127.0.0.1:6099",
        password=env["DEEPSUKI_WEBUI_PASSWORD"],
        env_file=".env.stack",
        footer="首次登录请在 WebUI 使用手机 QQ 扫描二维码；切勿泄露 .env.stack 中的令牌与密码。",
    )
    return 0


if __name__ == "__main__":
    console_log.init_console()
    try:
        raise SystemExit(main())
    except (OSError, ValueError, json.JSONDecodeError, subprocess.CalledProcessError) as error:
        LOGGER.error(f"部署未完成：{error}")
        raise SystemExit(1)
