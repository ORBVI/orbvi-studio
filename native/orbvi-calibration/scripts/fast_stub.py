#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Contract stub for the native FAST tools: ``fast_calib``, ``rig_calib`` and ``fast_visualize``.

It produces fixed but schema-correct ``report.json`` / ``scene.json`` /
``visualization.json`` files and the contract's exit codes, so the adapter,
staging and packaging flow can run before real ROS-free binaries exist. Its
numbers are NOT a calibration: never ship a stage built with ``--stub``.

Usage: ``fast_stub.py <tool> <tool arguments...>`` (the staged launchers pass the
tool name). Failure injection for tests, via environment variables:

* ``FAST_STUB_FAIL_CAMERAS=cam1,cam3``: fast_calib rejects those cameras (exit 3).
* ``FAST_STUB_SOLVE_EXIT=6``: rig_calib exit code (0 pass, 6 quality fail, other: failure).
* ``FAST_STUB_VISUALIZE_EXIT=1``: fast_visualize exit code.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import sys
from pathlib import Path

REQUIRED_PARAMS = (
    "camera_config_path", "camera_name", "image_path", "output_path", "serial_number", "lidar_export_dir",
    "marker_size", "delta_width_qr_center", "delta_height_qr_center", "delta_width_circles",
    "delta_height_circles", "marker_ids", "max_incidence_deg", "max_board_reproj_rms_px",
    "min_detected_markers", "board_cauchy_scale_px", "max_plane_points_per_scene", "max_single_center_rmse_m",
)
RUN_DIR = "stub-run"
IDENTITY = [[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0], [0.0, 0.0, 0.0, 1.0]]
LIDAR_CENTERS = [[1.5, 0.25, 0.25], [1.5, -0.25, 0.25], [1.5, -0.25, -0.25], [1.5, 0.25, -0.25]]


def _write(path: Path, value: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding="utf-8")


def _env_int(name: str, default: int) -> int:
    raw = os.environ.get(name, "").strip()
    return int(raw) if raw else default


def fast_calib(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(prog="fast_calib")
    parser.add_argument("--params", required=True)
    params = json.loads(Path(parser.parse_args(argv).params).read_text(encoding="utf-8"))
    missing = [key for key in REQUIRED_PARAMS if key not in params]
    if missing:
        print("fast_calib(stub): missing parameters: " + ", ".join(missing), file=sys.stderr)
        return 2
    for key in ("camera_config_path", "image_path"):
        if not Path(params[key]).is_file():
            print(f"fast_calib(stub): {key} not found: {params[key]}", file=sys.stderr)
            return 2
    if not (Path(params["lidar_export_dir"]) / "export.json").is_file():
        print("fast_calib(stub): lidar_export_dir has no export.json", file=sys.stderr)
        return 2
    camera = params["camera_name"]
    index = int(camera.removeprefix("cam"))
    run = Path(params["output_path"]) / RUN_DIR
    _write(run / "params.echo.json", params)
    failed = camera in {c.strip() for c in os.environ.get("FAST_STUB_FAIL_CAMERAS", "").split(",") if c.strip()}
    code = 3 if failed else 0
    _write(run / "report.json", {
        "schema_version": 1, "stage": "scene_extraction", "stub": True, "exit_code": code,
        "camera_name": camera, "serial_number": params["serial_number"],
        "camera_config_path": params["camera_config_path"], "passed": int(not failed),
        "failure_reason": "stub: injected failure" if failed else "",
        **({} if failed else {"T_cam0_lidar": IDENTITY}),
    })
    if not failed:
        _write(run / "scene.json", {
            "schema_version": 1, "stub": True, "camera_config_path": params["camera_config_path"],
            "scenes": [{"name": params["serial_number"], "lidar_centers": LIDAR_CENTERS,
                        "observations": [{"camera_index": index, "image_centers": [[0.0, 0.0]] * 4}]}],
        })
    return code


def rig_calib(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(prog="rig_calib")
    parser.add_argument("--input", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--serial", required=True)
    args = parser.parse_args(argv)
    manifest = json.loads(Path(args.input).read_text(encoding="utf-8"))
    code = _env_int("FAST_STUB_SOLVE_EXIT", 0)
    run = Path(args.output) / RUN_DIR
    solved = code in (0, 6)
    # Like rig_calib: a verdict only when the manifest gives quality limits ("thresholds").
    gated = "thresholds" in manifest
    report = {
        "schema_version": 1, "stage": "joint_calibration", "stub": True, "exit_code": code,
        "serial_number": args.serial, "camera_config_path": manifest.get("camera_config_path"),
        "quality_gate": "applied" if gated else "not_requested",
        "failure_reason": "" if code == 0 else f"stub: exit {code}",
    }
    if gated:
        report["passed"] = code == 0
    if solved:
        metric = {"name": "stub_center_rms_m", "value": 0.0, "value_valid": 1, "gated": int(gated)}
        if gated:
            metric.update(threshold=0.02, passed=int(code == 0))
        report.update(T_cam0_lidar=IDENTITY,
                      cameras=[{"camera_index": i, "T_cam_lidar": IDENTITY} for i in range(4)], metrics=[metric])
        if "T_imu_lidar" in manifest:
            report["T_imu_lidar"] = manifest["T_imu_lidar"]
    _write(run / "report.json", report)
    if code == 0:
        for index in range(4):
            (run / f"cam{index}_livo2.yaml").write_text(f"# stub extrinsic cam{index}\n", encoding="utf-8")
    return code


def fast_visualize(argv: list[str]) -> int:
    if len(argv) != 3:
        print("usage: fast_visualize <scene.json> <report.json> <out_dir>", file=sys.stderr)
        return 2
    scene_path, report_path, out = Path(argv[0]), Path(argv[1]), Path(argv[2])
    code = _env_int("FAST_STUB_VISUALIZE_EXIT", 0)
    if code:
        return code
    report = json.loads(report_path.read_text(encoding="utf-8"))
    if "T_cam0_lidar" not in report:
        return 0  # Same as visualize.cpp: nothing to project.
    source = json.loads(scene_path.read_text(encoding="utf-8"))
    out.mkdir(parents=True, exist_ok=True)
    views = []
    for si, scene in enumerate(source.get("scenes", [])):
        for observation in scene.get("observations", []):
            image = observation.get("source_image") or observation.get("image")
            index = observation["camera_index"]
            name = f"scene-{si}-cam{index}{Path(image).suffix if image else '.jpg'}"
            if image:
                image_path = Path(image) if Path(image).is_absolute() else scene_path.parent / image
                shutil.copyfile(image_path, out / name)
            views.append({"scene": scene.get("name", ""), "camera_index": index, "image": name,
                          "width": 1280, "height": 1080, "corners": [], "centers": [], "cloud": []})
    _write(out / "visualization.json", {"schema_version": "hscalib-b-visualization-v1",
                                        "stage": report.get("stage", ""), "stub": True,
                                        "views": views, "view_count": len(views)})
    return 0


TOOLS = {"fast_calib": fast_calib, "rig_calib": rig_calib, "fast_visualize": fast_visualize}


def main(argv: list[str] | None = None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    if not argv or argv[0] not in TOOLS:
        print("usage: fast_stub.py {" + ",".join(TOOLS) + "} ...", file=sys.stderr)
        return 2
    return TOOLS[argv[0]](argv[1:])


if __name__ == "__main__":
    raise SystemExit(main())
