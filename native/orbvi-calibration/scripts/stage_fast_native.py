#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Stage the native FAST tools (fast_calib, rig_calib, fast_visualize) into stage/bin for packaging.

Real binaries (from a ROS-free FAST-Calib2 build/install tree):

    python3 scripts/stage_fast_native.py --from /path/to/fast/install --revision fast-calib2@<sha> \
        --search-dir /opt/homebrew/lib            # macOS: Homebrew PCL / Ceres / OpenCV
    python scripts\\stage_fast_native.py --from C:\\fast\\install --search-dir C:\\vcpkg\\installed\\x64-windows\\bin
    python3 scripts/stage_fast_native.py --from /opt/fast --bundle-libs   # Linux tar.gz

Contract stubs (no real calibration; only to exercise the flow before binaries exist):

    python3 scripts/stage_fast_native.py --stub

Shared libraries:
* macOS: every non-system dylib is copied to stage/lib and rewritten to @loader_path
  (delegates to bundle_macos_stage.py, which also ad-hoc signs).
* Windows: DLL imports are resolved recursively from --search-dir and copied next to
  the .exe files in stage/bin (the loader's application directory).
* Linux: by default nothing is copied (the .deb depends on distro PCL/OpenCV/Ceres);
  --bundle-libs copies ldd-resolved non-glibc libraries to stage/lib and sets
  RPATH=$ORIGIN/../lib with patchelf when it is installed. fast_native.py also
  prepends stage/lib to LD_LIBRARY_PATH.

Writes stage/fast-native.json describing what was staged (revision, stub flag, sha256).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import stat
import struct
import subprocess
import sys
from pathlib import Path

SCRIPTS_DIR = Path(__file__).resolve().parent
DEFAULT_STAGE = SCRIPTS_DIR.parent / "stage"
TOOL_NAMES = ("fast_calib", "rig_calib", "fast_visualize")
MANIFEST_NAME = "fast-native.json"
# Layouts seen in FAST-Calib2 trees: install prefix bin/, catkin-style lib/fast_calib/, build dir.
SOURCE_SUBDIRS = (".", "bin", "lib/fast_calib", "Release", "build", "build/Release")
# visualize.cpp historically built as "visualize"; accept it and stage it as fast_visualize.
TOOL_ALIASES = {"fast_visualize": ("fast_visualize", "visualize")}
WINDOWS_SYSTEM_DLLS = {
    "kernel32.dll", "user32.dll", "gdi32.dll", "advapi32.dll", "shell32.dll", "ole32.dll", "oleaut32.dll",
    "ws2_32.dll", "comdlg32.dll", "comctl32.dll", "shlwapi.dll", "bcrypt.dll", "crypt32.dll", "secur32.dll",
    "dbghelp.dll", "psapi.dll", "rpcrt4.dll", "setupapi.dll", "winmm.dll", "version.dll", "ntdll.dll",
    "msvcrt.dll", "ucrtbase.dll", "opengl32.dll", "glu32.dll", "mfplat.dll", "mf.dll", "mfreadwrite.dll",
    "mfuuid.dll", "dxgi.dll", "d3d11.dll", "iphlpapi.dll", "userenv.dll", "wldap32.dll", "normaliz.dll",
}
LINUX_SYSTEM_PREFIXES = ("linux-vdso", "ld-linux", "libc.so", "libm.so", "libdl.so", "libpthread.so", "librt.so",
                         "libgcc_s.so", "libstdc++.so", "libresolv.so", "libutil.so")


def exe_name(name: str, windows: bool) -> str:
    return name + ".exe" if windows else name


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def _make_executable(path: Path) -> None:
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH | stat.S_IWUSR)


def write_stub_tools(bin_dir: Path, *, python: str | None = None, windows: bool | None = None) -> dict[str, Path]:
    """Create launchers that run fast_stub.py under the contract's tool names."""
    windows = os.name == "nt" if windows is None else windows
    bin_dir.mkdir(parents=True, exist_ok=True)
    stub = bin_dir / "fast_stub.py"
    shutil.copyfile(SCRIPTS_DIR / "fast_stub.py", stub)
    tools: dict[str, Path] = {}
    for name in TOOL_NAMES:
        if windows:
            launcher = bin_dir / f"{name}.cmd"
            interpreter = f'"{python}"' if python else "python"
            launcher.write_text(f'@{interpreter} "%~dp0fast_stub.py" {name} %*\r\n', encoding="utf-8")
        else:
            launcher = bin_dir / name
            interpreter = f'"{python}"' if python else "python3"
            launcher.write_text(f'#!/bin/sh\nexec {interpreter} "$(dirname "$0")/fast_stub.py" {name} "$@"\n',
                                encoding="utf-8")
            _make_executable(launcher)
        tools[name] = launcher
    return tools


def find_tool(source: Path, name: str, windows: bool) -> Path:
    for alias in TOOL_ALIASES.get(name, (name,)):
        for sub in SOURCE_SUBDIRS:
            candidate = source / sub / exe_name(alias, windows)
            if candidate.is_file():
                return candidate
    raise FileNotFoundError(f"{exe_name(name, windows)} not found under {source} ({', '.join(SOURCE_SUBDIRS)})")


def copy_real_tools(source: Path, bin_dir: Path, *, windows: bool) -> dict[str, Path]:
    bin_dir.mkdir(parents=True, exist_ok=True)
    tools: dict[str, Path] = {}
    for name in TOOL_NAMES:
        destination = bin_dir / exe_name(name, windows)
        shutil.copy2(find_tool(source, name, windows), destination)
        _make_executable(destination)
        tools[name] = destination
    return tools


# --- Windows: PE import table walk -------------------------------------------------------------

def pe_imports(path: Path) -> list[str]:
    """DLL names from a PE file's import and delay-import directories."""
    data = path.read_bytes()
    if data[:2] != b"MZ":
        raise ValueError(f"{path} is not a PE file")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError(f"{path} has no PE signature")
    sections, optional_size = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    optional = pe + 24
    magic = struct.unpack_from("<H", data, optional)[0]
    directories = optional + (96 if magic == 0x10B else 112)
    section_table = optional + optional_size
    ranges = []
    for index in range(sections):
        base = section_table + index * 40
        virtual_size, virtual_address, raw_size, raw_pointer = struct.unpack_from("<IIII", data, base + 8)
        ranges.append((virtual_address, max(virtual_size, raw_size), raw_pointer))

    def offset(rva: int) -> int:
        for virtual_address, size, raw_pointer in ranges:
            if virtual_address <= rva < virtual_address + size:
                return rva - virtual_address + raw_pointer
        raise ValueError(f"RVA {rva:#x} outside sections in {path}")

    def name_at(rva: int) -> str:
        start = offset(rva)
        return data[start:data.index(b"\0", start)].decode("ascii")

    names: list[str] = []
    for directory, entry_size, name_field in ((1, 20, 12), (13, 32, 4)):
        rva, size = struct.unpack_from("<II", data, directories + directory * 8)
        if not rva or not size:
            continue
        cursor = offset(rva)
        while True:
            entry = data[cursor:cursor + entry_size]
            if len(entry) < entry_size or not any(entry):
                break
            name_rva = struct.unpack_from("<I", entry, name_field)[0]
            if name_rva:
                names.append(name_at(name_rva))
            cursor += entry_size
    return names


def _is_windows_system_dll(name: str) -> bool:
    lower = name.lower()
    if lower.startswith(("api-ms-win-", "ext-ms-")) or lower in WINDOWS_SYSTEM_DLLS:
        return True
    system_root = os.environ.get("SystemRoot")
    return bool(system_root) and (Path(system_root) / "System32" / name).is_file()


def bundle_windows_dlls(bin_dir: Path, search_dirs: list[Path]) -> list[str]:
    """Copy every non-system DLL the staged executables need into bin_dir."""
    queue = [p for p in sorted(bin_dir.iterdir()) if p.suffix.lower() in (".exe", ".dll")]
    seen: set[str] = {p.name.lower() for p in queue}
    copied: list[str] = []
    missing: list[str] = []
    while queue:
        current = queue.pop(0)
        for dll in pe_imports(current):
            key = dll.lower()
            if key in seen:
                continue
            seen.add(key)
            found = next((d / dll for d in search_dirs if (d / dll).is_file()), None)
            if found is None:
                if not _is_windows_system_dll(dll):
                    missing.append(f"{dll} (needed by {current.name})")
                continue
            destination = bin_dir / found.name
            shutil.copy2(found, destination)
            copied.append(found.name)
            queue.append(destination)
    if missing:
        raise RuntimeError("Unresolved DLLs; pass --search-dir for:\n  " + "\n  ".join(missing))
    return copied


# --- Linux: ldd-based optional bundling ----------------------------------------------------------

def ldd_dependencies(binary: Path) -> dict[str, Path]:
    out = subprocess.run(["ldd", str(binary)], capture_output=True, text=True, check=True).stdout
    deps: dict[str, Path] = {}
    for line in out.splitlines():
        parts = line.strip().split(" => ")
        if len(parts) != 2:
            continue
        name, target = parts[0].strip(), parts[1].split(" (", 1)[0].strip()
        if target == "not found":
            raise RuntimeError(f"{binary.name}: {name} not found")
        if target and not name.startswith(LINUX_SYSTEM_PREFIXES):
            deps[name] = Path(target)
    return deps


def bundle_linux_libs(stage: Path, tools: dict[str, Path]) -> list[str]:
    lib_dir = stage / "lib"
    lib_dir.mkdir(parents=True, exist_ok=True)
    copied: list[str] = []
    for binary in tools.values():
        for name, source in ldd_dependencies(binary).items():
            if not (lib_dir / name).exists():
                shutil.copy2(source.resolve(), lib_dir / name)
                copied.append(name)
    patchelf = shutil.which("patchelf")
    if patchelf:
        for binary in tools.values():
            subprocess.run([patchelf, "--set-rpath", "$ORIGIN/../lib", str(binary)], check=True)
        for name in copied:
            subprocess.run([patchelf, "--set-rpath", "$ORIGIN", str(lib_dir / name)], check=True)
    return copied


def write_manifest(stage: Path, tools: dict[str, Path], *, revision: str, stub: bool, libraries: list[str]) -> Path:
    manifest = {
        "schema_version": "orbvi-fast-native-stage-v1",
        "revision": revision,
        "stub": stub,
        "platform": sys.platform,
        "tools": {name: {"path": path.relative_to(stage).as_posix(), "sha256": sha256(path)}
                  for name, path in tools.items()},
        "bundled_libraries": sorted(libraries),
    }
    path = stage / MANIFEST_NAME
    path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return path


def stage_fast_native(stage: Path, *, source: Path | None, stub: bool, revision: str,
                      search_dirs: list[Path], bundle_libs: bool = False, python: str | None = None) -> dict:
    stage = stage.resolve()
    bin_dir = stage / "bin"
    windows = os.name == "nt"
    if stub:
        tools = write_stub_tools(bin_dir, python=python)
        libraries: list[str] = []
    else:
        if source is None:
            raise ValueError("--from is required unless --stub is given")
        tools = copy_real_tools(source.resolve(), bin_dir, windows=windows)
        if sys.platform == "darwin":
            sys.path.insert(0, str(SCRIPTS_DIR))
            from bundle_macos_stage import bundle_stage
            bundle_stage(stage, search_dirs)
            libraries = sorted(p.name for p in (stage / "lib").glob("*.dylib"))
        elif windows:
            libraries = bundle_windows_dlls(bin_dir, [source.resolve(), *search_dirs])
        else:
            libraries = bundle_linux_libs(stage, tools) if bundle_libs else []
    manifest = write_manifest(stage, tools, revision=revision or ("fast-native-stub" if stub else "fast-native"),
                              stub=stub, libraries=libraries)
    return {"stage": str(stage), "tools": {k: str(v) for k, v in tools.items()}, "manifest": str(manifest),
            "libraries": libraries}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--stage-dir", default=str(DEFAULT_STAGE))
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--from", dest="source", help="FAST-Calib2 ROS-free build or install directory")
    source.add_argument("--stub", action="store_true", help="Stage contract stubs instead of real binaries")
    parser.add_argument("--revision", default="", help="Shown in the UI, e.g. fast-calib2@<git sha>")
    parser.add_argument("--search-dir", action="append", default=[], help="Extra shared-library directory")
    parser.add_argument("--bundle-libs", action="store_true", help="Linux: copy non-glibc libraries into stage/lib")
    parser.add_argument("--python", help="Stub launchers: interpreter path (default python3 / python on PATH)")
    args = parser.parse_args(argv)
    result = stage_fast_native(
        Path(args.stage_dir), source=Path(args.source) if args.source else None, stub=args.stub,
        revision=args.revision, search_dirs=[Path(p).expanduser().resolve() for p in args.search_dir],
        bundle_libs=args.bundle_libs, python=args.python,
    )
    print(json.dumps(result, indent=2))
    if args.stub:
        print("WARNING: staged FAST contract stubs; results are not a calibration. Do not ship.", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
