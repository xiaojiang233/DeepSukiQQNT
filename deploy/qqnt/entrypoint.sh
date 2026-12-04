#!/bin/sh
set -e
umask 077

if [ "$(id -u)" = 0 ]; then
    if ! chown -R deepsuki:deepsuki /data; then
        echo "[warn] chown /data failed; continuing" >&2
    fi
    exec setpriv --reuid=deepsuki --regid=deepsuki --init-groups -- "$0" "$@"
fi

if [ "${1:-}" = "--config" ] && [ -n "${2:-}" ] && [ ! -e "$2" ]; then
    echo "[config] missing $2" >&2
    echo "[config] create it with: docker compose run --rm qqnt --init-config $2" >&2
    exit 1
fi

exec stdbuf -oL -eL /usr/local/bin/qqnt_onebot "$@"
