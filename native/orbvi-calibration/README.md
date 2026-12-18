# ORBVI Studio 4VL Calibration Service

Standalone local calibration backend for ORBVI Studio. The calibration job engine (`hscalib_core`) comes from
the [ORBVI/hscalib-engine](https://github.com/ORBVI/hscalib-engine) git submodule in `engine/`, the same
engine the factory calibration stations run; `studio_calibration/` is Studio's own service layer on top of it
(no PostgreSQL, NAS, or station login).

## Engine submodule

```bash
git submodule update --init native/orbvi-calibration/engine   # or clone with --recurse-submodules
```

- Do not edit files under `engine/`: change ORBVI/hscalib-engine through a pull request, then move the
  submodule pin here (`git -C native/orbvi-calibration/engine checkout <commit>` and commit the `engine` change).
  `tests/test_engine_submodule.py` rejects vendored copies and local edits; CI also checks that the pinned
  commit is on hscalib-engine `main`.
- `import studio_calibration` puts `engine/` on `sys.path` and on `PYTHONPATH` for worker and job subprocesses.
- Studio passes its own capture settings per job (`allow_stream_gaps`, station A 2 Hz / 600 groups / 1 GiB
  sampling); the engine defaults are the factory ones.

## Features

- **Camera Calibration (A)**: 4-camera live preview, TSCM checkerboard corner detection & 8×8 coverage guidance, supplemental capture, TSCM solving, quality gates (≤ 0.25 px mean reprojection error, ≥ 3 detections per camera, ≥ 1 adjacent co-visibility), export, and confirmation/freeze.
- **Camera–LiDAR Position Calibration (B)**: 4 cameras × 3 independent static angles (12 positions), 6-second static capture, FAST-Calib2 feature extraction, joint calibration (ROS-free native FAST tools), SDK package preparation (`validate_master.py` + `orbvi_calibration_master.json`), export (`board-files.zip`), and SDK installation with readback verification (`hscalib_calibration_install`).
- **VINS Calibration**: Independent 4-direction stereo-IMU calibration (`前—右`, `右—后`, `后—左`, `左—前`) reusing the latest confirmed Station A `camera_config.yaml`, rectified stereo preview, ROS1 bag export and Kalibr joint solve on the native Kalibr build, `fisheye_8s-experimental.zip` export, and one-click SSH board directory write. Configure your local SSH agent or private key before writing. To use an existing OpenSSH password helper, set `SSH_ASKPASS` and `SSH_ASKPASS_REQUIRE=force` in the calibration service environment. It stages and verifies all nine files, overwrites them using `sudo -n` without creating backups, then checks SHA256 again on the board.

## Running Manually

```bash
PYTHONPATH=native/orbvi-calibration python3 -m studio_calibration \
  --port 8858 \
  --data ~/.orbvi-studio-calibration \
  --config /path/to/studio-calibration-config.json
```

See `config/tools.example.json` for the native tool configuration template (`sdk.library`, `extract_b`, `solve_b`, `installation`, `vins.library`, `export_vins`, `solve_vins`).

## Native solvers only

Station B (FAST-Calib2) and VINS (Kalibr) run only as native host tools from the engine submodule;
there is no other solver backend. `studio_calibration/solver_runtime.py` checks each configured
command. A solver whose tools are missing, unconfigured or built for another CPU architecture is
reported as not ready (`/api/calibration/runtime/check`, `/api/calibration/status`) with a message
naming what is missing and where to configure it, and its jobs are refused when they are submitted.
Station A (TSCM) is unaffected.

## Native FAST (Station B)

Station B extraction (`extract_b`) and joint solve (`solve_b`) run on the host through
`engine/scripts/fast_native.py`, a standard-library-only adapter. It needs three ROS-free
FAST-Calib2 executables in one directory:

| Tool | Invocation |
| --- | --- |
| `fast_calib` | `fast_calib --params <params.json>`: one camera; JSON keys are the former ROS parameters plus `camera_config_path`, `camera_name`, `image_path`, `output_path`, `serial_number`, `lidar_export_dir` (SDK `hscalib-b-export-v1` dataset) |
| `rig_calib` | `rig_calib --input <manifest> --output <dir> --serial <sn>` |
| `fast_visualize` | `fast_visualize <scene.json> <report.json> <out_dir>` (former `visualize.cpp`) |

On Windows they are `*.exe`. Tools are passed as explicit `--fast-calib` / `--rig-calib` /
`--visualize` paths (preferred: each job's tool snapshot then freezes their SHA-256) or looked up
by name in `--bin-dir`; explicit paths win. Outputs are `cam<N>/<run>/report.json`, `scene.json`,
`extraction-report.json` and `visualization/`.

### Configuration

- When `stage/bin` holds the three tools, the service wires them automatically with explicit paths.
  A `fast_native.py` command in `tools.json` takes precedence (see `config/tools.example.json`); any
  other `extract_b` / `solve_b` command is replaced by the staged tools, or reported as not ready
  when nothing is staged. Relative tool paths and `--bin-dir` resolve against the tools file first,
  then this directory. On Windows use `python` in place of `python3`.
- If a tool is missing, is not executable, or is built for another CPU architecture, station B is
  not ready and the UI shows the reason.
- `stage/fast-native.json` (written by the staging script) supplies the revision shown in the UI
  and marks stub builds, which the UI flags as not a real calibration.

### Staging and packaging

`scripts/stage_fast_native.py` copies the tools into `stage/bin`, bundles their shared libraries
and writes `stage/fast-native.json`. `electron-builder` ships `stage/**` as
`Resources/orbvi-calibration/stage`.

```bash
# macOS: dylibs (PCL / Ceres / OpenCV / Boost / glog …) go to stage/lib and are rewritten to @loader_path, then ad-hoc signed
python3 scripts/stage_fast_native.py --from ~/src/FAST-Calib2/install --revision fast-calib2@<sha> \
  --search-dir /opt/homebrew/lib
```

```bash
# Windows (vcpkg or conda): PE imports are walked recursively and DLLs are copied next to the .exe files
python scripts\stage_fast_native.py --from C:\src\FAST-Calib2\install --revision fast-calib2@<sha> --search-dir C:\vcpkg\installed\x64-windows\bin
```

```bash
# Linux: .deb builds should depend on the distro's libpcl / libopencv / libceres; for a self-contained tar.gz:
python3 scripts/stage_fast_native.py --from /opt/fast --revision fast-calib2@<sha> --bundle-libs
```

On Linux, `--bundle-libs` copies the non-glibc libraries reported by `ldd` into `stage/lib`. If
`patchelf` is installed, it also sets `RPATH=$ORIGIN/../lib`. Either way, `fast_native.py` puts
`stage/lib` on `LD_LIBRARY_PATH` (`PATH` on Windows, `DYLD_FALLBACK_LIBRARY_PATH` on macOS dev builds).
The tools are single-arch. A universal macOS build carries the build host's slice
(`mac.x64ArchFiles` allows this); on Macs that cannot run that slice, station B reports the
architecture mismatch and is not ready.

### Contract stubs

Before real ROS-free binaries exist, `python3 scripts/stage_fast_native.py --stub` stages launchers
for `scripts/fast_stub.py`. They write fixed, schema-valid reports and return the contract's exit
codes, which lets you exercise the UI flow, but their output is not a calibration. Failure injection:
`FAST_STUB_FAIL_CAMERAS=cam1`, `FAST_STUB_SOLVE_EXIT=6`, `FAST_STUB_VISUALIZE_EXIT=1`. Packaging
refuses a stub stage unless `ORBVI_ALLOW_FAST_STUB=1` is set.

Tests: `cd native/orbvi-calibration && python3 -m pytest tests engine/tests` (the native FAST and Kalibr paths are covered in `tests/test_fast_native.py`; `engine/tests` is the shared engine suite).

## Native Kalibr (VINS)

`export_vins` and `solve_vins` run `engine/scripts/kalibr_native.py` with the Python interpreter of
the Kalibr build environment; `--kalibr-prefix` names the `site-packages` directory of the Kalibr
install (see the engine README, "VINS runtime"):

```json
"export_vins": {"command": ["<env>/bin/python", "engine/scripts/kalibr_native.py",
                            "--kalibr-prefix", "<install>/lib/python3.X/site-packages", "--mode", "export"]},
"solve_vins":  {"command": ["<env>/bin/python", "engine/scripts/kalibr_native.py",
                            "--kalibr-prefix", "<install>/lib/python3.X/site-packages", "--mode", "solve"]}
```

The service checks that the interpreter exists and matches the host architecture, that the script
is the engine's own `kalibr_native.py`, that the `--kalibr-prefix` directory exists, that `--mode`
matches the step, and that Kalibr's CLI scripts are present (`engine/algorithms/kalibr/...`, or the
directory named by `KALIBR_SCRIPTS`). Relative `--kalibr-prefix` paths resolve like `--bin-dir`.
The installer does not bundle a Kalibr build yet, so VINS solving reports not ready until one is
configured. The default IMU noise model is `engine/config/vins/icm42688.yaml`.

Verified on macOS arm64 with FAST-Calib2 `rosfree` binaries built against Homebrew PCL 1.15, Ceres
and `opencv@4`. Staging relocated 188 dylibs, and the stage is about 290 MB.

The end-to-end run used synthetic SDK-format exports, not a real device capture. Each of the 3
stops went through `fast_native.py` extract and solve and was accepted by hscalib `collect`.
`T_cam0_lidar` is within 0.16° / 1.0 mm of ground truth. `rig_calib` exits 6 there, because 3 stops
are below the 12-scene gate. Windows and Linux builds of the tools are not yet verified.
