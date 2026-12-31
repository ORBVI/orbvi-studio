# SPDX-License-Identifier: MPL-2.0
"""Executable inspection without platform tools: format, CPU architecture, library search paths.

Standard library only and free of package imports, so the staging scripts load it by file path
(``scripts/stage_fast_native.py``, ``scripts/check_fast_stage.py``) on any host, including a macOS
packaging host that checks Linux and Windows stages.
"""

from __future__ import annotations

import struct
from pathlib import Path

MACHO_THIN = (b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe")
MACHO_FAT = (b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf")
MACHO_CPU = {0x01000007: "amd64", 0x0100000C: "arm64"}
ELF_MACHINE = {0x3E: "amd64", 0xB7: "arm64"}
PE_MACHINE = {0x8664: "amd64", 0xAA64: "arm64"}
FORMAT_LABELS = {"macho": "Mach-O", "elf": "ELF", "pe": "PE (Windows)", "script": "脚本", "unknown": "未知格式"}
# Executable format each host can load; scripts are allowed for wrapper launchers and stubs.
HOST_FORMATS = {"darwin": ("macho", "script"), "linux": ("elf", "script"), "windows": ("pe", "script")}

LC_REQ_DYLD = 0x80000000
LC_DYLIB_COMMANDS = {0xC, 0xD, 0x20, 0x18 | LC_REQ_DYLD, 0x1F | LC_REQ_DYLD, 0x23 | LC_REQ_DYLD}
LC_RPATH = 0x1C | LC_REQ_DYLD
DT_NEEDED, DT_STRTAB, DT_RPATH, DT_RUNPATH = 1, 5, 15, 29
# Relocatable search-path prefixes; anything else names a directory of the build machine.
RELATIVE_PREFIXES = ("@loader_path", "@executable_path", "@rpath", "$ORIGIN", "${ORIGIN}")
MACOS_SYSTEM_PREFIXES = ("/usr/lib/", "/System/Library/")
# Loader failures: a missing or incompatible shared library / DLL, or a binary the OS cannot exec.
LOADER_MARKERS = ("error while loading shared libraries", "Library not loaded", "Symbol not found",
                  "image not found", "cannot execute binary file", "Exec format error", "Bad CPU type")
WINDOWS_LOADER_CODES = {0xC0000135: "找不到所需的 DLL", 0xC000007B: "DLL 或程序架构不匹配",
                        0xC0000139: "DLL 缺少入口点", 0xC0000142: "DLL 初始化失败"}
# electron-builder ${os}-${arch} targets used for per-platform stages.
TARGETS = {"mac-arm64": ("darwin", "arm64"), "mac-x64": ("darwin", "amd64"), "linux-x64": ("linux", "amd64"),
           "linux-arm64": ("linux", "arm64"), "win-x64": ("windows", "amd64"), "win-arm64": ("windows", "arm64")}


def _head(path: Path, size: int = 4096) -> bytes:
    try:
        with path.open("rb") as handle:
            return handle.read(size)
    except OSError:
        return b""


def binary_format(path: Path) -> str:
    """'macho', 'elf', 'pe', 'script' (#! or .cmd/.bat), or 'unknown'."""
    head = _head(path)
    if head[:4] in MACHO_THIN + MACHO_FAT:
        return "macho"
    if head[:4] == b"\x7fELF":
        return "elf"
    if head[:2] == b"MZ" and len(head) >= 0x40:
        pe = int.from_bytes(head[0x3C:0x40], "little")
        if head[pe : pe + 4] == b"PE\0\0":
            return "pe"
    if head[:2] == b"#!" or path.suffix.lower() in (".cmd", ".bat"):
        return "script"
    return "unknown"


def binary_architectures(path: Path) -> set[str]:
    """CPU architectures of a Mach-O / ELF / PE executable; empty for scripts or unknown formats."""
    head = _head(path)
    if head[:4] == b"\xcf\xfa\xed\xfe" and len(head) >= 8:
        return {MACHO_CPU.get(int.from_bytes(head[4:8], "little"), "unknown")}
    if head[:4] in MACHO_FAT and len(head) >= 8:
        entry = 32 if head[3] == 0xBF else 20
        count = int.from_bytes(head[4:8], "big")
        return {
            MACHO_CPU.get(int.from_bytes(head[8 + i * entry : 12 + i * entry], "big"), "unknown")
            for i in range(min(count, (len(head) - 8) // entry))
        }
    if head[:4] == b"\x7fELF" and len(head) >= 20:
        return {ELF_MACHINE.get(int.from_bytes(head[18:20], "little"), "unknown")}
    if head[:2] == b"MZ" and len(head) >= 0x40:
        pe = int.from_bytes(head[0x3C:0x40], "little")
        if head[pe : pe + 4] == b"PE\0\0":
            return {PE_MACHINE.get(int.from_bytes(head[pe + 4 : pe + 6], "little"), "unknown")}
    return set()


def arch_runnable(arches: set[str], host_os: str, host_arch: str) -> bool:
    if not arches or host_arch in ("", "unknown") or host_arch in arches:
        return True
    # Rosetta 2 / Windows on Arm run x64 binaries.
    return host_arch == "arm64" and "amd64" in arches and host_os in ("darwin", "windows")


def _cstring(data: bytes, offset: int) -> str:
    end = data.find(b"\0", offset)
    return data[offset : end if end >= 0 else len(data)].decode("utf-8", errors="replace")


def _macho_slices(data: bytes) -> list[int]:
    if data[:4] in MACHO_FAT:
        wide = data[3] == 0xBF
        count = struct.unpack_from(">I", data, 4)[0]
        size = 32 if wide else 20
        return [struct.unpack_from(">Q" if wide else ">I", data, 8 + i * size + 8)[0] for i in range(count)]
    return [0]


def macho_load_paths(path: Path) -> tuple[list[str], list[str]]:
    """(dylib references incl. install name, LC_RPATH entries) over every slice of a Mach-O file."""
    data = path.read_bytes()
    dylibs: list[str] = []
    rpaths: list[str] = []
    for base in _macho_slices(data):
        magic = data[base : base + 4]
        if magic not in MACHO_THIN:
            continue
        ncmds = struct.unpack_from("<I", data, base + 16)[0]
        cursor = base + (32 if magic == b"\xcf\xfa\xed\xfe" else 28)
        for _ in range(ncmds):
            cmd, size = struct.unpack_from("<II", data, cursor)
            if cmd in LC_DYLIB_COMMANDS:
                dylibs.append(_cstring(data, cursor + struct.unpack_from("<I", data, cursor + 8)[0]))
            elif cmd == LC_RPATH:
                rpaths.append(_cstring(data, cursor + struct.unpack_from("<I", data, cursor + 8)[0]))
            if size <= 0:
                break
            cursor += size
    return dylibs, rpaths


def elf_dynamic(path: Path) -> tuple[list[str], list[str]]:
    """(DT_NEEDED, DT_RPATH + DT_RUNPATH entries split on ':') of a 64-bit little-endian ELF file."""
    data = path.read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        return [], []
    phoff = struct.unpack_from("<Q", data, 0x20)[0]
    phentsize, phnum = struct.unpack_from("<HH", data, 0x36)
    loads: list[tuple[int, int, int]] = []
    dynamic: tuple[int, int] | None = None
    for index in range(phnum):
        p_type, _, p_offset, p_vaddr, _, p_filesz = struct.unpack_from("<IIQQQQ", data, phoff + index * phentsize)
        if p_type == 1:
            loads.append((p_vaddr, p_offset, p_filesz))
        elif p_type == 2:
            dynamic = (p_offset, p_filesz)
    if dynamic is None:
        return [], []
    entries: list[tuple[int, int]] = []
    for cursor in range(dynamic[0], dynamic[0] + dynamic[1], 16):
        tag, value = struct.unpack_from("<qQ", data, cursor)
        if tag == 0:
            break
        entries.append((tag, value))
    strtab = next((value for tag, value in entries if tag == DT_STRTAB), None)
    if strtab is None:
        return [], []
    base = next((offset + strtab - vaddr for vaddr, offset, size in loads if vaddr <= strtab < vaddr + size), strtab)
    needed = [_cstring(data, base + value) for tag, value in entries if tag == DT_NEEDED]
    paths = [part for tag, value in entries if tag in (DT_RPATH, DT_RUNPATH)
             for part in _cstring(data, base + value).split(":") if part]
    return needed, paths


def leaked_paths(path: Path) -> list[str]:
    """Library search paths or references that point into the build machine's file system."""
    kind = binary_format(path)
    leaks: list[str] = []
    if kind == "macho":
        dylibs, rpaths = macho_load_paths(path)
        leaks += [f"LC_RPATH {p}" for p in rpaths if not p.startswith(RELATIVE_PREFIXES)]
        leaks += [f"dylib {p}" for p in dylibs
                  if p.startswith("/") and not p.startswith(MACOS_SYSTEM_PREFIXES)]
    elif kind == "elf":
        _, paths = elf_dynamic(path)
        leaks += [f"RUNPATH {p}" for p in paths if not p.startswith(RELATIVE_PREFIXES)]
    return leaks


def loader_failure(returncode: int, output: str) -> str | None:
    """Why the OS could not start a program, or None when it ran (whatever its exit code)."""
    code = returncode & 0xFFFFFFFF
    if code in WINDOWS_LOADER_CODES:
        return f"{WINDOWS_LOADER_CODES[code]}（0x{code:08X}）"
    for line in output.splitlines():
        if any(marker in line for marker in LOADER_MARKERS):
            return line.strip()[:300]
    return None
