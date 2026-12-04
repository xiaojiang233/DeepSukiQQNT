"""Package the built, independently deployable WebUI without local data or secrets."""
from hashlib import sha256
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parent.parent
WEBUI = ROOT / "webui"
RELEASE = ROOT / "release"
FILES = (
    ".dockerignore", "Dockerfile", "README.md", "compose.yaml",
    "compose.qqnt-network.yaml", "package.json", "package-lock.json",
    "requirements.txt", "server.py", "qsign_install.py", "qsign_download.py", "tsconfig.json", "vite.config.ts", "index.html",
)
DIRECTORIES = ("dist", "src", "static")


def main():
    if not (WEBUI / "dist" / "index.html").is_file():
        raise SystemExit("Build webui/dist before packaging (npm run build).")
    paths = [WEBUI / name for name in FILES]
    for directory in DIRECTORIES:
        base = WEBUI / directory
        if not base.is_dir():
            raise SystemExit(f"Missing WebUI directory: {directory}")
        paths.extend(path for path in base.rglob("*") if path.is_file())
    if any(not path.is_file() or path.is_symlink() for path in paths):
        raise SystemExit("WebUI release files must exist and cannot be symlinks.")
    RELEASE.mkdir(exist_ok=True)
    archive = RELEASE / "deepsuki-qqnt-webui.zip"
    with ZipFile(archive, "w", compression=ZIP_DEFLATED, compresslevel=9) as package:
        for path in sorted(paths):
            package.write(path, "webui/" + path.relative_to(WEBUI).as_posix())
    digest = sha256(archive.read_bytes()).hexdigest()
    (RELEASE / "SHA256SUMS.txt").write_text(f"{digest}  {archive.name}\n", encoding="ascii")
    print(f"Created {archive.name} and SHA256SUMS.txt")


if __name__ == "__main__":
    main()
