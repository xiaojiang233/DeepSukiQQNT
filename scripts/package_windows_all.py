"""Build a self-contained Windows x64 QQNT + WebUI + Python bundle from CI outputs."""
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parent.parent
QQNT_ARCHIVE = ROOT / "dist" / "qqnt_onebot-windows-x64.zip"
FRONTEND = ROOT / "webui" / "dist"
STAGE = ROOT / "build" / "windows-bundle" / "DeepSukiQQNT"
OUTPUT = ROOT / "dist" / "DeepSukiQQNT-Windows-x64.zip"


def fail(message: str) -> None:
    raise SystemExit(f"package_windows_all: {message}")


def stage_qqnt() -> None:
    if not QQNT_ARCHIVE.is_file():
        fail(f"missing {QQNT_ARCHIVE}; build the Windows release archive first")
    found_exe = False
    with zipfile.ZipFile(QQNT_ARCHIVE) as archive:
        for item in archive.infolist():
            name = Path(item.filename).name
            if not name or item.is_dir():
                continue
            if name == "qqnt_onebot.exe" or name.lower().endswith(".dll") or name == "LICENSE":
                with archive.open(item) as source, (STAGE / name).open("wb") as target:
                    shutil.copyfileobj(source, target)
                found_exe = found_exe or name == "qqnt_onebot.exe"
    if not found_exe:
        fail("qqnt_onebot.exe is missing from the Windows release archive")


def stage_launcher() -> None:
    for source in (ROOT / "scripts" / "windows_bundle").iterdir():
        if source.is_file():
            shutil.copy2(source, STAGE / source.name)


def stage_webui() -> None:
    if not (FRONTEND / "index.html").is_file():
        fail("webui/dist is missing; run npm run build in webui first")
    webui = STAGE / "webui"
    webui.mkdir(parents=True, exist_ok=True)
    for name in ("server.py", "console_log.py", "qsign_install.py", "qsign_download.py", "requirements.txt"):
        source = ROOT / "webui" / name
        if not source.is_file():
            fail(f"missing webui/{name}")
        shutil.copy2(source, webui / name)
    shutil.copytree(FRONTEND, webui / "dist", dirs_exist_ok=True)
    faces = ROOT / "webui" / "src" / "data" / "faces.json"
    if not faces.is_file():
        fail("missing webui/src/data/faces.json")
    (webui / "src" / "data").mkdir(parents=True, exist_ok=True)
    shutil.copy2(faces, webui / "src" / "data" / "faces.json")


def stage_python() -> Path:
    """Copy the CI interpreter so the bundle needs no system Python."""
    source = Path(sys.base_prefix)
    for name in ("python.exe", "DLLs", "Lib"):
        if not (source / name).exists():
            fail(f"the build interpreter has no {name} at {source}")
    runtime = STAGE / "python"
    runtime.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source / "python.exe", runtime / "python.exe")
    # python*.dll covers python3.dll/python3XX.dll; vcruntime* is needed on
    # machines without the Visual C++ redistributable.
    for pattern in ("python*.dll", "vcruntime*.dll"):
        for dll in source.glob(pattern):
            shutil.copy2(dll, runtime / dll.name)
    shutil.copytree(source / "DLLs", runtime / "DLLs", dirs_exist_ok=True)
    shutil.copytree(source / "Lib", runtime / "Lib", dirs_exist_ok=True,
                    ignore=shutil.ignore_patterns("site-packages", "__pycache__", "test", "tests"))
    license_file = source / "LICENSE.txt"
    if license_file.is_file():
        shutil.copy2(license_file, runtime / "LICENSE.txt")
    site_packages = runtime / "Lib" / "site-packages"
    subprocess.run([sys.executable, "-m", "pip", "install", "--disable-pip-version-check",
                    "--no-compile", "--target", str(site_packages),
                    "-r", str(STAGE / "webui" / "requirements.txt")], check=True)
    check = subprocess.run([str(runtime / "python.exe"), "-c",
                            "import aiohttp, ssl, sqlite3; print(aiohttp.__version__)"],
                           capture_output=True, text=True)
    if check.returncode != 0:
        fail(f"bundled Python cannot import its dependencies:\n{check.stderr}")
    return runtime


def main() -> None:
    if STAGE.exists():
        shutil.rmtree(STAGE)
    STAGE.mkdir(parents=True)
    stage_qqnt()
    stage_launcher()
    stage_webui()
    stage_python()
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(OUTPUT, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
        for path in sorted(STAGE.rglob("*")):
            if path.is_file() and "__pycache__" not in path.parts and path.suffix not in (".pyc", ".pyo"):
                archive.write(path, "DeepSukiQQNT/" + path.relative_to(STAGE).as_posix())
    print(f"Created {OUTPUT} ({OUTPUT.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
