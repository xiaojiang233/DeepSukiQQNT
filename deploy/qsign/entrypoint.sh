#!/bin/sh
set -e

if [ "$(id -u)" = 0 ]; then
    mkdir -p /opt/deepsuki-qsign/app /opt/deepsuki-qsign/data /opt/deepsuki-qsign/logs
    # The runtime package is unpacked on the app volume, not in the small /tmp tmpfs.
    rm -rf /opt/deepsuki-qsign/app/.tmp
    mkdir -p /opt/deepsuki-qsign/app/.tmp
    for dir in \
        /opt/deepsuki-qsign/app \
        /opt/deepsuki-qsign/data \
        /opt/deepsuki-qsign/logs
    do
        if ! chown -R deepsuki:deepsuki "$dir"; then
            echo "[warn] chown $dir failed; continuing" >&2
        fi
    done
    exec setpriv --reuid=deepsuki --regid=deepsuki --init-groups -- "$0" "$@"
fi

exec "$@"
