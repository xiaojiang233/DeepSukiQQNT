#!/usr/bin/env python3
"""Produce a source-only signing-service zip without third-party binaries or runtime data."""
from pathlib import Path
import zipfile

root = Path(__file__).resolve().parent
output = root.parent / "dist" / "deepsuki-qsign-source.zip"
files = [root / name for name in ("README.md", "qsign_server.py", "start.sh", "stop.sh", "fetch_runtime.py", "package_sources.py")]
files += sorted((root / "src").glob("*"))
files += sorted((root / "systemd").glob("*"))
output.parent.mkdir(parents=True, exist_ok=True)
with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
    license_file = root / "LICENSE" if (root / "LICENSE").is_file() else root.parent / "LICENSE"
    archive.write(license_file, "deepsuki-qsign/LICENSE")
    for path in files:
        if path.is_file():
            archive.write(path, "deepsuki-qsign/" + path.relative_to(root).as_posix())
print(output)
