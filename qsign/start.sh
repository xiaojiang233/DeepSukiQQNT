#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT_DIR"

HOST="${DEEPSUKI_QSIGN_HOST:-0.0.0.0}"
PORT="${DEEPSUKI_QSIGN_PORT:-18080}"
MODE="fg"
FORCE_REBUILD=0
FORCE_HEADLESS="${DEEPSUKI_FORCE_HEADLESS_LIBS:-0}"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --host) HOST="$2"; shift 2 ;;
        --port) PORT="$2"; shift 2 ;;
        --daemon|-d) MODE="daemon"; shift ;;
        --test) MODE="test"; shift ;;
        --rebuild) FORCE_REBUILD=1; shift ;;
        --headless-stubs) FORCE_HEADLESS=1; shift ;;
        --install-systemd) MODE="systemd"; shift ;;
        -h|--help)
            cat <<'EOF'
Usage: ./start.sh [options]
  (default)          Check/prepare runtime and start HTTP server in foreground
  --daemon, -d       Start in background, wait for /healthz, write qsign.pid
  --test             Verify worker & loopback /sign + /channel/* and exit
  --host <ip>        Bind address (default: 0.0.0.0, env DEEPSUKI_QSIGN_HOST)
  --port <port>      Listen port (default: 18080, env DEEPSUKI_QSIGN_PORT)
  --rebuild          Recompile bin/qsign_worker and stub/*.so using gcc/g++
  --headless-stubs   Always activate bundled stub_headless libraries
  --install-systemd  Install and start systemd unit deepsuki-qsign.service
EOF
            exit 0
            ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done

if ! command -v python3 >/dev/null 2>&1; then
    echo "[error] python3 is required." >&2
    exit 1
fi
if [[ -n "${DEEPSUKI_SIGNER_DEB:-}" ]]; then
    python3 "$ROOT_DIR/fetch_runtime.py" --deb "$DEEPSUKI_SIGNER_DEB"
else
    python3 "$ROOT_DIR/fetch_runtime.py"
fi

chmod 755 "$ROOT_DIR/start.sh" "$ROOT_DIR/stop.sh" "$ROOT_DIR/src/build.sh" 2>/dev/null || true
chmod 755 "$ROOT_DIR/bin/qsign_worker" 2>/dev/null || true
mkdir -p "$ROOT_DIR/data" "$ROOT_DIR/logs"
if ! chmod 700 "$ROOT_DIR/data" "$ROOT_DIR/logs"; then
    echo "[warn] Could not set permissions on data/ and logs/." >&2
fi

# 1. Verify worker binary compatibility (rebuild if glibc mismatch or missing)
need_build=$FORCE_REBUILD
if [[ ! -x "$ROOT_DIR/bin/qsign_worker" ]]; then
    need_build=1
elif ldd "$ROOT_DIR/bin/qsign_worker" 2>&1 | grep -qE "not found|version .* not found"; then
    echo "[setup] Host glibc/libstdc++ differs from prebuilt worker; rebuilding locally..."
    need_build=1
fi

if [[ "$need_build" -eq 1 ]]; then
    if ! command -v g++ >/dev/null 2>&1 || ! command -v gcc >/dev/null 2>&1; then
        echo "[error] Need gcc & g++ to compile qsign_worker for this host glibc." >&2
        echo "  Ubuntu/Debian: sudo apt-get update && sudo apt-get install -y gcc g++" >&2
        echo "  RHEL/Rocky/CentOS: sudo dnf install -y gcc gcc-c++" >&2
        exit 1
    fi
    bash "$ROOT_DIR/src/build.sh"
fi

# 2. Detect missing system shared libs (libX11 / libXext / libuuid) for headless servers
FALLBACK_DIR="$ROOT_DIR/logs/.headless_active"
rm -rf "$FALLBACK_DIR"
mkdir -p "$FALLBACK_DIR"

BASE_LD="$ROOT_DIR/stub:$ROOT_DIR/app:$ROOT_DIR/app/sharp-lib"
MISSING_LIBS="$(LD_PRELOAD="$ROOT_DIR/stub/libqqhost.so" LD_LIBRARY_PATH="$BASE_LD" ldd "$ROOT_DIR/app/wrapper.node" 2>/dev/null | awk '/=> not found/ {print $1}' || true)"

if [[ "$FORCE_HEADLESS" -eq 1 ]]; then
    cp -f "$ROOT_DIR/stub_headless/"*.so* "$FALLBACK_DIR/"
    export DEEPSUKI_QSIGN_EXTRA_LIB_DIR="$FALLBACK_DIR"
elif [[ -n "$MISSING_LIBS" ]]; then
    echo "[setup] Missing system libs detected: $(echo "$MISSING_LIBS" | tr '\n' ' ')"
    for lib in $MISSING_LIBS; do
        if [[ -f "$ROOT_DIR/stub_headless/$lib" ]]; then
            cp -f "$ROOT_DIR/stub_headless/$lib" "$FALLBACK_DIR/$lib"
            echo "[setup] Activated headless fallback: $lib"
        else
            echo "[warn] Unhandled missing library: $lib" >&2
        fi
    done
    export DEEPSUKI_QSIGN_EXTRA_LIB_DIR="$FALLBACK_DIR"
fi

CHECK_LD="$BASE_LD"
if [[ -n "${DEEPSUKI_QSIGN_EXTRA_LIB_DIR:-}" ]]; then
    CHECK_LD="$CHECK_LD:$DEEPSUKI_QSIGN_EXTRA_LIB_DIR"
fi

# 3. Smoke-check wrapper.node load
echo "[check] Verifying wrapper.node load..."
if ! LD_PRELOAD="$ROOT_DIR/stub/libqqhost.so" LD_LIBRARY_PATH="$CHECK_LD" \
     DEEPSUKI_WRAPPER_PATH="$ROOT_DIR/app/wrapper.node" \
     "$ROOT_DIR/bin/qsign_worker" --check; then
    echo "[error] wrapper.node check failed. Inspect missing libs via ldd." >&2
    LD_PRELOAD="$ROOT_DIR/stub/libqqhost.so" LD_LIBRARY_PATH="$CHECK_LD" ldd "$ROOT_DIR/app/wrapper.node" || true
    exit 1
fi

if [[ "$MODE" == "systemd" ]]; then
    UNIT="/etc/systemd/system/deepsuki-qsign.service"
    if [[ "$(id -u)" -ne 0 ]]; then
        echo "[error] Run with sudo to install systemd service." >&2
        exit 1
    fi
    EXTRA_ENV=""
    if [[ -n "${DEEPSUKI_QSIGN_EXTRA_LIB_DIR:-}" ]]; then
        EXTRA_ENV="Environment=DEEPSUKI_QSIGN_EXTRA_LIB_DIR=$DEEPSUKI_QSIGN_EXTRA_LIB_DIR"
    fi
    sed -e "s|__ROOT_DIR__|$ROOT_DIR|g" \
        -e "s|__HOST__|$HOST|g" \
        -e "s|__PORT__|$PORT|g" \
        -e "s|__EXTRA_ENV__|$EXTRA_ENV|g" \
        "$ROOT_DIR/systemd/deepsuki-qsign.service.in" > "$UNIT"
    systemctl daemon-reload
    systemctl enable --now deepsuki-qsign.service
    systemctl status --no-pager deepsuki-qsign.service || true
    exit 0
fi

if [[ "$MODE" == "test" ]]; then
    TEST_PORT="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')"
    python3 "$ROOT_DIR/qsign_server.py" --host 127.0.0.1 --port "$TEST_PORT" >"$ROOT_DIR/logs/selftest.log" 2>&1 &
    SPID=$!
    trap 'kill "$SPID" 2>/dev/null || true; wait "$SPID" 2>/dev/null || true' EXIT
    python3 - "$TEST_PORT" <<'PY'
import json, os, sys, time, urllib.request
port = int(sys.argv[1])
base = f"http://127.0.0.1:{port}"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
last_err = None
for _ in range(50):
    try:
        with opener.open(f"{base}/healthz", timeout=1) as r:
            h = json.loads(r.read())
            if h.get("ok"):
                break
    except Exception as exc:
        last_err = exc
        time.sleep(0.1)
else:
    raise SystemExit(f"healthz timeout: {last_err}")

def post(path, obj):
    headers = {"Content-Type": "application/json"}
    api_key = os.environ.get("DEEPSUKI_QSIGN_API_TOKEN", "")
    if api_key:
        headers["Authorization"] = "Bearer " + api_key
    req = urllib.request.Request(
        f"{base}{path}",
        data=json.dumps(obj).encode(),
        headers=headers,
        method="POST",
    )
    with opener.open(req, timeout=10) as r:
        return json.loads(r.read())

res = post("/sign", {"cmd": "wtlogin.trans_emp", "seq": 4096, "src": "0011223344556677", "uin": "0"})
sgn_len = len(res["value"]["sign"]) // 2
ext_len = len(res["value"]["extra"]) // 2
reqs = res.get("channel_requests", [])
assert sgn_len == 48 and ext_len == 29, (sgn_len, ext_len)
if reqs:
    comp = post("/channel/complete", {"id": reqs[0]["id"], "ok": True, "cmd": reqs[0]["cmd"], "data": "08001000"})
    assert comp.get("ok") is True
post("/channel/close", {})
print(f"[selftest] PASS: healthz=ok sign={sgn_len}B extra={ext_len}B reqs={len(reqs)} complete_null_ctx=ok")
PY
    exit 0
fi

if [[ "$MODE" == "daemon" ]]; then
    if [[ -f "$ROOT_DIR/qsign.pid" ]] && kill -0 "$(cat "$ROOT_DIR/qsign.pid")" 2>/dev/null; then
        echo "[info] Already running (pid=$(cat "$ROOT_DIR/qsign.pid"))."
        exit 0
    fi
    nohup python3 "$ROOT_DIR/qsign_server.py" --host "$HOST" --port "$PORT" >"$ROOT_DIR/logs/qsign_server.log" 2>&1 &
    PID=$!
    echo "$PID" > "$ROOT_DIR/qsign.pid"
    sleep 0.5
    if kill -0 "$PID" 2>/dev/null; then
        echo "[started] pid=$PID url=http://$HOST:$PORT/sign log=$ROOT_DIR/logs/qsign_server.log"
        if [[ "$HOST" == "0.0.0.0" ]]; then
            echo "[security] Listening on 0.0.0.0:$PORT; restrict access via firewall or SSH tunnel."
        fi
    else
        echo "[error] Server exited early. Check $ROOT_DIR/logs/qsign_server.log" >&2
        tail -n 30 "$ROOT_DIR/logs/qsign_server.log" >&2 || true
        exit 1
    fi
    exit 0
fi

if [[ "$HOST" == "0.0.0.0" ]]; then
    echo "[security] Listening on 0.0.0.0:$PORT; restrict port $PORT via firewall/SSH tunnel on public hosts."
fi
exec python3 "$ROOT_DIR/qsign_server.py" --host "$HOST" --port "$PORT"
