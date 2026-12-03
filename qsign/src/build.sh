#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
mkdir -p "$ROOT_DIR/bin" "$ROOT_DIR/stub" "$ROOT_DIR/stub_headless"

CC="${CC:-gcc}"
CXX="${CXX:-g++}"

echo "[build] Compiling stub libraries..."
"$CC" -O2 -shared -fPIC -o "$ROOT_DIR/stub/libqqhost.so" \
    "$SCRIPT_DIR/stub_impl.c" "$SCRIPT_DIR/stub_asm.S"
"$CC" -O2 -shared -fPIC -o "$ROOT_DIR/stub/libbugly.so" "$SCRIPT_DIR/stub.c"
"$CC" -O2 -shared -fPIC -o "$ROOT_DIR/stub/libX11-xcb.so.1" "$SCRIPT_DIR/stub.c"

"$CC" -O2 -shared -fPIC -o "$ROOT_DIR/stub_headless/libX11.so.6" "$SCRIPT_DIR/headless_x11.c"
"$CC" -O2 -shared -fPIC -o "$ROOT_DIR/stub_headless/libXext.so.6" "$SCRIPT_DIR/stub.c"
"$CC" -O2 -shared -fPIC -Wl,--version-script="$SCRIPT_DIR/uuid.ver" \
    -o "$ROOT_DIR/stub_headless/libuuid.so.1" "$SCRIPT_DIR/headless_uuid.c"

echo "[build] Compiling qsign_worker..."
CXX_EXTRA=""
if "$CXX" -static-libstdc++ -static-libgcc -x c++ - -o /dev/null <<<"int main(){return 0;}" 2>/dev/null; then
    CXX_EXTRA="-static-libstdc++ -static-libgcc"
fi
"$CXX" -O2 -std=c++17 -pthread $CXX_EXTRA \
    -o "$ROOT_DIR/bin/qsign_worker" "$SCRIPT_DIR/qsign_worker.cpp" -ldl

chmod 755 "$ROOT_DIR/bin/qsign_worker" "$ROOT_DIR/stub/"*.so* "$ROOT_DIR/stub_headless/"*.so*
echo "[build] Done."
