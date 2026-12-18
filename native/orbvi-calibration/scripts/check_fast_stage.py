#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Check a staged FAST tool set before it is packaged: manifest, stub flag, format, CPU and paths.

    python3 scripts/check_fast_stage.py stage-dist/linux-arm64 --target linux-arm64
    python3 scripts/check_fast_stage.py <Resources>/orbvi-calibration/stage --target mac-x64 --require

Runs on any host (the macOS packaging host checks Linux and Windows stages too). Fails when:
* the manifest is missing (with --require) or marks stub binaries (unless --allow-stub);
* the manifest was staged for another target;
* a tool is missing or is not an executable of the target's format and CPU (win-arm64 accepts x64,
  which Windows on Arm emulates);
* any staged binary or library keeps a search path or library reference into the build machine
  (absolute LC_RPATH / dylib path on macOS, absolute RPATH / RUNPATH on Linux).
"""

from __future__ import annotations

import argparse
import importlib.util
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOL_NAMES = ("fast_calib", "rig_calib", "fast_visualize")
MANIFEST_NAME = "fast-native.json"
EXPECTED_FORMAT = {"darwin": "macho", "linux": "elf", "windows": "pe"}


def load_native_binary():
    """studio_calibration/native_binary.py without importing the package (which needs the engine)."""
    path = ROOT / "studio_calibration" / "native_binary.py"
    spec = importlib.util.spec_from_file_location("orbvi_native_binary", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


nb = load_native_binary()


def staged_binaries(stage: Path) -> list[Path]:
    found = []
    for folder in (stage / "bin", stage / "lib"):
        if folder.is_dir():
            found += [p for p in sorted(folder.rglob("*")) if p.is_file() and not p.is_symlink()
                      and nb.binary_format(p) in ("macho", "elf", "pe")]
    return found


def check_stage(stage: Path, target: str, *, require: bool = False, allow_stub: bool = False) -> list[str]:
    if target not in nb.TARGETS:
        return [f"unknown target {target}; expected one of {', '.join(nb.TARGETS)}"]
    host_os, host_arch = nb.TARGETS[target]
    manifest_path = stage / MANIFEST_NAME
    if not manifest_path.is_file():
        return [f"{manifest_path} is missing: stage FAST for {target} first"] if require else []
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    problems: list[str] = []
    if manifest.get("stub") is True:
        if not allow_stub:
            problems.append(f"{manifest_path} marks FAST contract stubs; stage real binaries")
        return problems
    staged_for = manifest.get("target")
    compatible = {target} | ({"win-x64"} if target == "win-arm64" else set())
    if staged_for not in compatible:
        problems.append(f"{manifest_path} was staged for {staged_for or 'an unknown target'}, not {target}")
    for name in TOOL_NAMES:
        entry = (manifest.get("tools") or {}).get(name) or {}
        tool = stage / str(entry.get("path", ""))
        if not entry.get("path") or not tool.is_file():
            problems.append(f"{name}: not staged")
            continue
        kind = nb.binary_format(tool)
        if kind != EXPECTED_FORMAT[host_os]:
            problems.append(f"{name}: {nb.FORMAT_LABELS[kind]} is not a {nb.FORMAT_LABELS[EXPECTED_FORMAT[host_os]]} executable")
            continue
        arches = nb.binary_architectures(tool)
        if not nb.arch_runnable(arches, host_os, host_arch):
            problems.append(f"{name}: built for {'/'.join(sorted(arches)) or 'unknown'}, {target} runs {host_arch}")
    for binary in staged_binaries(stage):
        for leak in nb.leaked_paths(binary):
            problems.append(f"{binary.relative_to(stage)}: {leak}")
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("stage", type=Path)
    parser.add_argument("--target", required=True, choices=sorted(nb.TARGETS))
    parser.add_argument("--require", action="store_true", help="fail when no FAST tools are staged")
    parser.add_argument("--allow-stub", action="store_true", help="accept contract stubs (never for releases)")
    args = parser.parse_args(argv)
    problems = check_stage(args.stage, args.target, require=args.require, allow_stub=args.allow_stub)
    for problem in problems:
        print(f"check_fast_stage: {problem}", file=sys.stderr)
    if not problems:
        print(f"check_fast_stage: {args.stage} OK for {args.target}")
    return 1 if problems else 0


if __name__ == "__main__":
    raise SystemExit(main())
