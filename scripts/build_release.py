#!/usr/bin/env python3
"""Build a release qqnt_onebot and pack it without debug symbols or PDB paths."""

from __future__ import annotations

import argparse
import hashlib
import os
import platform
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import urllib.request
import zipfile
from pathlib import Path

TRANTOR_TAG = "v1.5.28"
TRANTOR_URL = f"https://github.com/an-tao/trantor/archive/refs/tags/{TRANTOR_TAG}.tar.gz"
TRANTOR_SHA256 = "8e3e493427a1704ee0d8cacb65e61b544d4b3a7159f5a4e55517272e1fb25c8f"
ROOT = Path(__file__).resolve().parents[1]

WINDOWS_BANNED = (
    "ssl",
    "crypto",
    "cares",
    "zlib",
    "trantor",
    "vcruntime",
    "msvcp",
    "msvcr",
)
LINUX_BANNED = (
    "libssl",
    "libcrypto",
    "libcares",
    "libz.so",
    "libstdc++",
    "libtrantor",
)


def run(command: list[str]) -> None:
    print("+", " ".join(command), flush=True)
    subprocess.run(command, check=True, cwd=ROOT)


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def fetch_trantor() -> Path:
    destination = ROOT / "build" / "trantor.tar.gz"
    source = ROOT / "build" / f"trantor-{TRANTOR_TAG.removeprefix('v')}"
    destination.parent.mkdir(parents=True, exist_ok=True)
    if not destination.is_file() or sha256(destination) != TRANTOR_SHA256:
        print(f"downloading {TRANTOR_URL}", flush=True)
        urllib.request.urlretrieve(TRANTOR_URL, destination)
    actual = sha256(destination)
    if actual != TRANTOR_SHA256:
        raise SystemExit(f"Trantor archive SHA-256 mismatch: {actual}")
    if not (source / "CMakeLists.txt").is_file():
        with tarfile.open(destination, "r:gz") as archive:
            archive.extractall(ROOT / "build", filter="data")
    if not (source / "CMakeLists.txt").is_file():
        raise SystemExit(f"missing {source / 'CMakeLists.txt'}")
    return source


def check_version_tag() -> None:
    ref = os.environ.get("GITHUB_REF", "")
    prefix = "refs/tags/v"
    if not ref.startswith(prefix):
        return
    expected = ref.removeprefix(prefix)
    header = (ROOT / "qqnt" / "include" / "deepsuki" / "qqnt" / "version.hpp").read_text(encoding="utf-8")
    marker = 'kFrameworkVersion = "'
    start = header.find(marker)
    if start < 0:
        raise SystemExit("kFrameworkVersion was not found")
    start += len(marker)
    actual = header[start:header.find('"', start)]
    if actual != expected:
        raise SystemExit(
            f"tag v{expected} does not match kFrameworkVersion {actual}; "
            "update qqnt/include/deepsuki/qqnt/version.hpp before tagging"
        )


def cmake_configure(source: Path, build: Path, prefix: Path, toolchain: Path, triplet: str, extra: list[str]) -> None:
    command = [
        "cmake", "-S", str(source), "-B", str(build), "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
        f"-DVCPKG_TARGET_TRIPLET={triplet}",
        f"-DVCPKG_INSTALLED_DIR={ROOT / 'vcpkg_installed'}",
        "-DVCPKG_MANIFEST_MODE=OFF",
        f"-DCMAKE_PREFIX_PATH={prefix}",
        "-DCMAKE_POLICY_DEFAULT_CMP0141=OLD",
        "-DCMAKE_INSTALL_PREFIX=" + str(prefix),
    ]
    command.extend(extra)
    run(command)


def pe_sections(data: bytes) -> tuple[int, list[tuple[int, int, int]]]:
    if data[:2] != b"MZ":
        raise SystemExit("not a PE file")
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if data[e_lfanew:e_lfanew + 4] != b"PE\0\0":
        raise SystemExit("bad PE signature")
    section_count = struct.unpack_from("<H", data, e_lfanew + 6)[0]
    optional_size = struct.unpack_from("<H", data, e_lfanew + 20)[0]
    optional = e_lfanew + 24
    magic = struct.unpack_from("<H", data, optional)[0]
    if magic == 0x20B:
        directory = optional + 112
        directory_count_at = optional + 108
    elif magic == 0x10B:
        directory = optional + 96
        directory_count_at = optional + 92
    else:
        raise SystemExit(f"unknown PE magic {magic:#x}")
    directory_count = struct.unpack_from("<I", data, directory_count_at)[0]
    sections = []
    section_off = optional + optional_size
    for index in range(section_count):
        base = section_off + index * 40
        virtual_size, virtual_address, raw_size, raw_pointer = struct.unpack_from("<IIII", data, base + 8)
        sections.append((virtual_address, max(virtual_size, raw_size), raw_pointer))
    return directory if directory_count > 1 else 0, sections


def rva_to_offset(sections: list[tuple[int, int, int]], rva: int) -> int:
    for virtual_address, size, raw_pointer in sections:
        if virtual_address <= rva < virtual_address + size:
            return raw_pointer + (rva - virtual_address)
    raise SystemExit(f"RVA {rva:#x} is outside the PE image")


def pe_data_directories(data: bytes | bytearray) -> tuple[int, int]:
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    optional = e_lfanew + 24
    magic = struct.unpack_from("<H", data, optional)[0]
    if magic == 0x20B:
        count_at = optional + 108
        directory = optional + 112
    elif magic == 0x10B:
        count_at = optional + 92
        directory = optional + 96
    else:
        raise SystemExit(f"unknown PE magic {magic:#x}")
    count = struct.unpack_from("<I", data, count_at)[0]
    return directory, count


def pe_debug_directory(data: bytes) -> tuple[int, int]:
    directory, count = pe_data_directories(data)
    if count <= 6:
        return 0, 0
    return struct.unpack_from("<II", data, directory + 6 * 8)


def strip_pe_codeview(path: Path) -> None:
    """Drop CodeView debug entries so a PDB path cannot ship inside the exe."""
    data = bytearray(path.read_bytes())
    directory, count = pe_data_directories(data)
    if count <= 6:
        path.write_bytes(data)
        return
    debug_entry = directory + 6 * 8
    debug_rva, debug_size = struct.unpack_from("<II", data, debug_entry)
    if debug_rva == 0 or debug_size == 0:
        path.write_bytes(data)
        return
    _, sections = pe_sections(bytes(data))
    offset = rva_to_offset(sections, debug_rva)
    entry_size = 28
    entry_count = debug_size // entry_size
    kept = bytearray()
    for index in range(entry_count):
        base = offset + index * entry_size
        kind, payload_size, payload_rva, payload_ptr = struct.unpack_from("<IIII", data, base + 12)
        if kind == 2:
            for start, size in ((payload_ptr, payload_size),):
                if start and size and start + size <= len(data):
                    data[start:start + size] = b"\0" * size
            if payload_rva and payload_size:
                raw = rva_to_offset(sections, payload_rva)
                if raw + payload_size <= len(data):
                    data[raw:raw + payload_size] = b"\0" * payload_size
            continue
        kept += data[base:base + entry_size]
    data[offset:offset + entry_count * entry_size] = kept + b"\0" * (entry_count * entry_size - len(kept))
    if kept:
        struct.pack_into("<II", data, debug_entry, debug_rva, len(kept))
    else:
        struct.pack_into("<II", data, debug_entry, 0, 0)
    path.write_bytes(data)


def pe_import_names(data: bytes) -> list[str]:
    directory, sections = pe_sections(data)
    if directory == 0:
        return []
    import_rva = struct.unpack_from("<I", data, directory + 8)[0]
    if import_rva == 0:
        return []
    offset = rva_to_offset(sections, import_rva)
    names = []
    for _ in range(256):
        name_rva = struct.unpack_from("<I", data, offset + 12)[0]
        if name_rva == 0:
            break
        name_off = rva_to_offset(sections, name_rva)
        end = data.index(b"\0", name_off)
        names.append(data[name_off:end].decode("ascii", "replace"))
        offset += 20
    return names


def _ascii_span(data: bytes | bytearray, index: int) -> tuple[int, int]:
    start = index
    while start > 0 and 32 <= data[start - 1] < 127:
        start -= 1
    end = index + 4
    while end < len(data) and 32 <= data[end] < 127:
        end += 1
    return start, end


def _utf16_span(data: bytes | bytearray, index: int) -> tuple[int, int]:
    start = index
    while start >= 2 and data[start - 1] == 0 and 32 <= data[start - 2] < 127:
        start -= 2
    end = index + 8
    while end + 1 < len(data) and data[end + 1] == 0 and 32 <= data[end] < 127:
        end += 2
    return start, end


def _is_pdb_path(text: bytes) -> bool:
    return b".pdb" in text and (b"\\" in text or b"/" in text)


def scrub_pdb_paths(data: bytearray) -> int:
    """Zero absolute PDB paths left in the image by the linker."""
    removed = 0
    lowered = bytearray(bytes(data).lower())
    index = 0
    while True:
        found = lowered.find(b".pdb", index)
        if found < 0:
            break
        start, end = _ascii_span(lowered, found)
        if _is_pdb_path(lowered[start:end]):
            data[start:end] = b"\0" * (end - start)
            lowered[start:end] = b"\0" * (end - start)
            removed += 1
        index = end
    for needle in (".pdb".encode("utf-16le"), ".PDB".encode("utf-16le")):
        index = 0
        while True:
            found = data.find(needle, index)
            if found < 0:
                break
            start, end = _utf16_span(data, found)
            chars = bytes(data[start:end:2]).lower()
            if _is_pdb_path(chars):
                data[start:end] = b"\0" * (end - start)
                removed += 1
                index = end
            else:
                index = found + 2
    return removed


def remaining_pdb_path(data: bytes) -> str:
    lowered = data.lower()
    index = 0
    while True:
        found = lowered.find(b".pdb", index)
        if found < 0:
            break
        start, end = _ascii_span(lowered, found)
        if _is_pdb_path(lowered[start:end]):
            return lowered[start:end].decode("ascii", "replace")
        index = end
    needle = ".pdb".encode("utf-16le")
    index = 0
    while True:
        found = data.find(needle, index)
        if found < 0:
            break
        start, end = _utf16_span(data, found)
        chars = bytes(data[start:end:2]).lower()
        if _is_pdb_path(chars):
            return chars.decode("ascii", "replace")
        index = found + 2
    return ""


def assert_windows_binary(path: Path) -> None:
    strip_pe_codeview(path)
    data = bytearray(path.read_bytes())
    removed = scrub_pdb_paths(data)
    path.write_bytes(data)
    print(f"scrubbed {removed} PDB paths", flush=True)
    leftover = remaining_pdb_path(bytes(data))
    if leftover:
        raise SystemExit(f"{path.name} still contains a PDB path: {leftover}")
    imports = pe_import_names(bytes(data))
    print("imports:", ", ".join(imports), flush=True)
    banned = []
    for name in imports:
        lowered = name.lower()
        if lowered in {"z.dll", "zlib1.dll"} or any(token in lowered for token in WINDOWS_BANNED):
            banned.append(name)
    if banned:
        raise SystemExit("release binary still imports non-system libraries: " + ", ".join(banned))


def assert_linux_binary(path: Path) -> None:
    if shutil.which("strip"):
        run(["strip", "--strip-unneeded", str(path)])
    readelf = shutil.which("readelf")
    if readelf is None:
        raise SystemExit("readelf is required to check the Linux release binary")
    output = subprocess.check_output([readelf, "-d", str(path)], text=True)
    needed = []
    for line in output.splitlines():
        if "(NEEDED)" not in line or "[" not in line:
            continue
        needed.append(line.split("[", 1)[1].split("]", 1)[0])
    print("needed:", ", ".join(needed), flush=True)
    banned = [name for name in needed if any(name.startswith(token) for token in LINUX_BANNED)]
    if banned:
        raise SystemExit("release binary still needs non-system libraries: " + ", ".join(banned))
    sections = subprocess.check_output([readelf, "-S", str(path)], text=True)
    debug_sections = [line for line in sections.splitlines() if ".debug" in line]
    if debug_sections:
        raise SystemExit("debug sections remain after strip")


def pack(binary: Path, artifact: str) -> Path:
    folder = f"qqnt_onebot-{artifact}"
    output_dir = ROOT / "dist"
    output_dir.mkdir(parents=True, exist_ok=True)
    if any(output_dir.rglob("*.pdb")):
        raise SystemExit("dist already contains a PDB; refusing to publish debug files")
    windows = binary.suffix.lower() == ".exe"
    if windows:
        assert_windows_binary(binary)
        archive_path = output_dir / f"{folder}.zip"
        with zipfile.ZipFile(archive_path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            archive.write(binary, f"{folder}/{binary.name}")
            archive.write(ROOT / "LICENSE", f"{folder}/LICENSE")
    else:
        assert_linux_binary(binary)
        archive_path = output_dir / f"{folder}.tar.gz"
        with tarfile.open(archive_path, "w:gz") as archive:
            info = archive.gettarinfo(binary, f"{folder}/{binary.name}")
            info.mode = stat.S_IRWXU | stat.S_IRGRP | stat.S_IXGRP | stat.S_IROTH | stat.S_IXOTH
            with binary.open("rb") as stream:
                archive.addfile(info, stream)
            archive.add(ROOT / "LICENSE", f"{folder}/LICENSE")
    print(f"{archive_path.name} {sha256(archive_path)}", flush=True)
    return archive_path


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--triplet", required=True)
    parser.add_argument("--artifact", required=True)
    parser.add_argument("--vcpkg-root", type=Path, default=ROOT / "build" / "vcpkg")
    args = parser.parse_args()
    check_version_tag()
    toolchain = args.vcpkg_root / "scripts" / "buildsystems" / "vcpkg.cmake"
    if not toolchain.is_file():
        raise SystemExit(f"missing vcpkg toolchain: {toolchain}")
    trantor = fetch_trantor()
    prefix = ROOT / "build" / "deps"
    windows = platform.system() == "Windows"
    common = [
        "-DBUILD_TESTING=OFF",
        "-DBUILD_SHARED_LIBS=OFF",
    ]
    if windows:
        link = [
            "-DCMAKE_EXE_LINKER_FLAGS=/DEBUG:NONE /PDBALTPATH:%_PDB%",
            "-DCMAKE_EXE_LINKER_FLAGS_RELEASE=/DEBUG:NONE /PDBALTPATH:%_PDB% /INCREMENTAL:NO",
        ]
    else:
        link = [
            "-DCMAKE_EXE_LINKER_FLAGS_RELEASE=-static-libstdc++ -static-libgcc",
            f"-DCMAKE_C_FLAGS=-ffile-prefix-map={ROOT}=.",
            f"-DCMAKE_CXX_FLAGS=-ffile-prefix-map={ROOT}=.",
        ]
    cmake_configure(trantor, ROOT / "build" / "trantor-build", prefix, toolchain, args.triplet, common + link)
    run(["cmake", "--build", str(ROOT / "build" / "trantor-build")])
    run(["cmake", "--install", str(ROOT / "build" / "trantor-build")])
    cmake_configure(
        ROOT,
        ROOT / "build" / "qqnt-build",
        prefix,
        toolchain,
        args.triplet,
        ["-DDEEPSUKI_QQNT_BUILD_TESTS=OFF"] + link,
    )
    run(["cmake", "--build", str(ROOT / "build" / "qqnt-build"), "--target", "qqnt_onebot"])
    binary_name = "qqnt_onebot.exe" if windows else "qqnt_onebot"
    binary = ROOT / "build" / "qqnt-build" / "qqnt" / binary_name
    if not binary.is_file():
        raise SystemExit(f"missing {binary}")
    pack(binary, args.artifact)


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as exc:
        sys.exit(exc.returncode)
