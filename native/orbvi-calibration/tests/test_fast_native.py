# SPDX-License-Identifier: MPL-2.0
"""Native (ROS-free) FAST and Kalibr paths: adapter, stubs, staging and native-only readiness."""

import json
import os
import platform
import shutil
import struct
import subprocess
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

ROOT = Path(__file__).resolve().parent.parent
SCRIPTS = ROOT / "scripts"
ENGINE_SCRIPTS = ROOT / "engine" / "scripts"
for entry in (ROOT, SCRIPTS, ENGINE_SCRIPTS):
    if str(entry) not in sys.path:
        sys.path.insert(0, str(entry))

import studio_calibration  # noqa: E402,F401  puts the engine submodule on sys.path
import fast_native  # noqa: E402
import stage_fast_native  # noqa: E402
from calibration_workflow.adapters import collect  # noqa: E402
from studio_calibration import service as service_module, solver_runtime  # noqa: E402
from studio_calibration.solver_runtime import (  # noqa: E402
    SolverRuntimeManager,
    binary_architectures,
    fast_command_state,
    kalibr_command_state,
)
from studio_calibration.service import StudioCalibrationService  # noqa: E402

B_CONFIG = ROOT / "config" / "4vl-b-extraction.json"
ADAPTER = ENGINE_SCRIPTS / "fast_native.py"


def livox(count: int, timebase: int = 1_000) -> bytes:
    header = struct.pack("<QIBBBB", timebase, count, 1, 0, 0, 0)
    return header + b"".join(struct.pack("<IfffBBB", i, 2.0, 0.1 * i, 0.5, 10, 0, 1) for i in range(count))


def make_dataset(root: Path, *, cameras=(0, 1, 2, 3), counts=(3, 4), point_count=None) -> Path:
    dataset = root / "dataset"
    (dataset / "clouds").mkdir(parents=True)
    (dataset / "images").mkdir()
    clouds = []
    for index, count in enumerate(counts):
        path = f"clouds/{index:03d}.livox"
        (dataset / path).write_bytes(livox(count))
        clouds.append({"path": path, "timestamp_ns": 1_700_000_000_000_000_000 + index, "frame_id": "livox_frame"})
    images = []
    for camera in cameras:
        path = f"images/cam{camera}.jpg"
        (dataset / path).write_bytes(b"\xff\xd8jpeg-cam" + bytes([camera]))
        images.append({"camera_index": camera, "path": path})
    export = {"schema_version": "hscalib-b-export-v1", "complete": 1, "clouds": clouds, "images": images,
              "point_count": sum(counts) if point_count is None else point_count,
              "cloud_preview": [[2.0, 0.0, 0.5, 10.0]]}
    (dataset / "export.json").write_text(json.dumps(export), encoding="utf-8")
    return dataset


def tool(bin_dir: Path, name: str) -> Path:
    """A stub tool as this host names it (fast_calib, or fast_calib.cmd on Windows)."""
    return fast_native.tool_path(bin_dir, name)


def stub_bin(root: Path) -> Path:
    bin_dir = root / "stage" / "bin"
    stage_fast_native.write_stub_tools(bin_dir, python=sys.executable)
    return bin_dir


def run_adapter(*args: str, env: dict | None = None) -> subprocess.CompletedProcess:
    # The engine runs the adapter in the job directory, which here is the parent of --output.
    output = Path(args[args.index("--output") + 1]) if "--output" in args else None
    cwd = output.parent if output is not None and output.is_absolute() else None
    if cwd is not None:
        cwd.mkdir(parents=True, exist_ok=True)
    return subprocess.run([sys.executable, str(ADAPTER), *args], capture_output=True, text=True,
                          env={**os.environ, **(env or {})}, timeout=60, check=False, cwd=cwd)


class FastNativeAdapterTest(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = TemporaryDirectory()
        self.root = Path(self._tmp.name)
        self.bin_dir = stub_bin(self.root)
        self.job = self.root / "job"
        (self.job / "inputs").mkdir(parents=True)
        self.camera_config = self.job / "inputs" / "camera_config.yaml"
        # Jobs snapshot the extraction config into inputs/, inside the job directory.
        self.b_config = self.job / "inputs" / "extraction.json"
        self.b_config.write_bytes(B_CONFIG.read_bytes())
        self.camera_config.write_text("%YAML:1.0\ncam0: {}\n", encoding="utf-8")
        self.dataset = make_dataset(self.job)
        self.serial = "job-b-0001"

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def extract(self, env: dict | None = None, dataset: Path | None = None) -> subprocess.CompletedProcess:
        return run_adapter("--bin-dir", str(self.bin_dir), "--mode", "extract", "--input", str(dataset or self.dataset),
                           "--output", str(self.job / "output"), "--camera-config", str(self.camera_config),
                           "--config", str(self.b_config), "--serial", self.serial, env=env)

    def test_parameters_keep_runner_keys_without_ros(self) -> None:
        config = json.loads(B_CONFIG.read_text(encoding="utf-8"))
        params = fast_native.fast_parameters(config)
        for key, value in config["lidar"].items():
            self.assertEqual(params[key], value)
        board = config["board"]
        self.assertEqual(params["marker_size"], board["marker_size"])
        self.assertEqual(params["delta_width_qr_center"], board["marker_half_width"])
        self.assertEqual(params["delta_height_qr_center"], board["marker_half_height"])
        self.assertEqual(params["delta_width_circles"], board["center_width"])
        self.assertEqual(params["delta_height_circles"], board["center_height"])
        self.assertEqual(params["marker_ids"], board["marker_ids"])
        self.assertEqual(params["max_board_reproj_rms_px"], config["solver"]["max_board_reproj_rms_px"])
        self.assertEqual(params["min_detected_markers"], config["solver"]["min_detected_markers"])
        self.assertEqual(params["max_single_center_rmse_m"], config["thresholds"]["max_center_rms_m"])
        self.assertFalse(params["publish_debug"])
        self.assertNotIn("lidar_topic", params)
        self.assertNotIn("bag_path", params)
        # Defaults match runner.py when optional sections are absent.
        minimal = fast_native.fast_parameters({"board": board, "lidar": {}})
        self.assertEqual((minimal["max_incidence_deg"], minimal["max_board_reproj_rms_px"], minimal["min_detected_markers"],
                          minimal["board_cauchy_scale_px"], minimal["max_plane_points_per_scene"],
                          minimal["max_single_center_rmse_m"]), (100, 1, 3, 1, 300, 0.02))

    def test_extract_layout_matches_runner_and_engine_accepts_it(self) -> None:
        proc = self.extract()
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        out = self.job / "output"
        self.assertIn("fast_native: fast_calib = ", proc.stdout)
        for camera in range(4):
            echo = json.loads((out / f"cam{camera}/stub-run/params.echo.json").read_text(encoding="utf-8"))
            self.assertEqual(echo["camera_name"], f"cam{camera}")
            self.assertEqual(echo["lidar_export_dir"], str(self.dataset))
            self.assertEqual(echo["image_path"], str(self.dataset / f"images/cam{camera}.jpg"))
            self.assertEqual(echo["output_path"], str(out / f"cam{camera}"))
            self.assertEqual(echo["serial_number"], self.serial)
            self.assertEqual(echo["camera_config_path"], str(self.camera_config))  # verbatim, not resolved
            self.assertNotIn("bag_path", echo)
        report = json.loads((out / "extraction-report.json").read_text(encoding="utf-8"))
        self.assertEqual(report["accepted_cameras"], 4)
        self.assertEqual([a["exit_code"] for a in report["attempts"]], [0, 0, 0, 0])
        scene_file = json.loads((out / "scene.json").read_text(encoding="utf-8"))
        scene = scene_file["scenes"][0]
        self.assertEqual(scene["name"], self.serial)
        self.assertEqual([o["camera_index"] for o in scene["observations"]], [0, 1, 2, 3])
        for observation in scene["observations"]:
            self.assertTrue(Path(observation["source_image"]).is_file())
            self.assertTrue(Path(observation["source_image"]).is_relative_to(out / "visualization"))
        self.assertEqual(scene["cloud_preview"], [[2.0, 0.0, 0.5, 10.0]])
        self.assertEqual(len(scene["camera_images"]), 4)
        self.assertIn("board", scene_file)
        self.assertNotIn("_report", scene_file)
        visual = json.loads((out / "visualization/visualization.json").read_text(encoding="utf-8"))
        self.assertEqual(visual["view_count"], 4)
        self.assertFalse((out / "capture.bag").exists())

        result = collect({"kind": "extract_b", "id": self.serial, "a_dependency": {"sha256": "x"}}, self.job, 0)
        self.assertTrue(result["extraction_complete"])
        self.assertEqual(result["camera_indices"], [0, 1, 2, 3])

    def test_extract_keeps_accepted_cameras_when_some_fail(self) -> None:
        proc = self.extract(env={"FAST_STUB_FAIL_CAMERAS": "cam1"})
        self.assertEqual(proc.returncode, 0, proc.stderr)
        out = self.job / "output"
        attempts = json.loads((out / "extraction-report.json").read_text(encoding="utf-8"))["attempts"]
        failed = next(a for a in attempts if a["camera_index"] == 1)
        self.assertEqual(failed["exit_code"], 3)
        self.assertEqual(failed["failure_reason"], "stub: injected failure")
        scene = json.loads((out / "scene.json").read_text(encoding="utf-8"))["scenes"][0]
        self.assertEqual([o["camera_index"] for o in scene["observations"]], [0, 2, 3])
        views = json.loads((out / "visualization/visualization.json").read_text(encoding="utf-8"))["views"]
        raw = next(v for v in views if v["camera_index"] == 1)
        self.assertEqual((raw["image"], raw["failure_reason"]), ("raw-cam1.jpg", "stub: injected failure"))

    def test_extract_exits_1_when_no_camera_is_accepted(self) -> None:
        proc = self.extract(env={"FAST_STUB_FAIL_CAMERAS": "cam0,cam1,cam2,cam3"})
        self.assertEqual(proc.returncode, 1)
        self.assertIn("No camera produced an accepted FAST scene", proc.stderr)
        out = self.job / "output"
        self.assertTrue((out / "extraction-report.json").is_file())
        self.assertFalse((out / "scene.json").exists())

    def test_extract_rejects_inconsistent_export_before_running_fast(self) -> None:
        bad = make_dataset(self.job / "bad", point_count=999)
        proc = self.extract(dataset=bad)
        self.assertEqual(proc.returncode, 1)
        self.assertIn("B point count mismatch", proc.stderr)
        self.assertFalse((self.job / "output" / "cam0").exists())
        shutil.rmtree(self.job / "output")
        truncated = make_dataset(self.job / "truncated")
        (truncated / "clouds/000.livox").write_bytes(livox(3)[:-5])
        self.assertIn("Livox point count does not match payload", self.extract(dataset=truncated).stderr)

    def test_extract_fails_when_visualizer_fails_or_tool_missing(self) -> None:
        proc = self.extract(env={"FAST_STUB_VISUALIZE_EXIT": "1"})
        self.assertEqual(proc.returncode, 1)
        self.assertIn("fast_visualize exited 1", proc.stderr)
        tool(self.bin_dir, "rig_calib").unlink()
        solve = run_adapter("--bin-dir", str(self.bin_dir), "--mode", "solve", "--input", "x", "--output",
                            str(self.root / "o"), "--serial", "s")
        self.assertEqual(solve.returncode, 1)
        self.assertIn("missing native tool rig_calib", solve.stderr)

    def test_extract_requires_camera_config_and_config(self) -> None:
        proc = run_adapter("--bin-dir", str(self.bin_dir), "--mode", "extract", "--input", "a", "--output", "b",
                           "--serial", "c")
        self.assertEqual(proc.returncode, 2)
        no_tools = subprocess.run([sys.executable, str(ADAPTER), "--mode", "solve", "--input", "a", "--output", "b",
                                   "--serial", "c"], capture_output=True, text=True, check=False)
        self.assertEqual(no_tools.returncode, 2)
        self.assertIn("--bin-dir or explicit", no_tools.stderr)

    def test_explicit_tool_paths_override_bin_dir(self) -> None:
        other = self.root / "other-bin"
        stage_fast_native.write_stub_tools(other, python=sys.executable)
        tool(self.bin_dir, "fast_calib").unlink()  # --bin-dir alone would now fail
        proc = run_adapter("--bin-dir", str(self.bin_dir), "--fast-calib", str(tool(other, "fast_calib")), "--mode", "extract",
                           "--input", str(self.dataset), "--output", str(self.job / "output"),
                           "--camera-config", str(self.camera_config), "--config", str(self.b_config), "--serial", self.serial)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn(f"fast_calib = {tool(other, 'fast_calib').resolve()}", proc.stdout)
        self.assertIn(f"fast_visualize = {tool(self.bin_dir, 'fast_visualize').resolve()}", proc.stdout)
        missing = run_adapter("--rig-calib", str(other / "nope"), "--visualize", str(tool(other, "fast_visualize")),
                              "--mode", "solve", "--input", "x", "--output", str(self.root / "o"), "--serial", "s")
        self.assertEqual(missing.returncode, 1)
        self.assertIn("native tool rig_calib not found", missing.stderr)

    def _solve_job(self, code: int) -> tuple[Path, subprocess.CompletedProcess]:
        if not (self.job / "output/scene.json").is_file():
            self.assertEqual(self.extract().returncode, 0)
        job = self.root / f"solve-{code}"
        (job / "inputs").mkdir(parents=True)
        camera = job / "inputs" / "camera_config.yaml"
        camera.write_text(self.camera_config.read_text(encoding="utf-8"), encoding="utf-8")
        manifest = json.loads((self.job / "output/scene.json").read_text(encoding="utf-8"))
        manifest["camera_config_path"] = str(camera)
        (job / "inputs/manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
        proc = run_adapter("--bin-dir", str(self.bin_dir), "--mode", "solve", "--input", str(job / "inputs/manifest.json"),
                           "--output", str(job / "output"), "--serial", job.name,
                           env={"FAST_STUB_SOLVE_EXIT": str(code)})
        return job, proc

    def test_solve_passes_exit_codes_through_and_renders_on_0_and_6(self) -> None:
        request = {"kind": "solve_b", "id": "s", "a_dependency": {"sha256": "x"}}
        job, proc = self._solve_job(0)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue((job / "output/visualization/visualization.json").is_file())
        result = collect(request, job, 0)
        self.assertEqual((result["solver_status"], result["quality_status"]), ("succeeded", "passed"))

        job, proc = self._solve_job(6)
        self.assertEqual(proc.returncode, 6)
        self.assertTrue((job / "output/visualization/visualization.json").is_file())
        self.assertEqual(collect(request, job, 6)["quality_status"], "failed")

        job, proc = self._solve_job(3)
        self.assertEqual(proc.returncode, 3)
        self.assertFalse((job / "output/visualization").exists())
        self.assertEqual(collect(request, job, 3)["solver_status"], "failed")

    def test_tool_lookup_and_library_environment(self) -> None:
        expected = self.bin_dir / ("fast_calib.cmd" if os.name == "nt" else "fast_calib")
        self.assertEqual(fast_native.tool_path(self.bin_dir, "fast_calib"), expected)
        (self.bin_dir.parent / "lib").mkdir()
        env = fast_native.tool_environment(self.bin_dir)
        key = "PATH" if os.name == "nt" else ("DYLD_FALLBACK_LIBRARY_PATH" if sys.platform == "darwin" else "LD_LIBRARY_PATH")
        self.assertEqual(env[key].split(os.pathsep)[:2], [str(self.bin_dir), str(self.bin_dir.parent / "lib")])
        with TemporaryDirectory() as other:
            (Path(other) / "fast_calib.exe").write_bytes(b"MZ")
            self.assertEqual(fast_native.tool_path(Path(other), "fast_calib", windows=True).name, "fast_calib.exe")
            with self.assertRaises(fast_native.AdapterError):
                fast_native.tool_path(Path(other), "fast_calib", windows=False)


class FastNativeStagingTest(unittest.TestCase):
    def test_stub_stage_writes_manifest(self) -> None:
        with TemporaryDirectory() as tmp:
            result = stage_fast_native.stage_fast_native(Path(tmp) / "stage", source=None, stub=True, revision="",
                                                         search_dirs=[], python=sys.executable)
            manifest = json.loads(Path(result["manifest"]).read_text(encoding="utf-8"))
            self.assertTrue(manifest["stub"])
            self.assertEqual(manifest["revision"], "fast-native-stub")
            self.assertEqual(set(manifest["tools"]), {"fast_calib", "rig_calib", "fast_visualize"})

    def test_copy_real_tools_accepts_install_layouts(self) -> None:
        with TemporaryDirectory() as tmp:
            source = Path(tmp) / "install"
            (source / "lib/fast_calib").mkdir(parents=True)
            (source / "bin").mkdir()
            for name, where in (("fast_calib", "lib/fast_calib"), ("rig_calib", "lib/fast_calib"), ("visualize", "bin")):
                (source / where / name).write_bytes(b"\x7fELF")
            tools = stage_fast_native.copy_real_tools(source, Path(tmp) / "stage/bin", windows=False)
            self.assertEqual(tools["fast_visualize"].name, "fast_visualize")
            self.assertTrue(os.access(tools["fast_calib"], os.X_OK))
            with self.assertRaises(FileNotFoundError):
                stage_fast_native.copy_real_tools(source, Path(tmp) / "win/bin", windows=True)

    def test_pe_import_walk_and_windows_dll_bundling(self) -> None:
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            bin_dir, deps = root / "bin", root / "vcpkg"
            bin_dir.mkdir()
            deps.mkdir()
            (bin_dir / "fast_calib.exe").write_bytes(minimal_pe(["pcl_common.dll", "KERNEL32.dll"], delay=["opencv_core4.dll"]))
            (deps / "pcl_common.dll").write_bytes(minimal_pe(["boost_system.dll", "api-ms-win-crt-runtime-l1-1-0.dll"]))
            (deps / "opencv_core4.dll").write_bytes(minimal_pe([]))
            (deps / "boost_system.dll").write_bytes(minimal_pe([]))
            self.assertEqual(stage_fast_native.pe_imports(bin_dir / "fast_calib.exe"),
                             ["pcl_common.dll", "KERNEL32.dll", "opencv_core4.dll"])
            copied = stage_fast_native.bundle_windows_dlls(bin_dir, [deps])
            self.assertEqual(sorted(copied), ["boost_system.dll", "opencv_core4.dll", "pcl_common.dll"])
            (deps / "boost_system.dll").unlink()
            (bin_dir / "boost_system.dll").unlink()
            with self.assertRaises(RuntimeError):
                stage_fast_native.bundle_windows_dlls(bin_dir, [deps])


def minimal_pe(imports: list[str], delay: list[str] = (), machine: int = 0x8664) -> bytes:
    """A PE32+ image with one section holding import / delay-import descriptors and DLL names."""
    section_rva, raw = 0x1000, 0x200
    blob = bytearray()
    names = {}
    for name in [*imports, *delay]:
        names[name] = len(blob)
        blob += name.encode() + b"\0"
    import_off = (len(blob) + 3) & ~3
    blob += b"\0" * (import_off - len(blob))
    for name in imports:
        blob += struct.pack("<IIIII", 0, 0, 0, section_rva + names[name], 0)
    blob += b"\0" * 20
    delay_off = len(blob)
    for name in delay:
        blob += struct.pack("<8I", 1, section_rva + names[name], 0, 0, 0, 0, 0, 0)
    blob += b"\0" * 32
    pe = 0x40
    optional_size = 112 + 16 * 8
    header = bytearray(raw)
    header[0:2] = b"MZ"
    struct.pack_into("<I", header, 0x3C, pe)
    header[pe:pe + 4] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", header, pe + 4, machine, 1, 0, 0, 0, optional_size, 0x22)
    optional = pe + 24
    struct.pack_into("<H", header, optional, 0x20B)
    directories = optional + 112
    if imports:
        struct.pack_into("<II", header, directories + 8, section_rva + import_off, (len(imports) + 1) * 20)
    if delay:
        struct.pack_into("<II", header, directories + 13 * 8, section_rva + delay_off, (len(delay) + 1) * 32)
    section = optional + optional_size
    header[section:section + 8] = b".rdata\0\0"
    struct.pack_into("<IIII", header, section + 8, len(blob), section_rva, len(blob), raw)
    return bytes(header) + bytes(blob)


@unittest.skipIf(os.name == "nt", "simulates each host with POSIX stub tools and executes them; "
                 "the Windows target is checked from POSIX hosts with host_os='windows'")
class FastNativeRuntimeTest(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = TemporaryDirectory()
        self.root = Path(self._tmp.name)
        self.bin_dir = stub_bin(self.root)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def tools(self, bin_dir: Path | None = None) -> dict:
        bin_dir = bin_dir or self.bin_dir
        return {"tools": {kind: {"command": [sys.executable, str(ADAPTER), "--bin-dir", str(bin_dir), "--mode", mode],
                                 "revision": "fast-rosfree-test"}
                          for kind, mode in (("extract_b", "extract"), ("solve_b", "solve"))}}

    def check(self, host_os: str, tools: dict) -> dict:
        return SolverRuntimeManager(self.root / "data", host_os=host_os, host_arch="arm64").check(tools)

    def test_native_fast_ready_on_every_os_without_fallback_fields(self) -> None:
        for host_os in ("darwin", "windows", "linux"):
            status = self.check(host_os, self.tools())
            self.assertEqual(set(status), {"host_os", "host_arch", "solvers"})
            fast = status["solvers"]["fast"]
            self.assertEqual((fast["ready"], fast["revision"], fast["error"]), (True, "fast-rosfree-test", None))
            self.assertEqual(set(fast), {"role", "ready", "supported", "revision", "warning", "error"})
            self.assertTrue(fast["supported"])
            kalibr = status["solvers"]["kalibr"]
            self.assertFalse(kalibr["ready"])
            self.assertIn("暂不支持 VINS 求解" if host_os == "windows" else "安装包暂未内置 Kalibr", kalibr["error"])

    def test_stub_manifest_surfaces_warning(self) -> None:
        stage_fast_native.write_manifest(self.bin_dir.parent, {}, revision="stub", stub=True, libraries=[])
        self.assertIn("桩程序", self.check("darwin", self.tools())["solvers"]["fast"]["warning"])

    def test_missing_native_tool_is_an_error(self) -> None:
        (self.bin_dir / "fast_visualize").unlink()
        for host_os in ("darwin", "windows", "linux"):
            fast = self.check(host_os, self.tools())["solvers"]["fast"]
            self.assertFalse(fast["ready"])
            self.assertEqual(fast["revision"], "")
            self.assertIn("本机 FAST 原生工具缺失：fast_visualize", fast["error"])
            self.assertIn("scripts/stage_fast_native.py", fast["error"])
        missing_dir = self.check("darwin", self.tools(self.root / "nowhere"))["solvers"]["fast"]["error"]
        self.assertIn("目录不存在", missing_dir)
        unconfigured = self.check("darwin", {})["solvers"]["fast"]["error"]
        self.assertTrue(unconfigured.startswith("尚未配置 FAST 原生求解"))
        self.assertEqual(unconfigured.count("尚未配置"), 1)

    def test_only_the_native_adapter_is_accepted(self) -> None:
        other = self.root / "solver.sh"
        other.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        other.chmod(0o755)
        tools = {"tools": {kind: {"command": [str(other), "--mode", "extract"]} for kind in ("extract_b", "solve_b")}}
        fast = self.check("linux", tools)["solvers"]["fast"]
        self.assertFalse(fast["ready"])
        self.assertIn("不是 FAST 原生适配器", fast["error"])
        ready, issue = fast_command_state(["no-such-python-here", str(ADAPTER), "--bin-dir", str(self.bin_dir)],
                                          "darwin", "arm64", "extract_b")
        self.assertFalse(ready)
        self.assertIn("Python 解释器", issue)

    def test_explicit_paths_need_only_the_tools_of_their_mode(self) -> None:
        def command(mode: str, **paths: Path) -> list[str]:
            flags = [item for flag, path in paths.items() for item in (f"--{flag.replace('_', '-')}", str(path))]
            return [sys.executable, str(ADAPTER), *flags, "--mode", mode]
        extract = command("extract", fast_calib=self.bin_dir / "fast_calib", visualize=self.bin_dir / "fast_visualize")
        solve = command("solve", rig_calib=self.bin_dir / "rig_calib", visualize=self.bin_dir / "fast_visualize")
        tools = {"tools": {"extract_b": {"command": extract}, "solve_b": {"command": solve}}}
        self.assertTrue(self.check("windows", tools)["solvers"]["fast"]["ready"])
        (self.bin_dir / "rig_calib").unlink()
        self.assertEqual(fast_command_state(extract, "darwin", "arm64"), (True, None))
        ready, issue = fast_command_state(solve, "darwin", "arm64")
        self.assertFalse(ready)
        self.assertIn("rig_calib", issue)

    def test_arch_detection_rejects_unrunnable_binaries(self) -> None:
        mach_x64 = b"\xcf\xfa\xed\xfe" + (0x01000007).to_bytes(4, "little")
        fat = b"\xca\xfe\xba\xbe" + (2).to_bytes(4, "big") + (0x01000007).to_bytes(4, "big") + b"\0" * 16 \
            + (0x0100000C).to_bytes(4, "big") + b"\0" * 16
        elf_x64 = b"\x7fELF" + b"\0" * 14 + (0x3E).to_bytes(2, "little")
        samples = {"mach": mach_x64, "fat": fat, "elf": elf_x64, "pe": minimal_pe([], machine=0xAA64), "sh": b"#!/bin/sh\n"}
        arches = {}
        for name, data in samples.items():
            (self.root / name).write_bytes(data)
            arches[name] = binary_architectures(self.root / name)
        self.assertEqual(arches, {"mach": {"amd64"}, "fat": {"amd64", "arm64"}, "elf": {"amd64"}, "pe": {"arm64"},
                                  "sh": set()})
        (self.bin_dir / "fast_calib").write_bytes(elf_x64)
        command = self.tools()["tools"]["extract_b"]["command"]
        ready, issue = fast_command_state(command, "linux", "arm64")
        self.assertFalse(ready)
        self.assertIn("架构 (amd64) 与本机 (arm64) 不兼容", issue)
        fast = SolverRuntimeManager(self.root / "data", host_os="linux", host_arch="arm64").check(self.tools())
        self.assertFalse(fast["solvers"]["fast"]["ready"])
        (self.bin_dir / "fast_calib").write_bytes(mach_x64)
        with patch.object(solver_runtime, "probe_tool", return_value=None):  # a header, not a program
            self.assertEqual(fast_command_state(command, "darwin", "arm64"), (True, None))  # Rosetta

    def test_executable_format_must_match_the_host(self) -> None:
        elf_arm = b"\x7fELF" + b"\0" * 14 + (0xB7).to_bytes(2, "little")
        command = self.tools()["tools"]["extract_b"]["command"]
        (self.bin_dir / "fast_calib").write_bytes(elf_arm)
        ready, issue = fast_command_state(command, "darwin", "arm64")
        self.assertFalse(ready)
        self.assertIn("不是本机可运行的 Mach-O 可执行文件（检测到 ELF）", issue)
        (self.bin_dir / "fast_calib").write_bytes(minimal_pe([], machine=0xAA64))
        ready, issue = fast_command_state(command, "linux", "arm64")
        self.assertFalse(ready)
        self.assertIn("不是本机可运行的 ELF 可执行文件（检测到 PE (Windows)）", issue)
        (self.bin_dir / "fast_calib").write_bytes(b"\0" * 64)
        ready, issue = fast_command_state(command, "linux", "arm64")
        self.assertIn("检测到 未知格式", issue)

    def test_tool_that_cannot_load_its_libraries_is_not_ready(self) -> None:
        calls = self.root / "calls"
        (self.bin_dir / "fast_calib").write_text(
            "#!/bin/sh\necho x >> " + str(calls) + "\n"
            "echo 'fast_calib: error while loading shared libraries: libpcl_common.so.1.14: "
            "cannot open shared object file: No such file or directory' >&2\nexit 127\n", encoding="utf-8")
        command = self.tools()["tools"]["extract_b"]["command"]
        for _ in range(2):
            ready, issue = fast_command_state(command, "linux", "amd64")
            self.assertFalse(ready)
            self.assertIn("fast_calib 无法启动", issue)
            self.assertIn("libpcl_common.so.1.14", issue)
        self.assertEqual(calls.read_text(encoding="utf-8").count("x"), 1)  # cached per file and modification time
        # An ordinary non-zero exit (usage error) means the program started.
        self.assertIsNone(solver_runtime._loader_failure(2, "usage: fast_calib --params <params.json>"))
        self.assertIsNone(solver_runtime._loader_failure(-6, "terminate called after throwing an instance"))
        self.assertIn("找不到所需的 DLL", solver_runtime._loader_failure(-1073741515, ""))
        self.assertIn("0xC000007B", solver_runtime._loader_failure(0xC000007B, ""))
        self.assertIn("Library not loaded", solver_runtime._loader_failure(-6, "dyld[1]: Library not loaded: @rpath/x"))

    def test_platforms_without_a_native_build_are_reported_as_unsupported(self) -> None:
        status = SolverRuntimeManager(self.root / "d", host_os="linux", host_arch="riscv64").check({})
        fast = status["solvers"]["fast"]
        self.assertEqual((fast["ready"], fast["supported"]), (False, False))
        self.assertIn("暂无 FAST-Calib2 原生构建", fast["error"])
        kalibr = SolverRuntimeManager(self.root / "d", host_os="windows", host_arch="amd64").check({})["solvers"]["kalibr"]
        self.assertEqual((kalibr["ready"], kalibr["supported"]), (False, False))
        self.assertIn("暂不支持 VINS 求解", kalibr["error"])
        for host_os in ("darwin", "linux"):
            kalibr = SolverRuntimeManager(self.root / "d", host_os=host_os, host_arch="arm64").check({})["solvers"]["kalibr"]
            self.assertEqual((kalibr["ready"], kalibr["supported"]), (False, True))

    def test_service_wires_staged_tools_and_refuses_jobs_without_them(self) -> None:
        config = self.root / "config.json"
        legacy = self.root / "tools.json"
        # A FAST command that is not the native adapter is replaced by the staged tools.
        legacy.write_text(json.dumps({"tools": {"extract_b": {"command": ["python3", "old_runner.py"]}}}), encoding="utf-8")
        config.write_text(json.dumps({"tools_file": str(legacy)}), encoding="utf-8")
        with patch.object(service_module, "BUNDLED_FAST_BIN_DIR", self.bin_dir):
            svc = StudioCalibrationService(self.root / "svc", config, auto_worker=False, host_os="darwin", host_arch="arm64")
        command = svc._tools["tools"]["extract_b"]["command"]
        self.assertEqual(command[1:], [str(ADAPTER), "--fast-calib", str(self.bin_dir / "fast_calib"),
                                       "--visualize", str(self.bin_dir / "fast_visualize"), "--mode", "extract"])
        solve = svc._tools["tools"]["solve_b"]["command"]
        self.assertEqual(solve[2:4], ["--rig-calib", str(self.bin_dir / "rig_calib")])
        self.assertTrue(svc.runtime_check(force=True)["solvers"]["fast"]["ready"])
        # Explicit absolute paths let the job snapshot freeze each binary's SHA-256.
        from calibration_workflow.jobs import tool_snapshot
        frozen = tool_snapshot(svc._tools, "solve_b")["command_file_sha256"]
        self.assertIn(str(self.bin_dir / "rig_calib"), frozen)
        self.assertIn(str(self.bin_dir / "fast_visualize"), frozen)
        with patch.object(service_module, "BUNDLED_FAST_BIN_DIR", self.root / "absent"):
            svc = StudioCalibrationService(self.root / "svc2", config, auto_worker=False, host_os="darwin", host_arch="arm64")
        self.assertEqual(svc._tools["tools"]["extract_b"]["command"], ["python3", "old_runner.py"])
        status = svc.status()
        self.assertFalse(status["runtime"]["solvers"]["fast"]["ready"])
        self.assertFalse(status["tools"]["extract_b"]["available"])
        self.assertIn("不是 FAST 原生适配器", status["tools"]["extract_b"]["error"])
        self.assertIn("尚未配置 FAST 原生求解（tools.solve_b）", status["tools"]["solve_b"]["error"])
        with self.assertRaisesRegex(ValueError, "尚未配置 FAST 原生求解"):
            svc.start_solve_b({"sn": "SN", "a_job_id": "x", "scene_job_ids": [f"s{i}" for i in range(12)]})

    def test_tools_json_relative_bin_dir_is_resolved(self) -> None:
        # engine/scripts/... is the current spelling; scripts/... is kept for tools.json files
        # written before the engine moved into the submodule.
        for index, script in enumerate(("engine/scripts/fast_native.py", "scripts/fast_native.py")):
            with self.subTest(script=script):
                tools_file = self.root / "stage" / "tools.json"
                tools_file.write_text(json.dumps({"tools": {
                    kind: {"command": ["python3", script, "--bin-dir", "bin", "--mode", mode]}
                    for kind, mode in (("extract_b", "extract"), ("solve_b", "solve"))}}), encoding="utf-8")
                config = self.root / "config.json"
                config.write_text(json.dumps({"tools_file": str(tools_file)}), encoding="utf-8")
                with patch.object(service_module, "BUNDLED_FAST_BIN_DIR", self.root / "absent"):
                    svc = StudioCalibrationService(self.root / f"svc{index}", config, auto_worker=False,
                                                   host_os="windows", host_arch="arm64")
                command = svc._tools["tools"]["extract_b"]["command"]
                self.assertEqual(command[1], str(ADAPTER.resolve()))
                self.assertEqual(command[3], str(self.bin_dir.resolve()))
                self.assertTrue(svc.runtime_check(force=True)["solvers"]["fast"]["ready"])


HOST_OS = solver_runtime.normalize_os()
HOST_ARCH = solver_runtime.normalize_arch(platform.machine())


@unittest.skipIf(HOST_OS == "windows", "VINS (Kalibr) is not supported on Windows")
class KalibrNativeRuntimeTest(unittest.TestCase):
    """Uses sys.executable as the Kalibr Python, so the checks run against this host."""

    def setUp(self) -> None:
        self._tmp = TemporaryDirectory()
        self.root = Path(self._tmp.name)
        self.prefix = self.root / "kalibr" / "lib" / "site-packages"
        # Importable stand-ins for the Kalibr modules kalibr_native._prepare_kalibr loads.
        for name, body in (("sm/__init__.py", ""), ("kalibr_common/__init__.py", ""),
                           ("kalibr_common/TargetExtractor.py", "def extractCornersFromDataset(*a, **k):\n    pass\n")):
            (self.prefix / name).parent.mkdir(parents=True, exist_ok=True)
            (self.prefix / name).write_text(body, encoding="utf-8")
        env = patch.dict(os.environ)
        env.start()
        self.addCleanup(env.stop)
        os.environ.pop("KALIBR_SCRIPTS", None)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def command(self, mode: str, *, python: str = sys.executable, script: Path | None = None,
                prefix: Path | None = None) -> list[str]:
        script = script or solver_runtime.KALIBR_JOB_SCRIPT_PATH
        return [python, str(script), "--kalibr-prefix", str(prefix or self.prefix), "--mode", mode]

    def tools(self, **kwargs) -> dict:
        return {"tools": {kind: {"command": self.command(mode, **kwargs), "revision": "kalibr-rosfree-test"}
                          for kind, mode in (("export_vins", "export"), ("solve_vins", "solve"))}}

    def check(self, tools: dict, host_os: str = HOST_OS, host_arch: str = HOST_ARCH) -> dict:
        return SolverRuntimeManager(self.root / "data", host_os=host_os, host_arch=host_arch).check(tools)["solvers"]["kalibr"]

    def test_kalibr_job_runner_engine_entry_and_default_parameters_ship(self) -> None:
        self.assertTrue(solver_runtime.KALIBR_JOB_SCRIPT_PATH.is_file())
        self.assertTrue(solver_runtime.KALIBR_NATIVE_SCRIPT_PATH.is_file())
        self.assertTrue(service_module.DEFAULT_VINS_SOLVE_PATH.is_file())

    def test_configured_kalibr_is_ready(self) -> None:
        kalibr = self.check(self.tools())
        self.assertEqual((kalibr["ready"], kalibr["revision"], kalibr["error"]), (True, "kalibr-rosfree-test", None))

    def test_kalibr_that_cannot_be_imported_is_not_ready(self) -> None:
        broken = self.root / "broken-site-packages"
        broken.mkdir()
        ready, issue = kalibr_command_state(self.command("export", prefix=broken), HOST_OS, HOST_ARCH, "export_vins")
        self.assertFalse(ready)
        self.assertIn("Kalibr 环境无法加载", issue)
        self.assertIn("ModuleNotFoundError", issue)

    def test_unconfigured_kalibr_is_not_ready_with_a_hint(self) -> None:
        kalibr = self.check({"tools": {}})
        self.assertFalse(kalibr["ready"])
        self.assertTrue(kalibr["error"].startswith("尚未配置 Kalibr 原生求解"))
        self.assertEqual(kalibr["error"].count("安装包暂未内置 Kalibr"), 1)
        self.assertIn("--kalibr-prefix", kalibr["error"])

    def test_each_requirement_is_checked(self) -> None:
        copy = self.root / "kalibr_job.py"
        shutil.copy(solver_runtime.KALIBR_JOB_SCRIPT_PATH, copy)
        x64_python = self.root / "python-x64"
        x64_python.write_bytes(b"\x7fELF" + b"\0" * 14 + (0x3E).to_bytes(2, "little"))
        x64_python.chmod(0o755)
        cases = {
            "Kalibr 安装目录不存在": self.command("export", prefix=self.root / "missing"),
            "应使用 Studio 自带的": self.command("export", script=copy),
            "找不到 Kalibr 环境的 Python 解释器": self.command("export", python=str(self.root / "no-python")),
            "--mode 应为 export": self.command("solve"),
            "缺少 --kalibr-prefix": [sys.executable, str(solver_runtime.KALIBR_JOB_SCRIPT_PATH), "--mode", "export"],
            "不是 Kalibr 作业入口": [sys.executable, "-m", "something"],
            # The engine's own entry is not a job runner.
            "不是 Kalibr 作业入口 scripts/kalibr_job.py": self.command("export", script=solver_runtime.KALIBR_NATIVE_SCRIPT_PATH),
        }
        for expected, command in cases.items():
            with self.subTest(expected=expected):
                ready, issue = kalibr_command_state(command, HOST_OS, HOST_ARCH, "export_vins")
                self.assertFalse(ready)
                self.assertIn(expected, issue)
        ready, issue = kalibr_command_state(self.command("export", python=str(x64_python)), "linux", "arm64", "export_vins")
        self.assertFalse(ready)
        self.assertIn("架构 (amd64) 与本机 (arm64) 不兼容", issue)
        os.environ["KALIBR_SCRIPTS"] = str(self.root)
        ready, issue = kalibr_command_state(self.command("export"), HOST_OS, HOST_ARCH, "export_vins")
        self.assertFalse(ready)
        self.assertIn("KALIBR_SCRIPTS", issue)

    def test_service_resolves_relative_kalibr_paths_and_gates_jobs(self) -> None:
        tools_file = self.root / "tools.json"
        tools_file.write_text(json.dumps({"tools": {
            kind: {"command": [sys.executable, "scripts/kalibr_job.py", "--kalibr-prefix",
                               "kalibr/lib/site-packages", "--mode", mode], "revision": "kalibr-rosfree-test"}
            for kind, mode in (("export_vins", "export"), ("solve_vins", "solve"))}}), encoding="utf-8")
        config = self.root / "config.json"
        config.write_text(json.dumps({"tools_file": str(tools_file)}), encoding="utf-8")
        with patch.object(service_module, "BUNDLED_FAST_BIN_DIR", self.root / "absent"):
            svc = StudioCalibrationService(self.root / "svc", config, auto_worker=False, host_os=HOST_OS, host_arch=HOST_ARCH)
        command = svc._tools["tools"]["export_vins"]["command"]
        self.assertEqual(command[1], str(solver_runtime.KALIBR_JOB_SCRIPT_PATH.resolve()))
        self.assertEqual(command[3], str(self.prefix.resolve()))
        self.assertTrue(svc.runtime_check(force=True)["solvers"]["kalibr"]["ready"])
        self.assertTrue(svc.status()["tools"]["solve_vins"]["available"])

        tools_file.write_text("{}", encoding="utf-8")
        with patch.object(service_module, "BUNDLED_FAST_BIN_DIR", self.root / "absent"):
            svc = StudioCalibrationService(self.root / "svc2", config, auto_worker=False, host_os=HOST_OS, host_arch=HOST_ARCH)
        with self.assertRaisesRegex(ValueError, "安装包暂未内置 Kalibr"):
            svc.start_export_vins({"sn": "SN", "capture_job_id": "x"})
        self.assertFalse(svc.status()["tools"]["export_vins"]["available"])


if __name__ == "__main__":
    unittest.main()
