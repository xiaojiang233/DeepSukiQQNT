"""Unified colored console logging and high-contrast WebUI login banners."""
from __future__ import annotations

import ctypes
import logging
import os
import sys
import threading
import time

SUCCESS_LEVEL = 25
EVENT_LEVEL = 22
logging.addLevelName(SUCCESS_LEVEL, "SUCCESS")
logging.addLevelName(EVENT_LEVEL, "EVENT")

ANSI_RESET = "\x1b[0m"
ANSI_DIM = "\x1b[2m"
ANSI_GREEN = "\x1b[32m"
ANSI_CYAN = "\x1b[36m"
ANSI_BOLD_RED = "\x1b[1;31m"
ANSI_BOLD_GREEN = "\x1b[1;32m"
ANSI_BOLD_YELLOW = "\x1b[1;33m"
ANSI_BOLD_BLUE = "\x1b[1;34m"
ANSI_BOLD_MAGENTA = "\x1b[1;35m"
ANSI_BOLD_CYAN = "\x1b[1;36m"
ANSI_BOLD_WHITE = "\x1b[1;37m"
ANSI_PASSWORD_BADGE = "\x1b[30;103m"

_WRITE_LOCK = threading.Lock()
_TAG_COLORS = {
    "webui": ANSI_BOLD_CYAN,
    "deploy": ANSI_BOLD_CYAN,
    "trial": ANSI_BOLD_CYAN,
    "setup": ANSI_CYAN,
    "qsign": ANSI_BOLD_CYAN,
    "qsign_worker": ANSI_BOLD_MAGENTA,
    "qsign-http": ANSI_BOLD_BLUE,
    "launcher": ANSI_BOLD_CYAN,
}


def init_console() -> None:
    """Configure UTF-8 output and Windows Virtual Terminal color support."""
    if os.name == "nt":
        try:
            kernel32 = ctypes.windll.kernel32
            kernel32.SetConsoleOutputCP(65001)
            kernel32.SetConsoleCP(65001)
            for handle_id in (-11, -12):  # STD_OUTPUT_HANDLE, STD_ERROR_HANDLE
                handle = kernel32.GetStdHandle(handle_id)
                if not handle or handle == -1:
                    continue
                mode = ctypes.c_uint32()
                if kernel32.GetConsoleMode(handle, ctypes.byref(mode)):
                    kernel32.SetConsoleMode(handle, mode.value | 0x0004)
        except Exception:
            pass
    for stream in (sys.stdout, sys.stderr):
        reconfigure = getattr(stream, "reconfigure", None)
        if callable(reconfigure):
            try:
                reconfigure(encoding="utf-8", errors="replace")
            except Exception:
                pass


def stream_supports_color(stream, force: bool | None = None) -> bool:
    if force is not None:
        return force
    if os.environ.get("NO_COLOR"):
        return False
    for key in ("CLICOLOR_FORCE", "FORCE_COLOR"):
        val = os.environ.get(key, "")
        if val and val != "0":
            return True
    if os.environ.get("CLICOLOR") == "0":
        return False
    if os.name != "nt" and os.environ.get("TERM") == "dumb":
        return False
    isatty = getattr(stream, "isatty", None)
    return bool(callable(isatty) and isatty())


def paint(text: str, ansi_code: str, use_color: bool) -> str:
    if use_color and ansi_code:
        return f"{ansi_code}{text}{ANSI_RESET}"
    return text


def _tag_style(tag: str, levelno: int) -> str:
    if levelno >= logging.ERROR:
        return ANSI_BOLD_RED
    if levelno >= logging.WARNING:
        return ANSI_BOLD_YELLOW
    if levelno == SUCCESS_LEVEL:
        return ANSI_BOLD_GREEN
    if levelno == EVENT_LEVEL:
        return ANSI_BOLD_MAGENTA
    return _TAG_COLORS.get(tag, ANSI_BOLD_CYAN)


def format_console_line(tag: str, message: str, levelno: int, use_color: bool, timestamp: str | None = None) -> str:
    clock = timestamp or time.strftime("%H:%M:%S", time.localtime())
    tag_part = paint(f"[{tag}]", _tag_style(tag, levelno), use_color)
    clock_part = paint(clock, ANSI_DIM, use_color)
    body = paint(message, ANSI_BOLD_RED, use_color) if levelno >= logging.ERROR else message
    return f"{clock_part} {tag_part} {body}" if body else f"{clock_part} {tag_part}"


class _UnifiedConsoleHandler(logging.Handler):
    def __init__(self, default_tag: str, force_color: bool | None = None) -> None:
        super().__init__()
        self.default_tag = default_tag
        self.force_color = force_color

    def emit(self, record: logging.LogRecord) -> None:
        try:
            stream = sys.stderr if record.levelno >= logging.WARNING else sys.stdout
            use_color = stream_supports_color(stream, self.force_color)
            tag = getattr(record, "tag", self.default_tag)
            clock = time.strftime("%H:%M:%S", time.localtime(record.created))
            line = format_console_line(tag, record.getMessage(), record.levelno, use_color, timestamp=clock)
            with _WRITE_LOCK:
                stream.write(line + "\n")
                stream.flush()
        except Exception:
            self.handleError(record)


class UnifiedLogger(logging.Logger):
    def success(self, msg: object, *args: object, **kwargs: object) -> None:
        if self.isEnabledFor(SUCCESS_LEVEL):
            self._log(SUCCESS_LEVEL, msg, args, **kwargs)

    def event(self, msg: object, *args: object, **kwargs: object) -> None:
        if self.isEnabledFor(EVENT_LEVEL):
            self._log(EVENT_LEVEL, msg, args, **kwargs)


def get_logger(name: str, *, tag: str | None = None, level: int = logging.INFO,
               force_color: bool | None = None) -> UnifiedLogger:
    prev_cls = logging.getLoggerClass()
    logging.setLoggerClass(UnifiedLogger)
    try:
        logger = logging.getLogger(name)
    finally:
        logging.setLoggerClass(prev_cls)
    if not isinstance(logger, UnifiedLogger):
        logger.__class__ = UnifiedLogger
    logger.setLevel(level)
    logger.propagate = False
    resolved_tag = tag or name.rsplit(".", 1)[-1]
    for handler in list(logger.handlers):
        logger.removeHandler(handler)
    logger.addHandler(_UnifiedConsoleHandler(resolved_tag, force_color=force_color))
    return logger


def print_webui_login_card(*,
                           url: str,
                           password: str | None = None,
                           env_file: str | None = None,
                           secret_file: str | None = None,
                           footer: str | None = None,
                           force_color: bool | None = None) -> None:
    """Print an unmistakable, high-contrast WebUI login card to stdout."""
    stream = sys.stdout
    use_color = stream_supports_color(stream, force_color)
    border = "=" * 72
    rule = "-" * 72
    account_hint = "单管理员（直接输入下方管理员密码登录）"

    if password is not None:
        password_value = paint(f" {password} ", ANSI_PASSWORD_BADGE, use_color)
        env_line = f"  凭据保存   : {paint(f'{env_file} (DEEPSUKI_WEBUI_PASSWORD)', ANSI_CYAN, use_color)}" if env_file else None
        lookup_line = None
    elif env_file:
        password_value = paint(
            f"保存在 {env_file} 中的 DEEPSUKI_WEBUI_PASSWORD",
            ANSI_BOLD_YELLOW,
            use_color,
        )
        env_line = None
        lookup_cmd = f"grep '^DEEPSUKI_WEBUI_PASSWORD=' {env_file}"
        lookup_line = f"  查看密码   : {paint(lookup_cmd, ANSI_BOLD_CYAN, use_color)}"
    else:
        password_value = paint(
            "使用环境变量 DEEPSUKI_WEBUI_PASSWORD（Docker 部署在 .env.stack 中查看）",
            ANSI_BOLD_YELLOW,
            use_color,
        )
        env_line = None
        lookup_line = None

    lines = [
        "",
        paint(border, ANSI_BOLD_YELLOW, use_color),
        paint("  ★ DeepSuki QQNT WebUI 控制台登录信息（重要） ★", ANSI_BOLD_YELLOW, use_color),
        paint(rule, ANSI_DIM, use_color),
        f"  控制台地址 : {paint(url, ANSI_BOLD_CYAN, use_color)}",
        f"  登录方式   : {paint(account_hint, ANSI_BOLD_WHITE, use_color)}",
        f"  管理员密码 : {password_value}",
    ]
    if env_line:
        lines.append(env_line)
    if lookup_line:
        lines.append(lookup_line)
    if secret_file:
        lines.append(f"  凭据文件   : {paint(secret_file, ANSI_CYAN, use_color)}")
    if footer:
        lines.append(paint(rule, ANSI_DIM, use_color))
        lines.append(f"  {paint(footer, ANSI_GREEN, use_color)}")
    lines.append(paint(border, ANSI_BOLD_YELLOW, use_color))
    lines.append("")

    payload = "\n".join(lines) + "\n"
    with _WRITE_LOCK:
        stream.write(payload)
        stream.flush()
