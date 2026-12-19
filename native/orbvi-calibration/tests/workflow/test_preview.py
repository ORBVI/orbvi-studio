import json
import os
import sys

import pytest

from calibration_workflow.adapters import collect
from calibration_workflow.jobs import create_job
from calibration_workflow.preview import ROLES, image_path, snapshot
from calibration_workflow.store import Store, write_json


def capture_job(tmp_path):
    store = Store(tmp_path / "data")
    config = {"sdk": {"library": sys.executable}}
    job = create_job(store, config, {"kind":"capture_a","sn":"原文 / SN","host":"unit.invalid","start_in_preview":True,"columns":11,"rows":8,"square_mm":50})
    store.claim()
    directory = store.directory(job["id"])
    (directory / "preview").mkdir()
    write_json(directory / "capture-progress.json", {"phase":"preview"})
    return store, store.get(job["id"]), directory


def frames(directory, source="live"):
    entries = {}
    for role in ROLES:
        filename = f"1-{role}.jpg"
        (directory / "preview" / filename).write_bytes(b"unit-test-JPEG-placeholder")
        entries[role] = {"file":filename,"camera_id":"3","timestamp_ns":"9999999999999999999","received_unix_ms":10000}
    write_json(directory / "preview/preview.json", {"source":source,"generation":1,"frames":entries})


def test_preview_freshness_stop_and_path_boundary(tmp_path):
    store, job, directory = capture_job(tmp_path)
    assert snapshot(store, job)["frames"] == {}
    frames(directory)
    live = snapshot(store, job, 11000)
    assert all(f["state"] == "live" for f in live["frames"].values())
    assert live["frames"]["front"]["timestamp_ns"] == "9999999999999999999"
    assert all(f["state"] == "stale" for f in snapshot(store, job, 13001)["frames"].values())
    job["status"] = "succeeded"
    assert all(f["state"] == "last_frame" for f in snapshot(store, job, 11000)["frames"].values())
    for filename in ("../../jobs.sqlite3", "preview.json", "1-front.jpg.tmp"):
        with pytest.raises(KeyError):
            image_path(directory, filename)
    (directory / "preview/2-front.jpg").symlink_to(directory / "job-input.json")
    with pytest.raises(KeyError):
        image_path(directory, "2-front.jpg")


def test_preview_only_session_has_no_calibration_input(tmp_path):
    store, job, directory = capture_job(tmp_path)
    (directory / "output").mkdir()
    write_json(directory / "output/capture-report.json", {"recording_started":False,"complete":False,"device_sn":job["sn"]})
    result = collect(job["request"], directory, 0)
    assert result["preview_complete"] and not result["capture_complete"]
    store.finish(job["id"], "succeeded", result)
    with pytest.raises(ValueError, match="保存完整"):
        create_job(store, {"sdk":{"library":sys.executable}}, {"kind":"solve_a","sn":job["sn"],"capture_job_id":job["id"],
            "clock":"realtime","columns":11,"rows":8,"square_mm":50,"max_images":400,"max_skew_ns":0})


def test_stop_request_preserves_actual_postprocessing_phase(tmp_path):
    store, job, directory = capture_job(tmp_path)
    frames(directory)
    (directory / "stop-requested").touch()
    write_json(directory / "capture-progress.json", {"phase": "verifying_recording"})
    state = snapshot(store, job, 11000)
    assert state["phase"] == "verifying_recording"
    assert all(v["state"] == "last_frame" for v in state["frames"].values())


def test_preview_session_is_exclusive_and_recordings_labelled(tmp_path):
    store, job, directory = capture_job(tmp_path)
    with pytest.raises(ValueError, match="已有预览"):
        create_job(store, {"sdk":{"library":sys.executable}}, {"kind":"capture_b","sn":"原文","host":"unit.invalid"})
    frames(directory,"recording")
    with pytest.raises(ValueError, match="来源"):
        snapshot(store, job, 10000)
    job["kind"] = "preview_mcap"
    assert all(f["state"] == "recording_file" for f in snapshot(store, job, 999999)["frames"].values())


@pytest.mark.skipif(not os.getenv("HSCALIB_SDK_BRIDGE") or not os.getenv("HSCALIB_MCAP_FIXTURE"), reason="需真实 SDK bridge 与录包")
def test_real_sdk_extracts_four_jpeg_views(tmp_path):
    from calibration_workflow.native_sdk import SDK
    sdk = SDK(os.environ["HSCALIB_SDK_BRIDGE"])
    sdk.mcap_preview(os.environ["HSCALIB_MCAP_FIXTURE"], tmp_path)
    view = json.loads((tmp_path / "preview.json").read_text(encoding="utf-8"))
    assert view["source"] == "recording" and set(view["frames"]) == set(ROLES)
    assert len({f["camera_id"] for f in view["frames"].values()}) == 4
    for frame in view["frames"].values():
        assert (tmp_path / frame["file"]).read_bytes().startswith(b"\xff\xd8")
        assert int(frame["timestamp_ns"]) > 0


def test_b_lidar_readiness_is_independent_of_camera_images(tmp_path):
    store, job, directory = capture_job(tmp_path)
    job['kind'] = 'capture_b'
    assert snapshot(store, job, 11000)['lidar']['state'] == 'waiting'
    write_json(directory / 'preview/lidar.json', {'enabled': True, 'received_unix_ms': 10000,
        'messages': 12, 'points': 12000, 'last_frame_points': 1000})
    live = snapshot(store, job, 11000)
    assert live['frames'] == {} and live['lidar']['state'] == 'live'
    assert snapshot(store, job, 13001)['lidar']['state'] == 'stale'
    (directory / 'stop-requested').touch()
    assert snapshot(store, job, 11000)['lidar']['state'] == 'last_frame'
