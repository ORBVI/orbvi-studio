# Device interface: what the calibration workflow needs from the device side

The calibration workflow is `calibration_workflow/` (jobs, queue, devices, rules); it runs the
algorithms of the hscalib-engine submodule (`engine/`, `hscalib_core`), which work on files only.

The workflow is offline: its inputs and outputs are files. It does not open devices, link
`liborbvi_sdk` or need the ORBVI Host SDK headers. In ORBVI Studio, the live-view adapter
(`native/orbvi-adapter`) holds the only device connection. This document lists everything the
workflow needs from that side, how each item works today, and where it goes.

## Why only one process connects

- **4V Lite over USB: one owner.** The Vendor Bulk interface is claimed exclusively by one host
  process. The device holds a single host lease. A second process that starts streaming does
  not get an error: the device expires the first owner's lease and stops its sessions, and the
  first owner sees heartbeat failures (HTTP 409). Two processes cannot both stream, and starting
  calibration in a second process silently cuts off the live view.
- **4V / 4VL over Ethernet: several sessions allowed.** The device accepts concurrent sessions,
  up to a configurable limit (64 by default), each with its own data connection. The control
  channel is served one request at a time, so concurrent clients queue rather than fail. Ordered
  delivery shares one budget across clients, and exhausting it rejects the next start.
- **Studio today.** Studio opens calibration only while the adapter is connected to a 4VL, keeps
  the adapter's raw-fisheye subscription during calibration, and starts capture in the
  calibration service with the same host and port. That is two SDK sessions on one device.
  Not yet checked on a device: whether this costs frames or delivery budget, and whether a
  control request stuck behind the other client delays capture start.
- **SDK message "disconnect before starting another session".** This is the SDK client latching
  its own failed stream start: the client object must disconnect before it can start again. It
  does not mean the device refuses a second client. Deterministic refusals such as a session or
  budget limit are latched with the same message.

So device access goes through one owner (the adapter). The workflow receives files, and
receives live data only through the interfaces below.

## Inventory

"Today" names the workflow code path, which runs inside the calibration service and uses
libraries supplied by the consumer's tools configuration (the workflow never builds or links
them). "Owner" is where the work belongs once the adapter takes over.

| # | Function | Today | Owner | Interface to the workflow |
| --- | --- | --- | --- | --- |
| 1 | Station A capture: live preview, board guidance, sampled MCAP | `capture_a` job: `native_task.py` → `native_sdk.SDK.capture` (bridge `hscalib_sdk_capture` / `_samples`) | adapter | [A1](#a1-station-a-capture) |
| 2 | Station A guidance replay from a recording | `replay_a`: `SDK.guidance_replay` | adapter, or workflow once A6 exists | [A2](#a2-recordings-and-derived-files) |
| 3 | Recording preview, image index, CRC inspection | `preview_mcap`, `SDK.image_index` / `inspect` / `inspect_index` | adapter | [A2](#a2-recordings-and-derived-files) |
| 4 | Export of selected image groups to a dataset | `samples.export_groups` → `SDK.export_selected` | adapter | [A3](#a3-station-a-dataset) |
| 5 | Station A solve | `solve_a`: `SDK.solve_dataset` / `solve_a` (SDK fisheye calibration API on TSCM) | workflow | [A3](#a3-station-a-dataset) |
| 6 | Station B capture (static stops with LiDAR) | `capture_b`: `SDK.capture(with_lidar)` | adapter | [B1](#b1-station-b-export) |
| 7 | Station B export (MCAP → export directory) | `station_b.py` → `SDK.export_b` | adapter | [B1](#b1-station-b-export) |
| 8 | Station B extraction and joint solve | `engine/scripts/fast_native.py` (FAST tools) | workflow (done) | `hscalib-b-export-v1` directory |
| 9 | VINS capture and live rectified preview | `capture_vins`: `vins_native.VinsNative` (`hscalib_vins_*`) + `SDK.capture` | adapter | [V1](#v1-vins-capture) |
| 10 | VINS export (MCAP → ROS1 bag) | `export_vins`: `VinsNative.call('export')` | adapter | [V1](#v1-vins-capture) |
| 11 | VINS solve | `scripts/kalibr_job.py` (engine Kalibr) | workflow (done) | ROS1 bag + camera config |
| 12 | Device identity: SN, model, saved / active SN | `device.py` → `native_task --device-control` → `SDK.device_sn` / `device_read`; USB enumeration in `device.py` | adapter | [D1](#d1-device-identity) |
| 13 | Calibration package | `installation.prepare` (package and archive) | workflow | [I1](#i1-installation) |
| 14 | Writing the package to the device, read-back | `installation.py` → helper `hscalib_calibration_install probe / install` | adapter | [I1](#i1-installation) |
| 15 | Camera assets export | `export_a` → `camera_export.py` (files only) | workflow (done) | files |

None of these is removed by this change. Rows 1–7, 9, 10, 12 and 14 keep working wherever the
consumer still supplies the bridge, the VINS library and the install helper, until the adapter
implements them. `calibration_workflow/device_interface.py` states the same contracts in code.

## Contracts

### A1. Station A capture

- **Recording**: one MCAP file written by the SDK recorder in images-and-IMU mode, product 4VL,
  image stream RawFisheye (MJPEG atlas of front/right/rear/left), plus IMU. The image timestamp
  domain (`sensor`, `monotonic` or `realtime`) is the one the device reports. It must be the same
  for the whole file and is recorded in the capture report.
- **Sampled capture** (`storage_mode: calibration_samples`): only frame groups in which guidance
  confirmed a complete board in all four cameras are recorded, at most `max_rate_hz`
  (factory default 5 Hz; Studio passes 2 Hz), within `max_groups` and `max_bytes` (0 = unlimited;
  Studio passes 600 groups / 1 GiB), with the four images within `max_skew_ns` of each other.
  Loss policy `FailOnLoss` (factory) or `BestEffort` (desktop, with `allow_stream_gaps`); the
  recorder must use the policy the job records (`sampling-policy.json`).
- **Capture report** `output/capture-report.json`, written last, keys: `device_sn`,
  `device_model`, `task_sn`, `capture_identity`, `saved_device_sn`, `sn_saved`, `sn_active`,
  `sn_reboot_required`, `image_timestamp_domain`, `recording_started`, `complete`,
  `capture_integrity`, `preview_dropped`, `recording_source_restarts`, `storage_mode`,
  `sampled_groups`, `sampling_policy` (`complete_board_rate_v1` or `full_recording`),
  `sample_rate_hz`, `stop_reason` (`duration`, `sampling_quota`, operator stop),
  `sample_group_limit`, `sample_byte_limit`, `sampling_limit_reached`, `guidance_analyzed`,
  `guidance_skipped`, `received_frames`, `image_messages`, `imu_messages`, `dropped_frames`,
  `invalid_frames`, `sdk_receive_drops`, `reconnects`, `quality_events`, `bytes_written`,
  `last_error`.
- **Progress** `capture-progress.json` (`calibration_workflow.progress`): `frames`, `images`, `imu`,
  `bytes`, `ready`, `phase` ∈ preview, recording, draining, closing_detection,
  stopping_source, verifying_recording.
- **Live preview** (directory `preview/`): `preview.json` replaced atomically, with
  `generation`, `error` and `frames.{front,right,rear,left}` = {`file`, `camera_id`,
  `timestamp_ns`, `clock`, `ordinal`, `received_unix_ms`}. JPEG files are in the same directory.
  The calibration UI and the VINS preview read this.
- **Live guidance** (directory `guidance/`): `latest.json` and an append-only `detections.jsonl`,
  one record per analysed frame group: `seq`, `ordinal`, `recording`, `clock`,
  `analyzed_unix_ms`, `detect_ms`, and `views.{role}` = {`camera_id`, `timestamp_ns`, `width`,
  `height`, `status` (detected, no_board, wrong_size, decode_failed), `found`, `corners`
  (row-major, TSCM corner order), `file`}. Plus `status.json`.
  `calibration_workflow.guidance` / `samples` select image groups from these records. **Detection must
  use the engine's detector** (`tscm::DetectCheckerboard` in `algorithms/tscm`, the same one the
  solve uses), so that a group accepted live is accepted by the solve. The adapter can link that
  library (MPL-2.0, no SDK dependency).
- **Operator controls**: stop (job cancelled), "start recording" from preview
  (`start-recording` marker file), duration limit.

### A2. Recordings and derived files

The workflow cannot read ORBVI MCAP recordings on its own: decoding the RawFisheye atlas and
the recorder's payload layout is SDK functionality. Whoever records therefore also delivers the
derived files the workflow reads:

- `output/image-index.json`: per recorded image group, its ordinal, timestamps per camera and
  clock (used to confirm live candidates against the saved file);
- preview frames for a finished recording (`preview_mcap`), and guidance replay records in the
  A1 format (`replay_a`);
- on a recording read error, a CRC diagnosis (`scripts/inspect_mcap_crc.py` reads the MCAP
  container only and stays in the workflow).

### A3. Station A dataset

- **From the adapter**: the selected groups as an image dataset:
  `dataset/frames/{front,right,rear,left}/<n>.jpg` (the same `<n>` = one group across the four
  cameras), `dataset/selection.json` (groups with ordinal and per-camera timestamps), and the
  source MCAP SHA-256 and timestamp domain for `output/mcap_input.json`.
- **In the workflow**: the solve runs TSCM on that directory. Today the solve goes through the
  SDK's fisheye calibration API, which writes `camera_config.yaml`, `tscm_physical.yaml`,
  `tscm_report.json` and `fisheye_result.json` (camera bindings, camera IDs, platform,
  file SHA-256). Doing it without the SDK needs that result format in the workflow. The format
  depends on the SDK camera contract (camera IDs per product, stereo contract version), which
  is defined in SDK headers. Open point, see [Open points](#open-points).

### B1. Station B export

- 12 static stops (4 cameras × 3 angles, 6 s each), each delivered as an `hscalib-b-export-v1`
  directory: `export.json` (`schema_version`, per-camera images with `camera_index`, `path`,
  `timestamp_ns`, and LiDAR clouds with `path`, `timestamp_ns`, `point_count`; integers as
  strings or numbers), `.livox` point clouds (Mid-360 custom layout) and JPEG images. Field
  limits: `max_skew_ns` between image and cloud, `max_points`.
- The workflow runs `engine/scripts/fast_native.py` on each directory and the joint solve on all of them.
  Nothing else changes.

### V1. VINS capture

- Capture: per camera pair, continuous images and IMU (IMU at the device rate, 200 Hz for the
  ICM-42688 on 4VL), recorded by the SDK recorder.
- Export for the solve: one bag file per pair, with image records on `/stereo/left` and
  `/stereo/right`, IMU records on `/timesync/imu/data`, and timestamps on the device clock,
  plus the camera config. `calibration_workflow/vins_export.py` defines the layout and `hscalib_core.vins_bag` (engine) writes and reads it
  with the pure-Python `rosbags` package. The adapter may instead deliver timed image and IMU
  files (`timed-images.jsonl`, `imu.jsonl`; see `kalibr_common/DatasetSource.py`).
- Live rectified preview: today `hscalib_vins_rectify` on the A1 preview frames. The
  rectification itself needs only the camera config, so it can become a workflow-side step (no device needed).

### D1. Device identity

- `device_sn`, `active_device_sn`, `saved_device_sn`, `device_model` (4VL, 4V Lite), firmware and
  calibration hash, as reported by the device. Network: host and control port. USB: serial
  number of the enumerated device.
- Writing a new SN (factory only) is a device operation with reboot (`sn_reboot_required`).

### I1. Installation

- The workflow builds the package (`installation.prepare`): manifest with `device_sn`,
  `package_kind` (`full_4vl`), files including `MID360s_Calibration/lidar_imu.json`, and the
  receipt with the device's calibration hash at preparation time.
- The device side runs the steps of today's helper, keeping its file contract:
  - `probe HOST PORT DIR`: new directory with `identity.json` (`device_sn`, `active_device_sn`),
    `device-info.json`, `calibration-before.json`, `installed-before.json` (or
    `installed-before-error.txt`);
  - `install HOST PORT PACKAGE DIR EXPECTED_SN EXPECTED_CAMERA_HASH EXPECTED_ACTIVE_SN`: refuses
    to upload when the SN, the active identity or the device calibration changed since
    preparation, or when the manufacturer LiDAR–IMU parameters in the package differ from the
    device's. It then uploads and waits (`progress.jsonl`), and writes `installed-after.json`,
    `calibration-after.json` and finally `verified.json` (`readback_verified`,
    `manufacturer_parameters_unchanged`, `operation_id`, `effective_bundle_hash`).
  - An install whose outcome is unknown must be queried, never uploaded again automatically.
- The workflow checks `verified.json` and the receipt (`installation.install`, `archive_status`).

## Open points

1. **Station A solve without the SDK (A3).** The workflow needs the `fisheye_result.json` /
   camera-binding format and the per-product camera IDs that the SDK camera contract defines.
   Options: (a) publish that contract (a few constants and the binding format) as a documented
   file format and implement it in the workflow; (b) the adapter keeps calling the SDK's
   fisheye calibration API, with the engine supplying only TSCM. Recommendation: (a). It keeps the
   solve, and its gates, in the workflow.
2. **MCAP decoding (A2).** Only the SDK reads the recordings. Either the adapter delivers the
   derived files above (recommended), or the recording format is documented well enough for
   an SDK-free reader.
3. **Live guidance (A1)** cannot be done from files after the fact, because sampled capture
   decides what to record from the detections. It stays at capture time, in the adapter, using
   the engine's detector library. Replay (A2) remains available for recordings.
4. **VINS library.** The `hscalib_vins_*` library is not part of this repository. Its export
   and rectification move to the adapter (export) and to the workflow (rectification), per V1.

## Adapter work list

1. Station A capture with preview, guidance (engine detector), sampling and capture report (A1).
2. Derived files for recordings: image index, preview, guidance replay (A2).
3. Selected-group dataset export (A3).
4. Station B static-stop capture and `hscalib-b-export-v1` export (B1).
5. VINS capture and bag (or timed-file) export (V1).
6. Device identity (D1).
7. Installation with the probe / install contract and read-back (I1).
8. While calibration runs, the adapter is the only device client. With 4V Lite USB, a second
   client would take over the device.
