#!/usr/bin/env python3
"""Fetch the pinned external runtime package and extract required libraries."""

import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import urllib.request

VERSION = "3.2.35-54395"
URL = "https://qqdl.gtimg.cn/qqfile/QQNT/9.9.37/beta/816b3c79/linuxqq_3.2.35-54395_amd64.deb"
DEB_SHA256 = "7de03862327abbd16da27130413698c9517782b27194afc593bc3abf9b55f9ac"
FILES = {
    "wrapper.node": "dc5209e20002735e31a20c9cded0a807d1db4779277dec66c9221ea28a870328",
    "sharp-lib/libvips-cpp.so.42": "994c562dc1242f07ce62c0c918bd4e49eebf5bb7a0e34726892a4c79ddab3399",
}
ROOT = Path(__file__).resolve().parent


def digest(path: Path) -> str:
    sha = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            sha.update(chunk)
    return sha.hexdigest()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--deb", type=Path, help="use an existing copy of the pinned DEB")
    args = parser.parse_args()
    if os.uname().machine != "x86_64":
        raise SystemExit("Runtime package 3.2.35-54395 requires x86_64")
    if not shutil.which("dpkg-deb"):
        raise SystemExit("dpkg-deb is required to extract the runtime package")
    app = ROOT / "app"
    if all((app / name).is_file() and digest(app / name) == expected for name, expected in FILES.items()):
        print(f"[setup] Runtime {VERSION} libraries already verified", flush=True)
        return
    with tempfile.TemporaryDirectory(prefix="deepsuki-runtime-") as temp:
        temp = Path(temp)
        deb = args.deb
        if deb is None:
            deb = temp / "runtime.deb"
            print(f"[setup] Downloading external runtime {VERSION}", flush=True)
            with urllib.request.urlopen(URL, timeout=60) as response, deb.open("wb") as out:
                shutil.copyfileobj(response, out, length=1024 * 1024)
        if digest(deb) != DEB_SHA256:
            raise SystemExit("Runtime DEB SHA-256 mismatch; no files installed")
        extracted = temp / "extract"
        subprocess.run(["dpkg-deb", "--extract", str(deb), str(extracted)], check=True)
        source = extracted / "opt/QQ/resources/app"
        for name, expected in FILES.items():
            path = source / name
            if not path.is_file() or digest(path) != expected:
                raise SystemExit(f"Extracted file failed SHA-256 validation: {name}")
        for name in FILES:
            target = app / name
            target.parent.mkdir(parents=True, exist_ok=True)
            temporary = target.with_name(target.name + ".tmp")
            shutil.copyfile(source / name, temporary)
            os.replace(temporary, target)
        print(f"[setup] Verified runtime {VERSION} libraries installed locally", flush=True)


if __name__ == "__main__":
    main()
