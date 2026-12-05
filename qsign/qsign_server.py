#!/usr/bin/env python3
"""Standalone Linux qsec signing & security channel HTTP server.

Endpoints:
  GET  /healthz
  POST /sign             {"cmd", "seq", "src", "uin"?, "machine_id"?, "qimei"?}
  POST /channel/session  {"uin"?, "machine_id"?, "qimei"?, "wait_ms"?}
  POST /channel/complete {"machine_id"?, "id", "ok", "cmd"?, "error"?, "data"?, "wait_ms"?}
  POST /channel/poll     {"machine_id"?, "wait_ms"?}
  POST /channel/close    {"machine_id"?}
"""

import json
import hashlib
import hmac
import itertools
import secrets
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
import tempfile
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
BIN_DIR = os.path.join(BASE_DIR, "bin")
QSIGN_WORKER = os.environ.get("DEEPSUKI_QSIGN_WORKER") or os.path.join(BIN_DIR, "qsign_worker")
APP_DIR = os.environ.get("DEEPSUKI_APP_DIR") or os.path.join(BASE_DIR, "app")
STUB_DIR = os.environ.get("DEEPSUKI_STUB_DIR") or os.path.join(BASE_DIR, "stub")
BASE_DATA_DIR = os.environ.get("DEEPSUKI_QSIGN_DATA_DIR") or os.path.join(BASE_DIR, "data")
WRAPPER_PATH = os.environ.get("DEEPSUKI_WRAPPER_PATH") or os.path.join(APP_DIR, "wrapper.node")
API_TOKEN = os.environ.get("DEEPSUKI_QSIGN_API_TOKEN", "")
MANAGEMENT_TOKEN = os.environ.get("DEEPSUKI_QSIGN_MANAGEMENT_TOKEN", "")
if len(API_TOKEN) > 512 or any(ord(ch) < 0x21 or ord(ch) > 0x7e for ch in API_TOKEN):
    raise SystemExit("Invalid signing API key")
if (MANAGEMENT_TOKEN and len(MANAGEMENT_TOKEN) < 16) or len(MANAGEMENT_TOKEN) > 512 or any(ord(ch) < 0x21 or ord(ch) > 0x7e for ch in MANAGEMENT_TOKEN):
    raise SystemExit("Invalid management API key")

DEFAULT_MACHINE_ID = "0" * 32
MAX_BODY_BYTES = 4 * 1024 * 1024
MAX_WORKERS = 16
WORKER_IDLE_SEC = 1800.0
MANAGEMENT_CONFIG = os.environ.get("DEEPSUKI_QSIGN_MANAGEMENT_CONFIG") or os.path.join(BASE_DATA_DIR, "management.json")
CONFIG_LOCK = threading.Lock()


def _management_config():
    if not os.path.exists(MANAGEMENT_CONFIG):
        return {"max_workers": 16, "worker_idle_seconds": 1800}
    with open(MANAGEMENT_CONFIG, "r", encoding="utf-8") as stream:
        data = json.load(stream)
    return _validate_management_config(data)


def _validate_management_config(data):
    if not isinstance(data, dict) or set(data) != {"max_workers", "worker_idle_seconds"}:
        raise ValueError("unsupported management settings")
    workers, idle = data["max_workers"], data["worker_idle_seconds"]
    if type(workers) is not int or not 1 <= workers <= 64:
        raise ValueError("max_workers must be between 1 and 64")
    if type(idle) is not int or not 60 <= idle <= 86400:
        raise ValueError("worker_idle_seconds must be between 60 and 86400")
    return {"max_workers": workers, "worker_idle_seconds": idle}


def _config_revision(config):
    return hashlib.sha256(json.dumps(config, sort_keys=True, separators=(",", ":")).encode()).hexdigest()


def _save_management_config(config):
    directory = os.path.dirname(os.path.abspath(MANAGEMENT_CONFIG))
    os.makedirs(directory, mode=0o700, exist_ok=True)
    name = ""
    try:
        with tempfile.NamedTemporaryFile("w", encoding="utf-8", dir=directory, prefix=".qsign-", delete=False) as stream:
            name = stream.name
            json.dump(config, stream, sort_keys=True)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(name, MANAGEMENT_CONFIG)
    finally:
        if name and os.path.exists(name):
            os.unlink(name)


try:
    _initial_management_config = _management_config()
    MAX_WORKERS = _initial_management_config["max_workers"]
    WORKER_IDLE_SEC = float(_initial_management_config["worker_idle_seconds"])
except (OSError, ValueError, json.JSONDecodeError) as exc:
    raise SystemExit(f"Invalid qsign management config: {exc}") from exc

SAFE_CMD_RE = re.compile(r"^[A-Za-z0-9_.:-]{1,192}$")
HEX32_RE = re.compile(r"^[0-9a-fA-F]{32}$")
QIMEI_RE = re.compile(r"^[A-Za-z0-9_-]{0,64}$")

lib_paths = [
    STUB_DIR,
    APP_DIR,
    os.path.join(APP_DIR, "sharp-lib"),
]
extra_lib = os.environ.get("DEEPSUKI_QSIGN_EXTRA_LIB_DIR", "").strip()
if extra_lib:
    lib_paths.append(extra_lib)
existing_ld = os.environ.get("LD_LIBRARY_PATH", "").strip()
if existing_ld:
    lib_paths.append(existing_ld)

ENV = dict(os.environ)
ENV["LD_PRELOAD"] = os.path.join(STUB_DIR, "libqqhost.so")
ENV["LD_LIBRARY_PATH"] = ":".join(lib_paths)
ENV["DEEPSUKI_WRAPPER_PATH"] = WRAPPER_PATH


def validate_uin(raw) -> str:
    uin = "0" if raw is None or raw == "" else str(raw)
    if not uin.isascii() or not uin.isdecimal() or len(uin) > 20 or int(uin) > 0xFFFFFFFFFFFFFFFF:
        raise ValueError("invalid uin")
    return uin


def validate_machine_id(raw) -> str:
    if raw is None or raw == "":
        return DEFAULT_MACHINE_ID
    if not isinstance(raw, str) or not HEX32_RE.match(raw):
        raise ValueError("invalid machine_id")
    return raw.lower()


def validate_qimei(raw) -> str:
    if raw is None:
        return ""
    if not isinstance(raw, str) or not QIMEI_RE.match(raw):
        raise ValueError("invalid qimei")
    return raw


def validate_cmd(raw) -> str:
    if not isinstance(raw, str) or not SAFE_CMD_RE.match(raw):
        raise ValueError("invalid cmd")
    return raw


def validate_hex(raw, allow_empty: bool = True) -> str:
    if raw is None:
        raw = ""
    if not isinstance(raw, str) or (len(raw) % 2 != 0):
        raise ValueError("invalid hex")
    if not allow_empty and not raw:
        raise ValueError("empty hex")
    if raw:
        bytes.fromhex(raw)
    return raw.lower()


# Worker-native request IDs restart at 1 in every process. Public IDs must not
# repeat when a worker is restarted while an earlier response is in flight.
_channel_ids = itertools.count(secrets.randbits(48) + 1)
_channel_ids_lock = threading.Lock()


def _new_channel_id():
    with _channel_ids_lock:
        return next(_channel_ids)


class WorkerHandle:
    def __init__(self, key: str):
        self.key = key
        self.data_dir = os.path.join(BASE_DATA_DIR, f"m_{key}")
        self.lock = threading.Lock()
        self.proc = None
        self.stderr_thread = None
        self.initialized = False
        self.cur_uin = None
        self.cur_qimei = None
        self.pending_channel_ids = {}
        self.last_used = time.monotonic()

    def _spawn_locked(self):
        self.pending_channel_ids.clear()
        os.makedirs(self.data_dir, mode=0o700, exist_ok=True)
        try:
            os.chmod(self.data_dir, 0o700)
        except OSError:
            pass
        self.proc = subprocess.Popen(
            [QSIGN_WORKER],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            env=ENV,
            cwd=BASE_DATA_DIR,
            text=True,
            bufsize=1,
        )
        self.initialized = False
        self.cur_uin = None
        self.cur_qimei = None
        proc_ref = self.proc

        def pump_stderr():
            try:
                assert proc_ref.stderr is not None
                for line in proc_ref.stderr:
                    clean = line.rstrip("\r\n")
                    if clean and clean.startswith("[qsign_worker]"):
                        sys.stderr.write(f"{clean}\n")
                        sys.stderr.flush()
            except Exception:
                pass

        self.stderr_thread = threading.Thread(target=pump_stderr, daemon=True)
        self.stderr_thread.start()

    def _rpc_locked(self, cmd_line: str) -> dict:
        if self.proc is None or self.proc.poll() is not None:
            self._spawn_locked()
        assert self.proc is not None and self.proc.stdin is not None and self.proc.stdout is not None
        self.proc.stdin.write(cmd_line + "\n")
        self.proc.stdin.flush()
        reply = self.proc.stdout.readline()
        if not reply:
            raise RuntimeError("qsign_worker exited unexpectedly")
        res = json.loads(reply)
        requests = res.get("requests")
        if isinstance(requests, list):
            for request in requests:
                native_id = request.get("id")
                if not isinstance(native_id, int) or isinstance(native_id, bool) or native_id <= 0:
                    raise RuntimeError("invalid worker channel request id")
                if len(self.pending_channel_ids) >= 4096:
                    raise RuntimeError("too many pending channel requests")
                public_id = _new_channel_id()
                self.pending_channel_ids[public_id] = native_id
                request["id"] = public_id
        self.last_used = time.monotonic()
        return res

    def ensure_init(self, uin: str, qimei: str, wait_ms: int = 25, force: bool = False) -> dict:
        with self.lock:
            self.last_used = time.monotonic()
            q_arg = qimei if qimei else "-"
            if (not force and self.initialized and self.proc is not None and self.proc.poll() is None
                    and self.cur_uin == uin and self.cur_qimei == qimei):
                return self._rpc_locked(f"POLL {max(0, min(200, int(wait_ms)))}")
            # The native security engine may not re-establish its authenticated
            # channel when an existing process changes identity. Start a fresh
            # worker while keeping this device's persistent security data.
            if self.initialized and (self.cur_uin != uin or self.cur_qimei != qimei):
                self.close_locked(remove_dir=False)
            for attempt in range(2):
                try:
                    res = self._rpc_locked(
                        f"INIT {uin} {self.key} {q_arg} {self.data_dir} {max(0, min(200, int(wait_ms)))}"
                    )
                    if not res.get("ok"):
                        raise RuntimeError(res.get("error", "INIT failed"))
                    self.initialized = True
                    self.cur_uin = uin
                    self.cur_qimei = qimei
                    return res
                except Exception:
                    if attempt == 1:
                        raise
                    self.close_locked(remove_dir=False)

    def sign(self, cmd: str, seq: int, src_hex: str, uin: str, qimei: str) -> dict:
        with self.lock:
            self.last_used = time.monotonic()
            q_arg = qimei if qimei else "-"
            src_arg = src_hex if src_hex else "-"
            if self.initialized and (self.cur_uin != uin or self.cur_qimei != qimei):
                self.close_locked(remove_dir=False)
            for attempt in range(2):
                try:
                    if (not self.initialized or self.proc is None or self.proc.poll() is not None
                            or self.cur_uin != uin or self.cur_qimei != qimei):
                        init_res = self._rpc_locked(
                            f"INIT {uin} {self.key} {q_arg} {self.data_dir} 10"
                        )
                        if not init_res.get("ok"):
                            raise RuntimeError(init_res.get("error", "INIT failed"))
                        self.initialized = True
                        self.cur_uin = uin
                        self.cur_qimei = qimei
                        pending_init_reqs = init_res.get("requests", [])
                    else:
                        pending_init_reqs = []

                    res = self._rpc_locked(f"SIGN {cmd} {int(seq) & 0xFFFFFFFF} {src_arg}")
                    if not res.get("ok"):
                        raise RuntimeError(res.get("error", "SIGN failed"))
                    reqs = pending_init_reqs + res.get("requests", [])
                    return {
                        "value": {
                            "sign": res.get("sign", ""),
                            "token": res.get("token", ""),
                            "extra": res.get("extra", ""),
                        },
                        "channel_requests": reqs,
                    }
                except Exception:
                    if attempt == 1:
                        raise
                    self.close_locked(remove_dir=False)

    def complete(self, req_id: int, ok_flag: bool, label: str, resp_hex: str, wait_ms: int = 20) -> dict:
        with self.lock:
            self.last_used = time.monotonic()
            if self.proc is None or self.proc.poll() is not None or not self.initialized:
                raise RuntimeError("channel session not active")
            native_id = self.pending_channel_ids.pop(req_id, None)
            if native_id is None:
                raise RuntimeError("unknown channel request")
            safe_label = label if SAFE_CMD_RE.match(label or "") else "error"
            resp_arg = resp_hex if resp_hex else "-"
            res = self._rpc_locked(
                f"COMPLETE {int(native_id)} {1 if ok_flag else 0} {safe_label} {resp_arg} {max(0, min(200, int(wait_ms)))}"
            )
            if not res.get("ok"):
                raise RuntimeError(res.get("error", "COMPLETE failed"))
            return {"ok": True, "requests": res.get("requests", [])}

    def poll(self, wait_ms: int = 0) -> dict:
        with self.lock:
            self.last_used = time.monotonic()
            if self.proc is None or self.proc.poll() is not None or not self.initialized:
                return {"ok": True, "requests": []}
            res = self._rpc_locked(f"POLL {max(0, min(200, int(wait_ms)))}")
            if not res.get("ok"):
                raise RuntimeError(res.get("error", "POLL failed"))
            return {"ok": True, "requests": res.get("requests", [])}

    def close_locked(self, remove_dir: bool):
        self.pending_channel_ids.clear()
        if self.proc is not None:
            try:
                if self.proc.poll() is None and self.proc.stdin is not None:
                    self.proc.stdin.write("QUIT\n")
                    self.proc.stdin.flush()
                    self.proc.wait(timeout=2)
            except Exception:
                try:
                    self.proc.kill()
                    self.proc.wait(timeout=2)
                except Exception:
                    pass
            self.proc = None
        self.initialized = False
        self.cur_uin = None
        self.cur_qimei = None
        if remove_dir:
            shutil.rmtree(self.data_dir, ignore_errors=True)

    def close(self, remove_dir: bool = False):
        with self.lock:
            self.close_locked(remove_dir=remove_dir)


class WorkerPool:
    def __init__(self):
        self._lock = threading.Lock()
        self._workers: dict[str, WorkerHandle] = {}

    def get(self, machine_id: str, create: bool = True):
        evict = []
        handle = None
        now = time.monotonic()
        with self._lock:
            stale = [k for k, w in self._workers.items() if (now - w.last_used) > WORKER_IDLE_SEC]
            for k in stale:
                evict.append(self._workers.pop(k))
            handle = self._workers.get(machine_id)
            if handle is None and create:
                if len(self._workers) >= MAX_WORKERS:
                    oldest = min(self._workers.items(), key=lambda kv: kv[1].last_used)[0]
                    evict.append(self._workers.pop(oldest))
                handle = WorkerHandle(machine_id)
                self._workers[machine_id] = handle
        for w in evict:
            w.close(remove_dir=False)
        return handle

    def close_worker(self, machine_id: str):
        with self._lock:
            w = self._workers.pop(machine_id, None)
        if w is not None:
            # A channel close ends the process, not the device's persistent
            # security state. Kicks and ordinary logouts can both close it.
            w.close(remove_dir=False)

    def close_all(self):
        with self._lock:
            workers = list(self._workers.values())
            self._workers.clear()
        for w in workers:
            w.close(remove_dir=False)


POOL = WorkerPool()


class Handler(BaseHTTPRequestHandler):
    def _management_authorized(self) -> bool:
        return bool(MANAGEMENT_TOKEN) and hmac.compare_digest(
            self.headers.get("Authorization", "").encode("utf-8"),
            f"Bearer {MANAGEMENT_TOKEN}".encode("ascii"))

    def _authorized(self) -> bool:
        if not API_TOKEN:
            return True
        return hmac.compare_digest(self.headers.get("Authorization", "").encode("utf-8"), f"Bearer {API_TOKEN}".encode("ascii"))

    def _reply(self, code: int, payload: dict):
        data = json.dumps(payload).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def _read_json(self) -> dict:
        length = int(self.headers.get("Content-Length", "0"))
        if length < 0 or length > MAX_BODY_BYTES:
            raise ValueError("invalid content length")
        raw = self.rfile.read(length) if length > 0 else b"{}"
        data = json.loads(raw or b"{}")
        if not isinstance(data, dict):
            raise ValueError("expected json object")
        return data

    def do_GET(self):
        if self.path == "/healthz":
            self._reply(200, {
                "ok": True,
                "engine": "qsec-wrapper-node-linux",
                "channel_supported": True,
            })
        elif self.path in ("/management/v1/capabilities", "/management/v1/status", "/management/v1/config"):
            if not self._management_authorized():
                self._reply(401, {"error": "unauthorized"})
                return
            if self.path.endswith("/capabilities"):
                self._reply(200, {"api_version": "1", "capabilities": ["status", "config"]})
            elif self.path.endswith("/status"):
                with POOL._lock:
                    active_workers = len(POOL._workers)
                self._reply(200, {"api_version": "1", "ok": True,
                                  "worker_count": active_workers,
                                  "runtime_ready": os.path.isfile(WRAPPER_PATH)})
            else:
                try:
                    with CONFIG_LOCK:
                        settings = _management_config()
                    self._reply(200, {"settings": settings, "revision": _config_revision(settings),
                                      "restart_required": settings != _initial_management_config})
                except (OSError, ValueError, json.JSONDecodeError):
                    self._reply(500, {"error": "management config cannot be read"})
        else:
            self._reply(404, {"error": "not found"})

    def do_POST(self):
        if self.path in ("/management/v1/validate", "/management/v1/save"):
            if not self._management_authorized():
                self._reply(401, {"error": "unauthorized"})
                return
            try:
                req = self._read_json()
                with CONFIG_LOCK:
                    current = _management_config()
                    if req.get("revision") != _config_revision(current):
                        self._reply(409, {"error": "configuration revision conflict"})
                        return
                    updated = _validate_management_config(req.get("settings"))
                    if self.path.endswith("/save"):
                        _save_management_config(updated)
                self._reply(200, {"settings": updated, "revision": _config_revision(updated),
                                  "restart_required": updated != _initial_management_config})
            except (ValueError, TypeError, OSError, json.JSONDecodeError):
                self._reply(400, {"error": "invalid management config"})
            return
        if not self._authorized():
            self._reply(401, {"error": "unauthorized"})
            return
        try:
            req = self._read_json()
        except Exception as exc:
            self._reply(400, {"error": f"bad request: {exc}"})
            return

        if self.path == "/sign":
            try:
                cmd = validate_cmd(req["cmd"])
                seq = int(req["seq"])
                src_hex = validate_hex(req.get("src", ""))
                uin = validate_uin(req.get("uin", "0"))
                machine_id = validate_machine_id(req.get("machine_id", ""))
                qimei = validate_qimei(req.get("qimei", ""))
            except (KeyError, ValueError, TypeError) as exc:
                self._reply(400, {"error": f"bad request: {exc}"})
                return
            try:
                w = POOL.get(machine_id, create=True)
                assert w is not None
                out = w.sign(cmd, seq, src_hex, uin, qimei)
            except Exception as exc:
                self._reply(500, {"error": str(exc)})
                return
            self._reply(200, out)
            return

        if self.path == "/channel/session":
            try:
                uin = validate_uin(req.get("uin", "0"))
                machine_id = validate_machine_id(req.get("machine_id", ""))
                qimei = validate_qimei(req.get("qimei", ""))
                wait_ms = int(req.get("wait_ms", 25))
            except (ValueError, TypeError) as exc:
                self._reply(400, {"error": f"bad request: {exc}"})
                return
            try:
                w = POOL.get(machine_id, create=True)
                assert w is not None
                res = w.ensure_init(uin, qimei, wait_ms=wait_ms, force=False)
                self._reply(200, {
                    "ok": True,
                    "engine": "qsec-wrapper-node-linux",
                    "requests": res.get("requests", []),
                })
            except Exception as exc:
                self._reply(500, {"error": str(exc)})
            return

        if self.path == "/channel/complete":
            try:
                machine_id = validate_machine_id(req.get("machine_id", ""))
                req_id = int(req["id"])
                ok_flag = bool(req.get("ok", False))
                label = str(req.get("cmd") or req.get("error") or ("ok" if ok_flag else "error"))
                resp_hex = validate_hex(req.get("data", ""))
                wait_ms = int(req.get("wait_ms", 20))
            except (KeyError, ValueError, TypeError) as exc:
                self._reply(400, {"error": f"bad request: {exc}"})
                return
            try:
                w = POOL.get(machine_id, create=False)
                if w is None:
                    self._reply(404, {"error": "session not found"})
                    return
                res = w.complete(req_id, ok_flag, label, resp_hex, wait_ms=wait_ms)
                self._reply(200, res)
            except Exception as exc:
                self._reply(500, {"error": str(exc)})
            return

        if self.path == "/channel/poll":
            try:
                machine_id = validate_machine_id(req.get("machine_id", ""))
                wait_ms = int(req.get("wait_ms", 0))
            except (ValueError, TypeError) as exc:
                self._reply(400, {"error": f"bad request: {exc}"})
                return
            try:
                w = POOL.get(machine_id, create=False)
                if w is None:
                    self._reply(200, {"ok": True, "requests": []})
                    return
                self._reply(200, w.poll(wait_ms=wait_ms))
            except Exception as exc:
                self._reply(500, {"error": str(exc)})
            return

        if self.path == "/channel/close":
            try:
                machine_id = validate_machine_id(req.get("machine_id", ""))
            except ValueError as exc:
                self._reply(400, {"error": f"bad request: {exc}"})
                return
            POOL.close_worker(machine_id)
            self._reply(200, {"ok": True})
            return

        self._reply(404, {"error": "not found"})

    def log_message(self, fmt, *args):
        sys.stderr.write("%s %s\n" % (self.address_string(), fmt % args))


def main() -> int:
    os.makedirs(BASE_DATA_DIR, mode=0o700, exist_ok=True)
    try:
        os.chmod(BASE_DATA_DIR, 0o700)
    except OSError:
        pass
    port = int(os.environ.get("DEEPSUKI_QSIGN_PORT", "18080"))
    host = os.environ.get("DEEPSUKI_QSIGN_HOST", "0.0.0.0")
    argv = sys.argv[1:]
    for i, arg in enumerate(argv):
        if arg == "--port" and i + 1 < len(argv):
            port = int(argv[i + 1])
        elif arg == "--host" and i + 1 < len(argv):
            host = argv[i + 1]

    if not os.path.exists(QSIGN_WORKER):
        print(f"qsign_worker not found at {QSIGN_WORKER}", file=sys.stderr)
        return 1
    if not os.path.exists(WRAPPER_PATH):
        print(f"wrapper.node not found at {WRAPPER_PATH}", file=sys.stderr)
        return 1

    ThreadingHTTPServer.allow_reuse_address = True
    server = ThreadingHTTPServer((host, port), Handler)

    def _shutdown(signum, frame):
        raise KeyboardInterrupt()

    signal.signal(signal.SIGTERM, _shutdown)
    signal.signal(signal.SIGINT, _shutdown)

    print(f"[qsign] listening on http://{host}:{port} (worker={QSIGN_WORKER})", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("[qsign] shutting down...", flush=True)
    finally:
        server.server_close()
        POOL.close_all()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
