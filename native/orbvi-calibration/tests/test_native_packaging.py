# SPDX-License-Identifier: MPL-2.0
"""Packaging of the native FAST tools and Studio-side safety: binary inspection, stage checks,
re-staging, Windows runtime DLLs, portable tool configuration, stub results and job environment."""

import json
import os
import struct
import sys
import unittest
import uuid
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

ROOT = Path(__file__).resolve().parent.parent
SCRIPTS = ROOT / "scripts"
for entry in (ROOT, SCRIPTS):
    if str(entry) not in sys.path:
        sys.path.insert(0, str(entry))

import studio_calibration  # noqa: E402,F401  puts the engine submodule on sys.path
import check_fast_stage  # noqa: E402
import stage_fast_native  # noqa: E402
from studio_calibration import native_binary as nb, service as service_module  # noqa: E402
from studio_calibration.service import STUDIO_A_SAMPLING, StudioCalibrationService, _normalize_tools_config  # noqa: E402
from test_fast_native import minimal_pe  # noqa: E402


def elf(needed=("libpcl_common.so.1.14",), runpath="$ORIGIN/../lib", machine=0x3E) -> bytes:
    """A 64-bit little-endian ELF executable with PT_LOAD, PT_DYNAMIC, DT_NEEDED and DT_RUNPATH."""
    strtab = b"\0"
    offsets = {}
    for value in (*needed, runpath):
        offsets[value] = len(strtab)
        strtab += value.encode() + b"\0"
    header_size, ph_size = 64, 56
    strtab_off = header_size + 2 * ph_size
    dynamic_off = (strtab_off + len(strtab) + 7) & ~7
    vaddr = 0x400000
    dynamic = b"".join(struct.pack("<qQ", 1, offsets[n]) for n in needed)
    dynamic += struct.pack("<qQ", 29, offsets[runpath]) + struct.pack("<qQ", 5, vaddr + strtab_off) + struct.pack("<qQ", 0, 0)
    size = dynamic_off + len(dynamic)
    head = bytearray(b"\x7fELF\x02\x01\x01" + b"\0" * 9)
    head += struct.pack("<HHIQQQIHHHHHH", 2, machine, 1, vaddr, header_size, 0, 0, header_size, ph_size, 2, 64, 0, 0)
    head += struct.pack("<IIQQQQQQ", 1, 5, 0, vaddr, vaddr, size, size, 0x1000)
    head += struct.pack("<IIQQQQQQ", 2, 6, dynamic_off, vaddr + dynamic_off, vaddr + dynamic_off, len(dynamic), len(dynamic), 8)
    data = bytes(head) + strtab
    return data + b"\0" * (dynamic_off - len(data)) + dynamic


def macho(rpaths=(), dylibs=("/usr/lib/libSystem.B.dylib",), cpu=0x0100000C) -> bytes:
    """A thin 64-bit Mach-O executable with LC_RPATH and LC_LOAD_DYLIB commands."""
    def padded(text: str, fixed: int) -> bytes:
        raw = text.encode() + b"\0"
        return raw + b"\0" * ((-(fixed + len(raw))) % 8)
    commands = b""
    for path in rpaths:
        body = padded(path, 12)
        commands += struct.pack("<III", 0x8000001C, 12 + len(body), 12) + body
    for path in dylibs:
        body = padded(path, 24)
        commands += struct.pack("<IIIIII", 0xC, 24 + len(body), 24, 2, 0x10000, 0x10000) + body
    count = len(rpaths) + len(dylibs)
    return b"\xcf\xfa\xed\xfe" + struct.pack("<IIIIIII", cpu, 0, 2, count, len(commands), 0, 0) + commands


class NativeBinaryTest(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = TemporaryDirectory()
        self.root = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def write(self, name: str, data: bytes) -> Path:
        path = self.root / name
        path.write_bytes(data)
        return path

    def test_formats(self) -> None:
        self.assertEqual(nb.binary_format(self.write("a", elf())), "elf")
        self.assertEqual(nb.binary_format(self.write("b", macho())), "macho")
        self.assertEqual(nb.binary_format(self.write("c.exe", minimal_pe([]))), "pe")
        self.assertEqual(nb.binary_format(self.write("d", b"#!/bin/sh\n")), "script")
        self.assertEqual(nb.binary_format(self.write("e.cmd", b"@echo off\r\n")), "script")
        self.assertEqual(nb.binary_format(self.write("f", b"\0" * 64)), "unknown")
        self.assertEqual(nb.binary_architectures(self.write("g", elf(machine=0xB7))), {"arm64"})

    def test_elf_dynamic_section_and_runpath_leaks(self) -> None:
        good = self.write("good", elf(needed=("libpcl_io.so.1.14", "libceres.so.4"), runpath="$ORIGIN/../lib"))
        self.assertEqual(nb.elf_dynamic(good), (["libpcl_io.so.1.14", "libceres.so.4"], ["$ORIGIN/../lib"]))
        self.assertEqual(nb.leaked_paths(good), [])
        bad = self.write("bad", elf(runpath="/opt/build-machine/fast/install/lib:$ORIGIN"))
        self.assertEqual(nb.leaked_paths(bad), ["RUNPATH /opt/build-machine/fast/install/lib"])

    def test_macho_load_commands_and_rpath_leaks(self) -> None:
        good = self.write("good", macho(rpaths=("@loader_path/../lib",),
                                        dylibs=("@loader_path/../lib/libpcl_common.dylib", "/usr/lib/libc++.1.dylib")))
        self.assertEqual(nb.macho_load_paths(good)[1], ["@loader_path/../lib"])
        self.assertEqual(nb.leaked_paths(good), [])
        bad = self.write("bad", macho(rpaths=("/opt/homebrew/Cellar/pcl/1.15/lib",),
                                      dylibs=("/opt/homebrew/opt/libomp/lib/libomp.dylib",)))
        self.assertEqual(nb.leaked_paths(bad), ["LC_RPATH /opt/homebrew/Cellar/pcl/1.15/lib",
                                                "dylib /opt/homebrew/opt/libomp/lib/libomp.dylib"])

    @unittest.skipUnless(sys.platform == "darwin" and Path("/usr/bin/cc").exists(), "needs the macOS toolchain")
    def test_real_macho_rpaths(self) -> None:
        import subprocess
        (self.root / "t.c").write_text("int main(void){return 0;}\n", encoding="utf-8")
        out = self.root / "t"
        built = subprocess.run(["cc", str(self.root / "t.c"), "-o", str(out), "-Wl,-rpath,/tmp/build-machine/lib",
                                "-Wl,-rpath,@loader_path/../lib"], capture_output=True, check=False)
        if built.returncode != 0:
            self.skipTest("cc failed")
        self.assertEqual(nb.macho_load_paths(out)[1], ["/tmp/build-machine/lib", "@loader_path/../lib"])
        self.assertEqual(nb.leaked_paths(out), ["LC_RPATH /tmp/build-machine/lib"])


class FastStageCheckTest(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = TemporaryDirectory()
        self.stage = Path(self._tmp.name) / "linux-x64"
        (self.stage / "bin").mkdir(parents=True)
        (self.stage / "lib").mkdir()

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def stage_tools(self, target: str, data: bytes, suffix: str = "", **manifest) -> None:
        tools = {}
        for name in check_fast_stage.TOOL_NAMES:
            (self.stage / "bin" / f"{name}{suffix}").write_bytes(data)
            tools[name] = {"path": f"bin/{name}{suffix}", "sha256": "x"}
        (self.stage / "fast-native.json").write_text(json.dumps(
            {"target": target, "stub": False, "tools": tools, **manifest}), encoding="utf-8")

    def test_good_stage_passes(self) -> None:
        self.stage_tools("linux-x64", elf())
        (self.stage / "lib" / "libpcl_common.so.1.14").write_bytes(elf(needed=(), runpath="$ORIGIN"))
        self.assertEqual(check_fast_stage.check_stage(self.stage, "linux-x64", require=True), [])

    def test_missing_stub_foreign_and_leaky_stages_fail(self) -> None:
        self.assertEqual(check_fast_stage.check_stage(self.stage, "linux-x64"), [])
        self.assertIn("missing", check_fast_stage.check_stage(self.stage, "linux-x64", require=True)[0])
        self.stage_tools("linux-x64", elf(), stub=True)
        self.assertIn("stubs", check_fast_stage.check_stage(self.stage, "linux-x64")[0])
        self.assertEqual(check_fast_stage.check_stage(self.stage, "linux-x64", allow_stub=True), [])
        self.stage_tools("linux-arm64", elf())
        problems = check_fast_stage.check_stage(self.stage, "linux-x64")
        self.assertIn("staged for linux-arm64", problems[0])
        self.stage_tools("linux-x64", minimal_pe([]))
        self.assertIn("PE (Windows) is not a ELF executable", check_fast_stage.check_stage(self.stage, "linux-x64")[0])
        self.stage_tools("linux-arm64", elf())
        self.assertIn("built for amd64", check_fast_stage.check_stage(self.stage, "linux-arm64")[0])
        self.stage_tools("linux-x64", elf(runpath="/opt/build-machine/work/install/lib"))
        problems = check_fast_stage.check_stage(self.stage, "linux-x64")
        self.assertEqual(len(problems), 3)
        self.assertTrue(all("RUNPATH /opt/build-machine/work" in p for p in problems))

    def test_windows_on_arm_uses_the_x64_stage(self) -> None:
        self.stage_tools("win-x64", minimal_pe([]), suffix=".exe")
        self.assertEqual(check_fast_stage.check_stage(self.stage, "win-arm64", require=True), [])
        self.assertEqual(check_fast_stage.check_stage(self.stage, "win-x64", require=True), [])
        self.assertTrue(check_fast_stage.check_stage(self.stage, "mac-arm64"))


class StagingTest(unittest.TestCase):
    def test_restaging_removes_earlier_tools_libraries_and_manifest(self) -> None:
        with TemporaryDirectory() as tmp:
            stage = Path(tmp) / "stage"
            stage_fast_native.stage_fast_native(stage, source=None, stub=True, revision="", search_dirs=[],
                                                 python=sys.executable)
            (stage / "lib").mkdir()
            (stage / "lib" / "libold.so").write_bytes(b"old")
            (stage / "lib" / "libsdk_bridge.so").write_bytes(b"not FAST's")
            manifest = json.loads((stage / "fast-native.json").read_text(encoding="utf-8"))
            manifest["bundled_libraries"] = ["libold.so"]
            (stage / "fast-native.json").write_text(json.dumps(manifest), encoding="utf-8")
            stage_fast_native.clear_previous(stage, whole=False)
            self.assertFalse((stage / "bin").exists())
            self.assertFalse((stage / "fast-native.json").exists())
            self.assertFalse((stage / "lib" / "libold.so").exists())
            self.assertTrue((stage / "lib" / "libsdk_bridge.so").exists())
            # A re-stage starts from a clean bin/: no stub launcher or fast_stub.py is left behind.
            stage_fast_native.stage_fast_native(stage, source=None, stub=True, revision="", search_dirs=[],
                                                python=sys.executable)
            (stage / "bin" / "leftover").write_bytes(b"x")
            stage_fast_native.clear_previous(stage, whole=False)
            self.assertFalse((stage / "bin").exists())

    def test_target_must_match_the_host_and_manifest_records_it(self) -> None:
        host = stage_fast_native.host_target()
        self.assertIn(host, nb.TARGETS)
        other = next(t for t in nb.TARGETS if not t.startswith(host.split("-")[0]))
        with self.assertRaisesRegex(ValueError, "must be staged on"):
            stage_fast_native.stage_fast_native(stage_fast_native.DEFAULT_STAGE, source=None, stub=True,
                                                revision="", search_dirs=[], target=other)
        with TemporaryDirectory() as tmp:
            stage_fast_native.stage_fast_native(Path(tmp), source=None, stub=True, revision="", search_dirs=[],
                                                python=sys.executable, target=host)
            self.assertEqual(json.loads((Path(tmp) / "fast-native.json").read_text(encoding="utf-8"))["target"], host)

    def test_msvc_runtime_is_bundled_even_though_system32_has_it(self) -> None:
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            bin_dir, deps, redist, system32 = root / "bin", root / "vcpkg", root / "redist", root / "System32"
            for directory in (bin_dir, deps, redist, system32):
                directory.mkdir()
            (bin_dir / "fast_calib.exe").write_bytes(minimal_pe(["pcl_common.dll", "VCRUNTIME140.dll", "MSVCP140.dll"]))
            (deps / "pcl_common.dll").write_bytes(minimal_pe(["VCOMP140.DLL", "KERNEL32.dll"]))
            (redist / "VCRUNTIME140.dll").write_bytes(minimal_pe([]))
            (redist / "MSVCP140.dll").write_bytes(minimal_pe(["VCRUNTIME140.dll"]))
            (system32 / "VCOMP140.DLL").write_bytes(minimal_pe([]))
            with patch.dict(os.environ, {"SystemRoot": str(root)}):
                copied = stage_fast_native.bundle_windows_dlls(bin_dir, [deps], runtime_dirs=[redist, system32])
            self.assertEqual(sorted(copied), ["MSVCP140.dll", "VCOMP140.DLL", "VCRUNTIME140.dll", "pcl_common.dll"])
            (bin_dir / "VCOMP140.DLL").unlink()
            (system32 / "VCOMP140.DLL").unlink()
            for name in ("pcl_common.dll", "VCRUNTIME140.dll", "MSVCP140.dll"):
                (bin_dir / name).unlink()
            with patch.dict(os.environ, {"SystemRoot": str(root)}), self.assertRaisesRegex(RuntimeError, "VCOMP140"):
                stage_fast_native.bundle_windows_dlls(bin_dir, [deps], runtime_dirs=[redist, system32])

    def test_msvc_runtime_dirs_come_from_the_visual_studio_redistributable(self) -> None:
        with TemporaryDirectory() as tmp:
            crt = Path(tmp) / "x64" / "Microsoft.VC143.CRT"
            omp = Path(tmp) / "x64" / "Microsoft.VC143.OpenMP"
            crt.mkdir(parents=True)
            omp.mkdir(parents=True)
            with patch.dict(os.environ, {"VCToolsRedistDir": tmp, "SystemRoot": "C:\\Windows"}):
                dirs = stage_fast_native.msvc_runtime_dirs()
            self.assertEqual(dirs[:2], [crt, omp])
            self.assertEqual(dirs[2].name, "System32")


class StudioServiceSafetyTest(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = TemporaryDirectory()
        self.root = Path(self._tmp.name)
        bundled = patch.object(service_module, "BUNDLED_FAST_BIN_DIR", self.root / "absent")
        bundled.start()
        self.addCleanup(bundled.stop)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def service(self, config: dict | None = None, **kwargs) -> StudioCalibrationService:
        path = self.root / f"config-{uuid.uuid4().hex}.json"
        path.write_text(json.dumps(config or {"tools_file": str(self.empty_tools())}), encoding="utf-8")
        return StudioCalibrationService(self.root / f"data-{uuid.uuid4().hex}", path, auto_worker=False, **kwargs)

    def empty_tools(self) -> Path:
        path = self.root / "empty-tools.json"
        path.write_text("{}", encoding="utf-8")
        return path

    def test_windows_tools_example_uses_the_service_python_and_exe_tools(self) -> None:
        bin_dir = self.root / "stage" / "bin"
        bin_dir.mkdir(parents=True)
        for name in ("fast_calib", "rig_calib", "fast_visualize"):
            (bin_dir / f"{name}.exe").write_bytes(minimal_pe([]))
        example = json.loads((ROOT / "config" / "tools.example.json").read_text(encoding="utf-8"))
        example["tools"]["extract_b"]["command"][3] = str(bin_dir / "fast_calib")
        example["tools"]["extract_b"]["command"][5] = str(bin_dir / "fast_visualize")
        tools = _normalize_tools_config({"tools": example["tools"]}, ROOT, self.root, windows=True)
        command = tools["tools"]["extract_b"]["command"]
        self.assertEqual(command[0], sys.executable)
        self.assertEqual(Path(command[1]), (ROOT / "engine" / "scripts" / "fast_native.py").resolve())
        self.assertEqual(command[3], str(bin_dir / "fast_calib.exe"))
        self.assertEqual(command[5], str(bin_dir / "fast_visualize.exe"))
        # Kalibr keeps its own environment's interpreter.
        self.assertEqual(tools["tools"]["export_vins"]["command"][0], example["tools"]["export_vins"]["command"][0])
        posix = _normalize_tools_config({"tools": example["tools"]}, ROOT, self.root, windows=False)
        self.assertEqual(posix["tools"]["extract_b"]["command"][3], str(bin_dir / "fast_calib"))

    def test_station_a_capture_uses_studio_sampling(self) -> None:
        self.assertEqual(STUDIO_A_SAMPLING, {"sample_rate_hz": 2, "sample_max_groups": 600,
                                             "sample_max_bytes": 1024 * 1024 * 1024})
        svc = self.service()
        captured = {}

        def fake_create_job(store, tools, payload, **kwargs):
            captured.update(payload)
            raise RuntimeError("stop")

        with patch.object(service_module, "create_job", side_effect=fake_create_job), self.assertRaises(RuntimeError):
            svc.start_capture_a({"sn": "SN", "host": "192.0.2.10", "port": 18088, "board_confirmed": True})
        self.assertEqual(captured["kind"], "capture_a")
        for key, value in STUDIO_A_SAMPLING.items():
            self.assertEqual(captured[key], value)

    def test_worker_runs_headless(self) -> None:
        svc = self.service()
        with patch.object(service_module, "worker_locked", return_value=False), \
             patch.object(service_module.subprocess, "Popen") as spawn, patch.dict(os.environ, {}, clear=False):
            os.environ.pop("MPLBACKEND", None)
            os.environ.pop("QT_QPA_PLATFORM", None)
            svc.ensure_worker()
        env = spawn.call_args.kwargs["env"]
        self.assertEqual((env["MPLBACKEND"], env["QT_QPA_PLATFORM"]), ("Agg", "offscreen"))

    def test_stub_results_are_never_installed(self) -> None:
        tools = self.root / "tools.json"
        tools.write_text(json.dumps({"installation": {"helper": sys.executable}}), encoding="utf-8")
        svc = self.service({"tools_file": str(tools)})
        scene, solve = str(uuid.uuid4()), str(uuid.uuid4())
        svc.store.enqueue(scene, {"kind": "extract_b", "sn": "SN", "model": "4VL", "parameters": {}})
        svc.store.enqueue(solve, {"kind": "solve_b", "sn": "SN", "model": "4VL",
                                  "parameters": {"scene_job_ids": [scene]}})
        report = svc.store.directory(scene) / "output" / "cam0" / "run" / "report.json"
        report.parent.mkdir(parents=True)
        report.write_text(json.dumps({"stage": "scene_extraction", "stub": True}), encoding="utf-8")
        request = {"b_job_id": solve, "host": "192.0.2.10", "port": 18088}
        with patch.object(service_module, "prepare_install") as prepare:
            with self.assertRaisesRegex(ValueError, "桩程序"):
                svc.prepare_b_installation(request)
            prepare.assert_not_called()
            report.write_text(json.dumps({"stage": "scene_extraction", "stub": False}), encoding="utf-8")
            prepare.return_value = (self.root / "archive", {"b_job_id": solve})
            self.assertEqual(svc.prepare_b_installation(request)["state"], "prepared")
            prepare.assert_called_once()
        # An archive prepared earlier is re-checked before it is written to the device.
        install = str(uuid.uuid4())
        archive = self.root / "archives" / install
        archive.mkdir(parents=True)
        (archive / "receipt.json").write_text(json.dumps({"b_job_id": solve}), encoding="utf-8")
        report.write_text(json.dumps({"stage": "scene_extraction", "stub": True}), encoding="utf-8")
        with patch.object(service_module, "archive_status", return_value={"state": "prepared"}), \
             patch.object(service_module, "archive_directory", return_value=archive), \
             patch.object(service_module, "launch_install") as launch:
            with self.assertRaisesRegex(ValueError, "桩程序"):
                svc.launch_b_installation(install, {"installation_confirmed": True})
            launch.assert_not_called()


if __name__ == "__main__":
    unittest.main()
