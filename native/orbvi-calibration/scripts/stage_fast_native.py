#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Stage the native FAST tools (fast_calib, rig_calib, fast_visualize) into stage/bin for packaging.

Real binaries (from a ROS-free FAST-Calib2 build/install tree):

    python3 scripts/stage_fast_native.py --from /path/to/fast/install --revision fast-calib2@<sha> \
        --search-dir /opt/homebrew/lib            # macOS: Homebrew PCL / Ceres / OpenCV
    python scripts\\stage_fast_native.py --from C:\\fast\\install --search-dir C:\\vcpkg\\installed\\x64-windows\\bin
    python3 scripts/stage_fast_native.py --from /opt/fast --bundle-libs   # Linux

Release builds stage one directory per installer target (``stage-dist/<target>``, where target is
electron-builder's ``${os}-${arch}``: mac-arm64, mac-x64, linux-x64, linux-arm64, win-x64) with
``--target``; electronBuilderConfig.js packages the matching one as Resources/orbvi-calibration/stage.
Without --target the tools go to stage/ (running the service from a source checkout).

Every run first removes what an earlier run staged (stage/bin, the libraries it listed, the manifest;
the whole directory for --target), so no stub or stale binary survives a re-stage.

Contract stubs (no real calibration; only to exercise the flow before binaries exist):

    python3 scripts/stage_fast_native.py --stub

Shared libraries:
* macOS: every non-system dylib is copied to stage/lib and rewritten to @loader_path
  (delegates to bundle_macos_stage.py, which also ad-hoc signs).
  Absolute LC_RPATH entries (Homebrew Cellar, CI directories) are deleted.
* Windows: DLL imports are resolved recursively from <from>, <from>/bin and --search-dir and copied
  next to the .exe files in stage/bin (the loader's application directory). The MSVC runtime
  (vcruntime*, msvcp*, vcomp*, concrt*) is always bundled, from --search-dir, the Visual Studio
  redistributable directory (%VCToolsRedistDir%) or System32, so the target machine needs no
  VC++ redistributable.
* Linux: needs patchelf. --bundle-libs (used for releases) copies ldd-resolved non-glibc libraries
  to stage/lib and sets RUNPATH=$ORIGIN/../lib; without it, RUNPATH is removed and the distro must
  provide PCL / OpenCV / Ceres. fast_native.py also prepends stage/lib to LD_LIBRARY_PATH.

Real binaries are then verified (scripts/check_fast_stage.py: format, CPU, no build-machine search
paths) and, when the host can run them, started once with --help to prove their libraries load.
Writes fast-native.json describing what was staged (target, revision, stub flag, sha256).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import shutil
import stat
import struct
import subprocess
import sys
from pathlib import Path

SCRIPTS_DIR = Path(__file__).resolve().parent
DEFAULT_STAGE = SCRIPTS_DIR.parent / "stage"
DIST_STAGE = SCRIPTS_DIR.parent / "stage-dist"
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
# The MSVC runtime lives in System32 on build machines but not on every target machine.
MSVC_RUNTIME_PREFIXES = ("vcruntime", "msvcp", "vcomp", "concrt", "vccorlib")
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


def _is_msvc_runtime(name: str) -> bool:
    return name.lower().startswith(MSVC_RUNTIME_PREFIXES)


def msvc_runtime_dirs(arch: str = "x64") -> list[Path]:
    """Visual Studio redistributable CRT / OpenMP directories, then System32."""
    dirs: list[Path] = []
    redist = os.environ.get("VCToolsRedistDir")
    if redist:
        for pattern in ("Microsoft.VC*.CRT", "Microsoft.VC*.OpenMP"):
            dirs += sorted((Path(redist) / arch).glob(pattern))
    system_root = os.environ.get("SystemRoot")
    if system_root:
        dirs.append(Path(system_root) / "System32")
    return dirs


def _is_windows_system_dll(name: str) -> bool:
    lower = name.lower()
    if _is_msvc_runtime(lower):
        return False
    if lower.startswith(("api-ms-win-", "ext-ms-")) or lower in WINDOWS_SYSTEM_DLLS:
        return True
    system_root = os.environ.get("SystemRoot")
    return bool(system_root) and (Path(system_root) / "System32" / name).is_file()


def bundle_windows_dlls(bin_dir: Path, search_dirs: list[Path], runtime_dirs: list[Path] | None = None) -> list[str]:
    """Copy every non-system DLL the staged executables need, MSVC runtime included, into bin_dir."""
    runtime_dirs = msvc_runtime_dirs() if runtime_dirs is None else runtime_dirs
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
            dirs = [*search_dirs, *runtime_dirs] if _is_msvc_runtime(dll) else search_dirs
            found = next((d / dll for d in dirs if (d / dll).is_file()), None)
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


def _patchelf() -> str:
    patchelf = shutil.which("patchelf")
    if not patchelf:
        raise RuntimeError("patchelf is required to stage Linux binaries (apt install patchelf): "
                           "it replaces build-machine RUNPATHs")
    return patchelf


def bundle_linux_libs(stage: Path, tools: dict[str, Path]) -> list[str]:
    lib_dir = stage / "lib"
    lib_dir.mkdir(parents=True, exist_ok=True)
    patchelf = _patchelf()
    copied: list[str] = []
    queue = list(tools.values())
    while queue:  # libraries' own dependencies too (ldd already lists them transitively; this is cheap)
        binary = queue.pop(0)
        for name, source in ldd_dependencies(binary).items():
            if not (lib_dir / name).exists():
                shutil.copy2(source.resolve(), lib_dir / name)
                _make_executable(lib_dir / name)
                copied.append(name)
    for binary in tools.values():
        subprocess.run([patchelf, "--set-rpath", "$ORIGIN/../lib", str(binary)], check=True)
    for name in copied:
        subprocess.run([patchelf, "--set-rpath", "$ORIGIN", str(lib_dir / name)], check=True)
    # Every non-system library must now come from stage/lib, not from the build machine.
    env = {**os.environ, "LD_LIBRARY_PATH": str(lib_dir)}
    for binary in tools.values():
        out = subprocess.run(["ldd", str(binary)], capture_output=True, text=True, check=True, env=env).stdout
        for line in out.splitlines():
            parts = line.strip().split(" => ")
            if len(parts) == 2 and not parts[0].strip().startswith(LINUX_SYSTEM_PREFIXES):
                target = Path(parts[1].split(" (", 1)[0].strip())
                if target.parent.resolve() != lib_dir.resolve():
                    raise RuntimeError(f"{binary.name}: {parts[0].strip()} resolves to {target}, not stage/lib")
    return copied


def strip_linux_runpath(tools: dict[str, Path]) -> None:
    patchelf = _patchelf()
    for binary in tools.values():
        subprocess.run([patchelf, "--remove-rpath", str(binary)], check=True)


def host_target() -> str:
    """electron-builder ${os}-${arch} of this machine."""
    machine = platform.machine().lower()
    arch = "arm64" if machine in ("arm64", "aarch64") else "x64"
    system = "mac" if sys.platform == "darwin" else "win" if os.name == "nt" else "linux"
    return f"{system}-{arch}"


def clear_previous(stage: Path, *, whole: bool) -> None:
    """Remove what an earlier run staged so no stub or stale binary survives."""
    if whole:
        shutil.rmtree(stage, ignore_errors=True)
        return
    manifest = stage / MANIFEST_NAME
    try:
        previous = json.loads(manifest.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        previous = {}
    for name in previous.get("bundled_libraries") or []:
        (stage / "lib" / Path(name).name).unlink(missing_ok=True)
    shutil.rmtree(stage / "bin", ignore_errors=True)
    manifest.unlink(missing_ok=True)


def probe_tools(tools: dict[str, Path], stage: Path) -> list[str]:
    """Start each tool once with --help; report loader failures (missing libraries)."""
    sys.path.insert(0, str(SCRIPTS_DIR))
    from check_fast_stage import nb

    env = os.environ.copy()
    key = "PATH" if os.name == "nt" else "DYLD_FALLBACK_LIBRARY_PATH" if sys.platform == "darwin" else "LD_LIBRARY_PATH"
    env[key] = os.pathsep.join(str(d) for d in (stage / "bin", stage / "lib") if d.is_dir())
    problems = []
    for name, tool in tools.items():
        try:
            proc = subprocess.run([str(tool), "--help"], capture_output=True, text=True, timeout=60, env=env, check=False)
            failure = nb.loader_failure(proc.returncode, proc.stdout + proc.stderr)
        except (OSError, subprocess.TimeoutExpired) as error:
            failure = str(error)
        if failure:
            problems.append(f"{name} cannot start: {failure}")
    return problems


def write_manifest(stage: Path, tools: dict[str, Path], *, revision: str, stub: bool, libraries: list[str],
                   target: str | None = None) -> Path:
    manifest = {
        "schema_version": "orbvi-fast-native-stage-v1",
        "revision": revision,
        "stub": stub,
        "platform": sys.platform,
        "target": target or host_target(),
        "tools": {name: {"path": path.relative_to(stage).as_posix(), "sha256": sha256(path)}
                  for name, path in tools.items()},
        "bundled_libraries": sorted(libraries),
    }
    path = stage / MANIFEST_NAME
    path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return path


def stage_fast_native(stage: Path, *, source: Path | None, stub: bool, revision: str,
                      search_dirs: list[Path], bundle_libs: bool = False, python: str | None = None,
                      target: str | None = None, verify: bool = True) -> dict:
    if target is not None:
        if target != host_target() and not (target == "win-arm64" and host_target() == "win-x64"):
            raise ValueError(f"--target {target} must be staged on a {target} host (this is {host_target()})")
        stage = DIST_STAGE / target if stage == DEFAULT_STAGE else stage
    stage = stage.resolve()
    clear_previous(stage, whole=target is not None and stage.is_relative_to(DIST_STAGE.resolve()))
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
            libraries = bundle_windows_dlls(bin_dir, [source.resolve(), source.resolve() / "bin", *search_dirs])
        elif bundle_libs:
            libraries = bundle_linux_libs(stage, tools)
        else:
            strip_linux_runpath(tools)
            libraries = []
    manifest = write_manifest(stage, tools, revision=revision or ("fast-native-stub" if stub else "fast-native"),
                              stub=stub, libraries=libraries, target=target)
    if not stub and verify:
        sys.path.insert(0, str(SCRIPTS_DIR))
        from check_fast_stage import check_stage

        problems = check_stage(stage, target or host_target(), require=True) + probe_tools(tools, stage)
        if problems:
            raise RuntimeError("staged FAST tools failed verification:\n  " + "\n  ".join(problems))
    return {"stage": str(stage), "tools": {k: str(v) for k, v in tools.items()}, "manifest": str(manifest),
            "libraries": libraries}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--stage-dir", default=str(DEFAULT_STAGE))
    parser.add_argument("--target", choices=("mac-arm64", "mac-x64", "linux-x64", "linux-arm64", "win-x64", "win-arm64"),
                        help="Installer target; stages into stage-dist/<target> (default --stage-dir: stage/)")
    parser.add_argument("--no-verify", action="store_true", help="Skip the format / path / start-up checks")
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
        bundle_libs=args.bundle_libs, python=args.python, target=args.target, verify=not args.no_verify,
    )
    print(json.dumps(result, indent=2))
    if args.stub:
        print("WARNING: staged FAST contract stubs; results are not a calibration. Do not ship.", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
