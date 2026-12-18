#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""ROS-free host adapter for the FAST-Calib2 station B frontend and joint solver.

Drop-in replacement for the Docker image's ``runner.py``: same arguments (plus
tool locations), same output layout, same exit codes. It needs only the Python
standard library and three native executables:

* ``fast_calib --params <params.json>``: single-camera scene extraction that
  reads the SDK ``hscalib-b-export-v1`` dataset directly (``lidar_export_dir``).
* ``rig_calib --input <manifest> --output <dir> --serial <sn>``: joint solve.
* ``fast_visualize <scene.json> <report.json> <out_dir>``: overlay renderer.

Tools are located by explicit ``--fast-calib`` / ``--rig-calib`` / ``--visualize``
paths, else by name in ``--bin-dir`` (``.exe`` on Windows); at least one of these
must be given. Prefer explicit paths: job runners that freeze the SHA-256 of absolute
file paths in the command (hscalib ``tool_snapshot``) then also freeze the binaries.
Shared libraries are found next to each executable or in its sibling ``lib`` directory.

This file is shared verbatim with the hscalib repository; keep it self-contained.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

EXPORT_SCHEMA = "hscalib-b-export-v1"
VISUALIZATION_SCHEMA = "hscalib-b-visualization-v1"
TOOL_NAMES = ("fast_calib", "rig_calib", "fast_visualize")
TOOL_FLAGS = {"fast_calib": "--fast-calib", "rig_calib": "--rig-calib", "fast_visualize": "--visualize"}
# Exit codes of rig_calib after which a report exists and overlays are rendered
# (0: passed, 6: solved but quality gates failed).
SOLVE_RENDER_CODES = (0, 6)
LIVOX_HEADER = struct.Struct("<QIBBBB")
LIVOX_POINT_SIZE = 19  # <IfffBBB


class AdapterError(RuntimeError):
    """A failure that maps to exit code 1, like an uncaught error in runner.py."""


def read_fast_json(path: Path | str) -> dict:
    """Read FAST/OpenCV JSON, which may contain numbers such as ``1.`` that json rejects."""
    raw = Path(path).read_text(encoding="utf-8")
    raw = re.sub(r'"(?:\\.|[^"\\])*"|(-?\d+)\.(?=[eE,\]}\s])',
                 lambda m: m[1] + ".0" if m[1] is not None else m[0], raw)
    return json.loads(raw)


def write_json(path: Path, value: object, *, indent: int | None = 2) -> None:
    path.write_text(json.dumps(value, allow_nan=False, ensure_ascii=False, indent=indent), encoding="utf-8")


def tool_path(bin_dir: Path, name: str, windows: bool | None = None) -> Path:
    """Locate a native tool, honouring Windows executable suffixes."""
    windows = os.name == "nt" if windows is None else windows
    suffixes = (".exe", ".cmd", ".bat", "") if windows else ("",)
    for suffix in suffixes:
        candidate = bin_dir / (name + suffix)
        if candidate.is_file():
            return candidate
    raise AdapterError(f"missing native tool {name} in {bin_dir}")


def resolve_tools(args: argparse.Namespace, needed: tuple[str, ...]) -> dict[str, Path]:
    """Explicit per-tool paths win over lookup in --bin-dir."""
    explicit = {"fast_calib": args.fast_calib, "rig_calib": args.rig_calib, "fast_visualize": args.visualize}
    bin_dir = Path(args.bin_dir).expanduser().resolve() if args.bin_dir else None
    tools = {}
    for name in needed:
        if explicit[name]:
            path = Path(explicit[name]).expanduser().resolve()
            if not path.is_file():
                raise AdapterError(f"native tool {name} not found: {path}")
            tools[name] = path
        elif bin_dir is not None:
            tools[name] = tool_path(bin_dir, name)
        else:
            raise AdapterError(f"no path for native tool {name}: pass {TOOL_FLAGS[name]} or --bin-dir")
    return tools


def tool_environment(tool_dirs: list[Path] | Path) -> dict[str, str]:
    """Child environment that lets bundled shared libraries resolve without global installs."""
    env = os.environ.copy()
    lib_dirs: list[str] = []
    for directory in [tool_dirs] if isinstance(tool_dirs, Path) else tool_dirs:
        for candidate in (directory, directory.parent / "lib"):
            if candidate.is_dir() and str(candidate) not in lib_dirs:
                lib_dirs.append(str(candidate))
    if os.name == "nt":
        key = "PATH"
    elif sys.platform == "darwin":
        # Bundled binaries use @loader_path; this only helps unbundled dev builds.
        key = "DYLD_FALLBACK_LIBRARY_PATH"
    else:
        key = "LD_LIBRARY_PATH"
    existing = env.get(key)
    env[key] = os.pathsep.join([*lib_dirs, *([existing] if existing else [])])
    return env


def describe_tools(tools: dict[str, Path]) -> None:
    """Log which binaries ran (a --bin-dir lookup is not covered by a job's SHA snapshot)."""
    for name, path in tools.items():
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        print(f"fast_native: {name} = {path} sha256={digest}", flush=True)


def livox_header(payload: bytes) -> tuple[int, int]:
    """Validate one SDK Livox CustomMsg payload; return (timebase, point_count)."""
    if len(payload) < LIVOX_HEADER.size:
        raise ValueError("truncated Livox header")
    timebase, count, _lidar_id, _r0, _r1, _r2 = LIVOX_HEADER.unpack_from(payload)
    if len(payload) != LIVOX_HEADER.size + count * LIVOX_POINT_SIZE:
        raise ValueError("Livox point count does not match payload")
    return timebase, count


def load_export(dataset: Path) -> dict:
    """Check an SDK B export the way runner.py's rosbag conversion did, without converting it."""
    exported = json.loads((dataset / "export.json").read_text(encoding="utf-8"))
    if exported.get("schema_version") != EXPORT_SCHEMA or exported.get("complete") != 1:
        raise ValueError("incomplete SDK B export")
    root = dataset.resolve()
    total = 0
    for frame in exported["clouds"]:
        source = (dataset / frame["path"]).resolve()
        if root not in source.parents:
            raise ValueError("cloud path outside dataset")
        total += livox_header(source.read_bytes())[1]
    if not total or total != int(exported["point_count"]):
        raise ValueError("B point count mismatch")
    return exported


def fast_parameters(config: dict) -> dict:
    """FAST parameters from the job's extraction config (same keys as runner.py's ROS params).

    ``lidar_topic``/``bag_path`` are gone: the native tool reads ``lidar_export_dir``.
    """
    board, solver, thresholds = config["board"], config.get("solver", {}), config.get("thresholds", {})
    params = dict(config["lidar"])
    params.update(
        marker_size=board["marker_size"],
        delta_width_qr_center=board["marker_half_width"],
        delta_height_qr_center=board["marker_half_height"],
        delta_width_circles=board["center_width"],
        delta_height_circles=board["center_height"],
        marker_ids=board["marker_ids"],
        max_incidence_deg=config.get("max_incidence_deg", 100),
        max_board_reproj_rms_px=solver.get("max_board_reproj_rms_px", 1),
        min_detected_markers=solver.get("min_detected_markers", 3),
        board_cauchy_scale_px=solver.get("board_cauchy_scale_px", 1),
        max_plane_points_per_scene=solver.get("max_plane_points_per_scene", 300),
        max_single_center_rmse_m=thresholds.get("max_center_rms_m", 0.02),
        publish_debug=False,
    )
    return params


def camera_parameters(base: dict, *, index: int, image: Path, output: Path, serial: str) -> dict:
    return {**base, "camera_name": f"cam{index}", "image_path": str(image),
            "output_path": str(output), "serial_number": serial}


def run_tool(command: list[str], env: dict[str, str]) -> int:
    print("fast_native: run " + subprocess.list2cmdline(command), flush=True)
    return subprocess.call(command, env=env)


def extract(args: argparse.Namespace, tools: dict[str, Path], env: dict[str, str]) -> int:
    # Paths are passed through verbatim (as runner.py did): callers compare them as strings.
    dataset, output = Path(args.input), Path(args.output)
    output.mkdir(exist_ok=False)
    config = json.loads(Path(args.config).read_text(encoding="utf-8"))
    exported = load_export(dataset)
    visualization = output / "visualization"
    visualization.mkdir()
    raw_views = []
    for image in exported["images"]:
        name = "raw-cam" + str(image["camera_index"]) + ".jpg"
        shutil.copy2(dataset / image["path"], visualization / name)
        raw_views.append({"scene": args.serial, "camera_index": image["camera_index"], "image": name,
                          "width": 1280, "height": 1080, "corners": [], "centers": [], "cloud": []})
    base = fast_parameters(config)
    base.update(camera_config_path=args.camera_config, lidar_export_dir=str(dataset))
    accepted, attempts = [], []
    with tempfile.TemporaryDirectory(prefix="hscalib-fast-") as temporary:
        for image in exported["images"]:
            index = image["camera_index"]
            camera_output = output / f"cam{index}"
            params = camera_parameters(base, index=index, image=dataset / image["path"],
                                       output=camera_output, serial=args.serial)
            params_path = Path(temporary) / f"cam{index}-params.json"
            write_json(params_path, params)
            code = run_tool([str(tools["fast_calib"]), "--params", str(params_path)], env)
            reports = list(camera_output.glob("*/report.json"))
            attempt = {"camera_index": index, "exit_code": code}
            if len(reports) == 1:
                attempt["failure_reason"] = read_fast_json(reports[0]).get("failure_reason", "")
            attempts.append(attempt)
            if code == 0:
                scenes = list(camera_output.glob("*/scene.json"))
                if len(scenes) != 1:
                    raise ValueError("FAST did not export exactly one scene")
                item = read_fast_json(scenes[0])
                item["scenes"][0]["observations"][0]["source_image"] = str(dataset / image["path"])
                item["_report"] = str(reports[0])
                accepted.append(item)
    write_json(output / "extraction-report.json", {"stage": "scene_extraction", "attempts": attempts,
                                                   "accepted_cameras": len(accepted)})
    for view in raw_views:
        attempt = next(a for a in attempts if a["camera_index"] == view["camera_index"])
        view["failure_reason"] = attempt.get("failure_reason", "")
    write_json(visualization / "visualization.json", {"schema_version": VISUALIZATION_SCHEMA,
               "stage": "scene_extraction", "views": raw_views, "view_count": len(raw_views)}, indent=None)
    if not accepted:
        raise ValueError("No camera produced an accepted FAST scene; see extraction-report.json and per-camera reports")
    # All runs read the SAME cloud. Preserve the first accepted correspondence
    # and attach other simultaneous image observations to that one board pose.
    combined = accepted[0]
    first_report = combined.pop("_report")
    for item in accepted[1:]:
        item.pop("_report")
    scene = combined["scenes"][0]
    scene["name"] = args.serial
    scene["observations"] = [item["scenes"][0]["observations"][0] for item in accepted]
    scene["cloud_preview"] = exported.get("cloud_preview", [])
    scene["camera_images"] = [{"camera_index": v["camera_index"], "image": str(visualization / v["image"]),
                               "failure_reason": v.get("failure_reason", "")} for v in raw_views]
    # Explicit job configuration is also the joint solver's frozen configuration.
    for key in ("board", "max_incidence_deg", "solver", "thresholds"):
        if key in config:
            combined[key] = config[key]
    write_json(output / "scene.json", combined)
    code = run_tool([str(tools["fast_visualize"]), str(output / "scene.json"), first_report, str(visualization)], env)
    if code != 0:
        raise AdapterError(f"fast_visualize exited {code}")
    # Subsequent solves freeze the original images again; they never depend on
    # mutable dataset files left outside the extraction's recorded artifacts.
    rendered = read_fast_json(visualization / "visualization.json")
    views = rendered["views"]
    for observation in scene["observations"]:
        view = next(v for v in views if v["camera_index"] == observation["camera_index"])
        observation["source_image"] = str(visualization / view["image"])
    used = {v["camera_index"] for v in views}
    views.extend(v for v in raw_views if v["camera_index"] not in used)
    rendered.update(views=views, view_count=len(views))
    write_json(visualization / "visualization.json", rendered, indent=None)
    write_json(output / "scene.json", combined)
    return 0


def solve(args: argparse.Namespace, tools: dict[str, Path], env: dict[str, str]) -> int:
    output = Path(args.output)
    code = run_tool([str(tools["rig_calib"]), "--input", args.input,
                     "--output", str(output), "--serial", args.serial], env)
    reports = list(output.glob("*/report.json"))
    if code in SOLVE_RENDER_CODES and len(reports) == 1:
        rendered = run_tool([str(tools["fast_visualize"]), args.input, str(reports[0]),
                             str(output / "visualization")], env)
        if rendered != 0:
            raise AdapterError(f"fast_visualize exited {rendered}")
    return code


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--bin-dir", help="Directory containing fast_calib, rig_calib, fast_visualize")
    parser.add_argument("--fast-calib", help="Path to fast_calib (overrides --bin-dir)")
    parser.add_argument("--rig-calib", help="Path to rig_calib (overrides --bin-dir)")
    parser.add_argument("--visualize", help="Path to fast_visualize (overrides --bin-dir)")
    parser.add_argument("--mode", choices=("extract", "solve"), required=True)
    parser.add_argument("--input", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--serial", required=True)
    parser.add_argument("--camera-config")
    parser.add_argument("--config")
    args = parser.parse_args(argv)
    if args.mode == "extract" and (not args.camera_config or not args.config):
        parser.error("extract requires --camera-config and --config")
    if not (args.bin_dir or args.fast_calib or args.rig_calib or args.visualize):
        parser.error("give --bin-dir or explicit --fast-calib / --rig-calib / --visualize paths")
    return args


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        needed = ("rig_calib", "fast_visualize") if args.mode == "solve" else ("fast_calib", "fast_visualize")
        tools = resolve_tools(args, needed)
        describe_tools(tools)
        env = tool_environment([path.parent for path in tools.values()])
        return (solve if args.mode == "solve" else extract)(args, tools, env)
    except (AdapterError, ValueError, KeyError, OSError) as error:
        print(f"fast_native: error: {error}", file=sys.stderr, flush=True)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
