# ORBVI Studio 4VL Calibration Service

Standalone local calibration backend for ORBVI Studio (no PostgreSQL, NAS, or station login):

- `calibration_workflow/`: the calibration workflow: jobs with frozen inputs, queue and worker, device
  steps through the SDK bridge, sample selection and guidance, quality rules, VINS job steps and result
  conversion, device packages and product profiles. [docs/device-interface.md](docs/device-interface.md)
  describes what it needs from the device side (the live-view adapter).
- `studio_calibration/`: the local HTTP service and solver readiness checks on top of it.
- `engine/`: the calibration algorithms (TSCM, FAST-Calib2, Kalibr) and their interfaces
  (`hscalib_core`), from the [ORBVI/hscalib-engine](https://github.com/ORBVI/hscalib-engine) git
  submodule. The engine has no products, stations or pass/fail rules; Studio decides those.

## Engine submodule

```bash
git submodule update --init native/orbvi-calibration/engine   # or clone with --recurse-submodules
```

- Do not edit files under `engine/`: change ORBVI/hscalib-engine through a pull request, then move the
  submodule pin here (`git -C native/orbvi-calibration/engine checkout <commit>` and commit the `engine` change).
  `tests/test_engine_submodule.py` rejects vendored copies and local edits; CI also checks that the pinned
  commit is published on hscalib-engine (on `main` for pushes to `develop` and `main`).
- `import calibration_workflow` (and so `import studio_calibration`) puts this directory and `engine/` on
  `sys.path` and on `PYTHONPATH` for worker and job subprocesses.
- Studio passes its own capture settings per job (`allow_stream_gaps`, station A 2 Hz / 600 groups / 1 GiB
  sampling); the workflow's defaults are the stricter factory ones.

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
command: the tools exist, are executables of the host's format (Mach-O / ELF / PE) and CPU, and
start once (`--help` for FAST, importing Kalibr for VINS) so a missing shared library or DLL shows up
before a job runs. Probe results are cached per file size and modification time. A solver that fails
any check is reported as not ready (`/api/calibration/runtime/check`, `/api/calibration/status`)
with a message naming what is missing and where to configure it, and its jobs are refused when they
are submitted. Station A (TSCM) is unaffected. Native tools and the worker run with
`MPLBACKEND=Agg` and `QT_QPA_PLATFORM=offscreen`.

| Platform | Station B (FAST) | VINS (Kalibr) |
| --- | --- | --- |
| macOS arm64 / x64 | bundled (per-architecture installers) | configure a native Kalibr build |
| Linux x64 / arm64 | bundled, needs glibc 2.39+ (Ubuntu 24.04 or newer) | configure a native Kalibr build |
| Windows x64 / arm64 | bundled (x64 build; Arm runs it emulated) | not supported yet |

On platforms without a native build the solver is reported with `"supported": false` and the UI
says the step is not available on this platform. The Windows service cannot start yet: the workflow's
job worker uses `fcntl` and process groups (`os.killpg`), which Windows lacks.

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

The engine has no product settings: Studio passes them in `config/4vl-b-extraction.json`, which
`extract_b` copies into every stop's `scene.json` and `solve_b` into the joint manifest. Its
`thresholds` lists every joint-solve limit (engine defaults, except at least 12 stops), so
rig_calib judges the solve (`quality_gate: applied`, exit 6 when a limit fails); a B report
without that verdict is rejected. `T_imu_lidar` is the Livox MID-360 nominal LiDAR-to-IMU
transform, so the report also carries `T_cam0_imu`. All stops of one solve must have the same
board, solver settings, limits and `T_imu_lidar`. Station A is solved by the SDK, not by the
engine's TSCM, so Studio passes no TSCM camera layout.

### Configuration

- When `stage/bin` holds the three tools, the service wires them automatically with explicit paths.
  A `fast_native.py` command in `tools.json` takes precedence (see `config/tools.example.json`); any
  other `extract_b` / `solve_b` command is replaced by the staged tools, or reported as not ready
  when nothing is staged. Relative tool paths and `--bin-dir` resolve against the tools file first,
  then this directory. A generic interpreter name (`python3`, `python`) in a `fast_native.py`
  command runs as the service's own Python, so `config/tools.example.json` works unchanged on
  Windows; there, tool paths without a suffix also match `.exe` / `.cmd` / `.bat`.
- If a tool is missing, is not an executable of this host's format and CPU, or cannot start, station
  B is not ready and the UI shows the reason.
- `stage/fast-native.json` (written by the staging script) supplies the revision shown in the UI
  and marks stub builds, which the UI flags as not a real calibration.

### Staging and packaging

`scripts/stage_fast_native.py` copies the tools into `stage/bin`, bundles their shared libraries
and writes `stage/fast-native.json`. Each run first removes what the previous run staged (`stage/bin`,
the libraries listed in the old manifest, the manifest), so no stub or stale binary survives. Real
binaries are then verified by `scripts/check_fast_stage.py` (format, CPU, no build-machine paths in
`LC_RPATH` / `RUNPATH` / library references) and started once with `--help`.

Release installers are built per platform and CPU. `.github/workflows/fast-native.yml` builds FAST
from the engine submodule on a runner of each target (mac-arm64, mac-x64, linux-x64, linux-arm64,
win-x64) and stages it with `--target <target>` into `stage-dist/<target>`; the release, prerelease
and pre-build workflows unpack all of them, and `electron-builder` ships `stage-dist/${os}-${arch}`
as `Resources/orbvi-calibration/stage` (win-arm64 reuses win-x64). Without `stage-dist`, a local
build ships `stage/`. `afterPack` runs `check_fast_stage.py` on the packed stage of every target;
`ORBVI_REQUIRE_FAST_STAGE=1` (set by the release workflows) also fails when a target has none.
Packaging fails when the engine submodule is not initialised.

```bash
# macOS: dylibs (PCL / Ceres / OpenCV / Boost / glog …) go to stage/lib and are rewritten to @loader_path,
# absolute LC_RPATH entries are deleted, then everything is ad-hoc signed
python3 scripts/stage_fast_native.py --from ~/src/FAST-Calib2/install --revision fast-calib2@<sha> \
  --search-dir /opt/homebrew/lib
```

```bash
# Windows (vcpkg or conda): PE imports are walked recursively and DLLs are copied next to the .exe files,
# searching <from>, <from>\bin and --search-dir; the MSVC runtime (vcruntime / msvcp / vcomp / concrt)
# is always bundled, from --search-dir, %VCToolsRedistDir% or System32
python scripts\stage_fast_native.py --from C:\src\FAST-Calib2\install --revision fast-calib2@<sha> --search-dir C:\vcpkg\installed\x64-windows\bin
```

```bash
# Linux (needs patchelf): release builds bundle the libraries; without --bundle-libs RUNPATH is removed
# and the distro must provide libpcl / libopencv / libceres
python3 scripts/stage_fast_native.py --from /opt/fast --revision fast-calib2@<sha> --bundle-libs
```

On Linux, `--bundle-libs` copies the non-glibc libraries reported by `ldd` into `stage/lib`, sets
`RUNPATH=$ORIGIN/../lib` (`$ORIGIN` for the libraries) and checks with `ldd` that every non-system
library now resolves inside `stage/lib`. glibc itself is not bundled, so tools built on Ubuntu 24.04
need glibc 2.39 or newer on the target. `fast_native.py` also puts `stage/lib` on `LD_LIBRARY_PATH`
(`PATH` on Windows, `DYLD_FALLBACK_LIBRARY_PATH` on macOS dev builds). The tools are single-arch,
which is why macOS ships one installer per CPU instead of a universal app.

### Contract stubs

Before real ROS-free binaries exist, `python3 scripts/stage_fast_native.py --stub` stages launchers
for `scripts/fast_stub.py`. They write fixed, schema-valid reports and return the contract's exit
codes, which lets you exercise the UI flow, but their output is not a calibration. Failure injection:
`FAST_STUB_FAIL_CAMERAS=cam1`, `FAST_STUB_SOLVE_EXIT=6`, `FAST_STUB_VISUALIZE_EXIT=1`. Packaging
refuses a stub stage unless `ORBVI_ALLOW_FAST_STUB=1` is set. Station B results produced by stubs
(their reports carry `"stub": true`) are never written to a device: preparing or launching the SDK
installation refuses them.

Tests: `cd native/orbvi-calibration && python3 -m pytest tests engine/tests` (native FAST and Kalibr
readiness are in `tests/test_fast_native.py`, packaging and service safety in
`tests/test_native_packaging.py`, the workflow in `tests/workflow/`; `engine/tests` is the engine's
own suite).

## Native Kalibr (VINS)

`export_vins` and `solve_vins` run Studio's job runner `scripts/kalibr_job.py` with the Python
interpreter of the Kalibr build environment; `--kalibr-prefix` names the `site-packages` directory of
the Kalibr install (see the engine README, "Kalibr solve"). The runner writes the bag with the
engine's `hscalib_core.vins_bag` and solves each bag with `hscalib_core.vins_solve`, running Kalibr
through `engine/scripts/kalibr_native.py --run`:

```json
"export_vins": {"command": ["<env>/bin/python", "scripts/kalibr_job.py",
                            "--kalibr-prefix", "<install>/lib/python3.X/site-packages", "--mode", "export"]},
"solve_vins":  {"command": ["<env>/bin/python", "scripts/kalibr_job.py",
                            "--kalibr-prefix", "<install>/lib/python3.X/site-packages", "--mode", "solve"]}
```

The service checks that the interpreter exists and matches the host architecture, that the script
is Studio's own `scripts/kalibr_job.py`, that the `--kalibr-prefix` directory exists, that `--mode`
matches the step, that Kalibr's CLI scripts are present (`engine/algorithms/kalibr/...`, or the
directory named by `KALIBR_SCRIPTS`), and that the interpreter can import Kalibr from the prefix.
Relative `--kalibr-prefix` paths resolve like `--bin-dir`. VINS is not supported on Windows.
The installer does not bundle a Kalibr build yet, so VINS solving reports not ready until one is
configured. The Kalibr parameters of each 4VL direction (camera topics and models, board, ICM-42688 IMU
noise at 200 Hz, whole bag, camera views in bag order so a rerun gives the same result,
time-offset padding 0.08 s, 30 iterations) are `config/vins-solve-4vl.json`
(`tools.vins.solve_parameters` overrides the file; a `solve_vins` request may pass `solve_parameters`).
Every solve records the set it used in `kalibr-results.json` and `vins-report.json`.

Verified on macOS arm64 with FAST-Calib2 `rosfree` binaries built against Homebrew PCL 1.15, Ceres
and `opencv@4`. Staging relocated 188 dylibs, and the stage is about 290 MB.

The end-to-end run used synthetic SDK-format exports, not a real device capture. Each of the 3
stops went through `fast_native.py` extract and solve and was accepted by the workflow's `collect`.
`T_cam0_lidar` is within 0.16° / 1.0 mm of ground truth. `rig_calib` exits 6 there, because 3 stops
are below the 12-scene gate. The Windows, Linux and Intel macOS builds in `fast-native.yml` have not
been run yet.
