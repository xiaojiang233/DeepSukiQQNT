#!/usr/bin/env python3
"""Package DeepSukiQQNT as an OpenKal bundle (.okb) with okrun and launchers.

Usage:
    python3 scripts/package_openkal.py --out dist/openkal
    python3 scripts/package_openkal.py --target x86_64-openkal --target aarch64-openkal --out dist/openkal
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LAUNCHERS_DIR = ROOT / "deploy" / "openkal"
DEFAULT_TARGETS = ["x86_64-openkal", "aarch64-openkal"]


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--target",
        dest="targets",
        action="append",
        default=None,
        help=(
            "OpenKal target triple (repeatable; default: "
            + ", ".join(DEFAULT_TARGETS)
            + ")"
        ),
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=ROOT / "dist" / "openkal",
        help="Output staging directory",
    )
    parser.add_argument(
        "--okrun",
        type=Path,
        default=None,
        help="Optional path to a prebuilt okrun binary to bundle",
    )
    parser.add_argument(
        "--webui-dist",
        type=Path,
        default=None,
        help="Optional path to built WebUI static assets directory",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Print the mcpp pack command and copy launchers without compiling",
    )
    return parser.parse_args()


def copy_launchers(out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    for name in ("Start-DeepSuki.bat", "Start-DeepSuki.command", "start-deepsuki.sh", "README.md"):
        src = LAUNCHERS_DIR / name
        if not src.is_file():
            raise FileNotFoundError(f"missing launcher asset: {src}")
        dst = out_dir / name
        shutil.copy2(src, dst)
        if name.endswith((".sh", ".command")):
            dst.chmod(dst.stat().st_mode | 0o755)


def main() -> int:
    args = parse_args()
    targets = args.targets or list(DEFAULT_TARGETS)
    out_dir = args.out.resolve()
    cmd = ["mcpp", "pack"]
    for target in targets:
        cmd.extend(["--target", target])
    cmd.extend(["--pkg-format", "okb", "-o", str(out_dir) + "/"])
    print("pack command:", " ".join(cmd))
    if not args.dry_run:
        result = subprocess.run(cmd, cwd=ROOT)
        if result.returncode != 0:
            print(
                "error: mcpp pack failed. If compat.trantor fails on openkal due to "
                "KQueue.cc requiring <sys/event.h>, update compat.trantor in mcpplibs/mwrap first.",
                file=sys.stderr,
            )
            return result.returncode

    copy_launchers(out_dir)
    if args.okrun is not None:
        if not args.okrun.is_file():
            raise FileNotFoundError(f"okrun not found: {args.okrun}")
        dst = out_dir / args.okrun.name
        shutil.copy2(args.okrun, dst)
        dst.chmod(dst.stat().st_mode | 0o755)
    if args.webui_dist is not None:
        if not args.webui_dist.is_dir():
            raise FileNotFoundError(f"webui dist not found: {args.webui_dist}")
        shutil.copytree(args.webui_dist, out_dir / "webui", dirs_exist_ok=True)
    print(f"staged OpenKal bundle assets in {out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
