import json
import os
import sys
from pathlib import Path

import pytest

from calibration_workflow.adapters import adapt_a, adapt_b
from calibration_workflow.jobs import create_job
from calibration_workflow.store import Store, parse_json, sha256, write_json
from calibration_workflow.worker import run_job


def config(command):
    return {"sdk": {"library": sys.executable, "revision": "unit-test-placeholder-not-loaded"},
            "tools": {"solve_b": {"command": command, "revision": "unit-test-helper"}}}


def a_data(path):
    return {"kind": "solve_a", "sn": " 原文/中文 #设备? ", "input_path": str(path), "clock": "realtime",
            "columns": 11, "rows": 8, "square_mm": 50, "max_images": 400, "max_skew_ns": 0}


def b_manifest(tmp_path):
    camera = tmp_path / "camera.yaml"
    camera.write_text("camera bytes", encoding="utf-8")
    path = tmp_path / "manifest.json"
    write_json(path, {"camera_config_path": camera.name, "scenes": [{"name": "停位1", "lidar_centers": [], "observations": []}]})
    return path, camera


def test_strict_json_and_opencv_tokens():
    assert parse_json('{"v":1.,"s":"1. 1.e-3"}', True) == {"v": 1., "s": "1. 1.e-3"}
    for value in ('{"x":1,"x":2}', '{"x":NaN}', '{"x":Infinity}', '{"x":1e9999}'):
        with pytest.raises(ValueError):
            parse_json(value, True)


def test_sn_source_snapshots_and_clock(tmp_path):
    source = tmp_path / "capture.mcap"
    source.write_bytes(b"source version 1")
    store = Store(tmp_path / "data")
    request = a_data(source)
    job = create_job(store, config([sys.executable]), request)
    assert job["sn"] == request["sn"]
    assert len(store.directory(job["id"]).name) == 36
    assert job["request"]["inputs"][0]["sha256"] == sha256(source)
    assert job["request"]["inputs"][0]["bytes"] == source.stat().st_size
    source.write_bytes(b"source version 2")
    frozen = store.directory(job["id"]) / "inputs/capture.mcap"
    assert frozen.read_bytes() == b"source version 1"
    request["clock"] = "auto"
    with pytest.raises(ValueError, match="显式"):
        create_job(store, config([sys.executable]), request)
    assert len(store.list()) == 1


def test_missing_tool_does_not_enqueue(tmp_path):
    store = Store(tmp_path / "data")
    with pytest.raises(ValueError, match="未配置"):
        create_job(store, {}, a_data(tmp_path / "capture.mcap"))
    assert store.list() == []


def test_b_freezes_camera_and_images(tmp_path):
    path, camera = b_manifest(tmp_path)
    image = tmp_path / "raw.jpg"
    image.write_bytes(b"original image")
    m = json.loads(path.read_text(encoding="utf-8"))
    m["scenes"][0]["observations"] = [{"camera_index": 0, "image": image.name}]
    write_json(path, m)
    store = Store(tmp_path / "data")
    job = create_job(store, config([sys.executable]), {"kind": "solve_b", "sn": "../原文", "input_path": str(path)})
    frozen = store.directory(job["id"]) / "inputs"
    m = json.loads((frozen / "manifest.json").read_text(encoding="utf-8"))
    camera.write_bytes(b"changed")
    image.write_bytes(b"changed")
    assert Path(m["camera_config_path"]).read_text(encoding="utf-8") == "camera bytes"
    assert Path(m["scenes"][0]["observations"][0]["image"]).read_bytes() == b"original image"


def write_a_report(directory, request, left=.250001):
    out = directory / "output"
    out.mkdir()
    (out / "camera_config.yaml").write_text("same bytes")
    (out / "tscm_physical.yaml").write_text("same bytes")
    write_json(out / "fisheye_result.json", {})
    write_json(out / "mcap_input.json", {"source_sha256": request["inputs"][0]["sha256"], "image_timestamp_domain": "realtime"})
    write_json(out / "tscm_report.json", {"schema_version": "tscm-report-v1", "image_sets": 120,
                                         "target": {"columns": 11, "rows": 8, "square_size_mm": 50},
                                         "detections": {"front": 60, "right": 55, "rear": 58, "left": 61},
                                         "common_observations": {"front-right": 21, "right-rear": 20, "rear-left": 25, "left-front": 22},
                                         "camera_mean_reprojection_error_px": {"front": .1, "right": .1, "rear": .1, "left": left}})


def test_a_checks_each_camera_against_decided_rule(tmp_path):
    source = tmp_path / "test.mcap"
    source.write_bytes(b"unit fixture")
    store = Store(tmp_path / "data")
    job = create_job(store, config([sys.executable]), a_data(source))
    request = job["request"]
    assert request["rules"]["max_camera_error_px"] == .25 and request["rules"]["id"] == "A-RPE"
    assert request["rules"]["version"] == "1"
    directory = store.directory(job["id"])
    write_a_report(directory, request)
    r = adapt_a(request, directory, 0)
    # Exit code 0 and a written YAML do not pass: one camera over 0.25 px fails A.
    assert r["solver_status"] == "succeeded" and r["quality_status"] == "failed"
    assert [m["name"] for m in r["metrics"] if not m["passed"]] == ["left/mean_reprojection_error_px"]
    (directory / "output/mcap_input.json").unlink()
    with pytest.raises(ValueError, match="不完整"):
        adapt_a(request, directory, 0)


def test_a_passes_only_with_matching_board_and_all_gates(tmp_path):
    source = tmp_path / "test.mcap"
    source.write_bytes(b"unit fixture")
    store = Store(tmp_path / "data")
    request = create_job(store, config([sys.executable]), a_data(source))["request"]
    directory = store.directory(request["id"])
    write_a_report(directory, request, left=.25)
    assert adapt_a(request, directory, 0)["quality_status"] == "passed"
    report = json.loads((directory / "output/tscm_report.json").read_text(encoding="utf-8"))
    report["target"]["square_size_mm"] = 49.5
    write_json(directory / "output/tscm_report.json", report)
    with pytest.raises(ValueError, match="棋盘配置"):
        adapt_a(request, directory, 0)


def test_worker_rejects_mutated_snapshot_before_launch(tmp_path):
    source = tmp_path / "test.mcap"
    source.write_bytes(b"v1")
    store = Store(tmp_path / "data")
    job = create_job(store, config([sys.executable]), a_data(source))
    (store.directory(job["id"]) / "inputs/capture.mcap").write_bytes(b"v2")
    run_job(store, store.claim())
    result = store.get(job["id"])
    assert result["status"] == "failed" and "SHA" in result["error"]
    assert not (store.directory(job["id"]) / "execution.json").exists()


def test_worker_timeout_and_persistent_recovery(tmp_path):
    source = tmp_path / "test.mcap"
    source.write_bytes(b"unit fixture")
    helper = tmp_path / "long_task.py"
    helper.write_text("import time;print('started',flush=True);time.sleep(10)")
    store = Store(tmp_path / "data")
    tools = config([sys.executable, str(helper)])
    tools["timeout_seconds"] = .1
    manifest, camera = b_manifest(tmp_path)
    data = {"kind": "solve_b", "sn": "原文", "input_path": str(manifest)}
    job = create_job(store, tools, data)
    run_job(store, store.claim())
    assert store.get(job["id"])["status"] == "interrupted"
    assert "started" in (store.directory(job["id"]) / "solver.log").read_text(encoding="utf-8")
    queued = create_job(store, tools, data)
    store.claim()
    reopened = Store(store.root)
    reopened.recover()
    assert reopened.get(queued["id"])["status"] == "interrupted"
    assert reopened.get(job["id"])["result"]["quality_status"] == "not_evaluated"


@pytest.mark.skipif(not os.getenv("HSCALIB_RIG_CALIB") or not os.getenv("HSCALIB_B_FIXTURE"), reason="需指定真实 B 求解器及 12 场景回归输入")
def test_real_b_quality_failure_is_successful_solve(tmp_path):
    store = Store(tmp_path / "data")
    job = create_job(store, config([os.environ["HSCALIB_RIG_CALIB"]]),
                     {"kind": "solve_b", "sn": " 设备/中文 #? ", "input_path": os.environ["HSCALIB_B_FIXTURE"]})
    run_job(store, store.claim())
    r = store.get(job["id"])
    assert r["status"] == "succeeded", r["error"]
    assert r["sn"] == " 设备/中文 #? "
    result = r["result"]
    assert result["exit_code"] == 6 and result["solver_status"] == "succeeded"
    assert result["quality_status"] == "failed"
    assert len(result["report"]["scenes"]) == 12
    bad = [m for m in result["metrics"] if not m["passed"]]
    assert [m["name"] for m in bad] == ["leave_one_out_rotation_deg"]
    assert bad[0]["value"] == pytest.approx(.101674107895, abs=1e-7)
    assert len(result["geometry"]["scenes"]) == 12
    assert not any(a["path"].endswith("_livo2.yaml") for a in result["artifacts"])
    # Reopening the DB restores the actual report and exact A dependency.
    assert Store(store.root).get(job["id"])["result"] == result


def test_b_report_exit_mismatch_and_partial_outputs_rejected(tmp_path):
    directory = tmp_path
    report_path = directory / "output/run/report.json"
    report_path.parent.mkdir(parents=True)
    identity = [[1,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,0,1]]
    r = {"schema_version": 1, "stage": "joint_calibration", "exit_code": 6, "passed": 0, "quality_gate": "applied",
         "camera_config_path": str(directory / "inputs/camera_config.yaml"), "T_cam0_lidar": identity,
         "metrics": [{"name": "gate", "value": 2., "threshold": 1., "value_valid": 1, "passed": 0}]}
    write_json(report_path, r)
    with pytest.raises(ValueError, match="退出码不一致"):
        adapt_b({}, directory, 0)
    r.update(exit_code=0, passed=1)
    r["metrics"][0].update(value=.1, passed=1)
    write_json(report_path, r)
    with pytest.raises(ValueError, match="缺少 cam0"):
        adapt_b({}, directory, 0)
    # The engine judges only when asked; a B report without Studio's limits is not accepted.
    ungated = {k: v for k, v in r.items() if k != "passed"}
    ungated.update(quality_gate="not_requested", metrics=[{"name": "gate", "value": .1, "value_valid": 1, "gated": 0}])
    write_json(report_path, ungated)
    with pytest.raises(ValueError, match="未按 Studio 门限判定"):
        adapt_b({}, directory, 0)


def test_b_config_passes_every_engine_limit_and_the_lidar_imu_transform():
    import json
    from calibration_workflow import ENGINE_ROOT
    config = json.loads((Path(__file__).resolve().parents[2] / "config/4vl-b-extraction.json").read_text(encoding="utf-8"))
    examples = ENGINE_ROOT / "examples/fast"
    limits = json.loads((examples / "quality-limits.json").read_text(encoding="utf-8"))["thresholds"]
    assert set(config["thresholds"]) == set(limits)
    assert config["thresholds"]["min_scenes"] == 12 and config["thresholds"]["max_center_rms_m"] == .02
    assert config["T_imu_lidar"] == json.loads((examples / "mid360-lidar-imu.json").read_text(encoding="utf-8"))["T_imu_lidar"]


def test_capture_to_a_uses_completed_recording_without_path_entry(tmp_path):
    from calibration_workflow.adapters import collect
    store = Store(tmp_path / "data")
    tools = config([sys.executable])
    capture = create_job(store, tools, {"kind": "capture_a", "sn": "原文 / 设备", "host": "device.example", "duration_sec": 5,
                                        "columns": 11, "rows": 8, "square_mm": 50})
    directory = store.directory(capture["id"])
    out = directory / "output"
    out.mkdir()
    (out / "capture.mcap").write_bytes(b"unit recording fixture")
    write_json(out / "capture-report.json", {"complete": True, "device_sn": capture["sn"], "image_messages": 4})
    write_json(out / "capture-report.json.inspection.json", {"complete": True, "topics": {}})
    result = collect(capture["request"], directory, 0)
    store.finish(capture["id"], "succeeded", result)
    data = a_data(tmp_path / "not-used.mcap")
    data.update(sn=capture["sn"], capture_job_id=capture["id"])
    job = create_job(store, tools, data)
    assert job["request"]["capture_dependency"]["job_id"] == capture["id"]
    original_sha = sha256(out / "capture.mcap")
    assert job["request"]["inputs"][0]["sha256"] == original_sha
    (out / "capture.mcap").write_bytes(b"changed source after snapshot")
    assert (store.directory(job["id"]) / "inputs/capture.mcap").read_bytes() == b"unit recording fixture"
    data["square_mm"] = 49.9
    with pytest.raises(ValueError, match="采集时不一致"):
        create_job(store, tools, data)
    data["square_mm"] = 50
    data["sn"] += " "
    with pytest.raises(ValueError, match="同一 SN"):
        create_job(store, tools, data)


@pytest.mark.parametrize("change_at", ["before_request", "during_snapshot"])
def test_capture_solve_rejects_changed_source_and_cleans_unqueued_job(tmp_path, monkeypatch, change_at):
    import calibration_workflow.jobs as jobs
    store = Store(tmp_path / "data")
    tools = config([sys.executable])
    capture = create_job(store, tools, {"kind": "capture_a", "sn": "原文 / 设备", "host": "device.example",
                                      "columns": 11, "rows": 8, "square_mm": 50})
    source = store.directory(capture["id"]) / "output/capture.mcap"
    source.parent.mkdir()
    source.write_bytes(b"registered recording")
    store.finish(capture["id"], "succeeded", {"capture_complete": True, "artifacts": [
        {"path": "output/capture.mcap", "sha256": sha256(source)}]})
    if change_at == "before_request":
        source.write_bytes(b"changed recording")
    else:
        original_snapshot = jobs.snapshot
        def change_before_copy(path, destination, *args, **kwargs):
            # Reproduce a source change after the old pre-copy SHA check.
            path.write_bytes(b"changed recording")
            return original_snapshot(path, destination, *args, **kwargs)
        monkeypatch.setattr(jobs, "snapshot", change_before_copy)
    data = {**a_data(tmp_path / "unused"), "sn": capture["sn"], "capture_job_id": capture["id"]}
    with pytest.raises(ValueError, match="SHA"):
        create_job(store, tools, data)
    assert [job["id"] for job in store.list()] == [capture["id"]]
    assert sorted(p.name for p in (store.root / "jobs").iterdir()) == [capture["id"]]


def test_supplement_inherits_coverage_and_joint_solve_freezes_all_sources(tmp_path):
    from test_guidance import IDS, record, view
    from calibration_workflow.guidance import snapshot as guidance_snapshot
    store = Store(tmp_path / "data")
    tools = config([sys.executable])
    data = {"kind": "capture_a", "sn": "ORBVI123456789", "host": "unit.invalid", "columns": 11, "rows": 8, "square_mm": 50}
    def finish(job, stamp, x):
        root = store.directory(job["id"])
        (root / "output").mkdir()
        (root / "output/capture.mcap").write_bytes(str(stamp).encode())
        (root / "guidance").mkdir()
        row = record(1, {r: view(r, stamp, cx=x, cy=400, size=280) for r in IDS})
        (root / "guidance/detections.jsonl").write_text(json.dumps(row)+"\n")
        write_json(root / "output/image-index.json", {"complete": True, "roles": {
            r: {"camera_id": ident, "timestamps_ns": [str(stamp)]} for r, ident in IDS.items()}})
        store.finish(job["id"], "succeeded", {"capture_complete": True, "artifacts": [
            {"path": "output/capture.mcap", "sha256": sha256(root / "output/capture.mcap")}]})
    original = create_job(store, tools, data)
    finish(original, 100, 300)
    second = create_job(store, tools, {**data, "supplement_of": original["id"]})
    assert second["request"]["supplement_dependency"]["parents"] == [original["id"]]
    inherited = guidance_snapshot(store, second)
    assert inherited["cameras"]["front"]["confirmed"] == 1
    finish(second, 200, 900)
    solve = create_job(store, tools, {**a_data(tmp_path / "unused"), "sn": data["sn"], "clock": "sensor", "capture_job_id": second["id"]})
    assert len(solve["request"]["capture_dependency"]["sources"]) == 2
    assert solve["request"]["sample_selection"]["groups"] == 2
    selected = json.loads(Path(solve["request"]["sample_selection"]["manifest"]).read_text(encoding="utf-8"))
    assert [g["source_index"] for g in selected["groups"]] == [0, 1]
    with pytest.raises(ValueError, match="棋盘配置"):
        create_job(store, tools, {**data, "supplement_of": original["id"], "square_mm": 49})


@pytest.mark.skipif(not os.getenv("HSCALIB_SDK_BRIDGE") or not os.getenv("HSCALIB_MCAP_FIXTURE"), reason="需真实 SDK bridge 与原生 MCAP")
def test_real_sdk_library_inspection_and_native_errors(tmp_path):
    from calibration_workflow.native_sdk import SDK
    sdk = SDK(os.environ["HSCALIB_SDK_BRIDGE"])
    sdk.inspect(os.environ["HSCALIB_MCAP_FIXTURE"], tmp_path / "inspection.json")
    report = json.loads((tmp_path / "inspection.json").read_text(encoding="utf-8"))
    assert report["complete"] and report["messages"] > 0
    with pytest.raises(RuntimeError, match="explicit common image clock"):
        sdk.solve_a(os.environ["HSCALIB_MCAP_FIXTURE"], tmp_path / "dataset", tmp_path / "output",
                    {"clock":"auto","columns":11,"rows":8,"square_mm":50,"max_images":400,"max_skew_ns":0})
    assert not (tmp_path / "output").exists()
    with pytest.raises(RuntimeError, match="null string argument"):
        sdk.capture(None, 18088, "中文 / 原文 SN", tmp_path / "capture.mcap", tmp_path / "capture.json",
                    0, False, lambda: True, lambda _: None, guidance_directory=tmp_path / "guidance",
                    board={"columns": 11, "rows": 8})


@pytest.mark.skipif(not os.getenv("HSCALIB_SDK_BRIDGE"), reason="需已编译的真实 SDK bridge")
def test_real_sdk_worker_calls_library_and_preserves_error(tmp_path):
    source = tmp_path / "invalid.mcap"
    source.write_bytes(b"invalid MCAP input")
    store = Store(tmp_path / "data")
    tools = config([sys.executable])
    tools["sdk"]["library"] = os.environ["HSCALIB_SDK_BRIDGE"]
    job = create_job(store, tools, a_data(source))
    run_job(store, store.claim())
    done = store.get(job["id"])
    assert done["status"] == "failed" and done["result"]["exit_code"] == 1
    execution = json.loads((store.directory(job["id"]) / "execution.json").read_text(encoding="utf-8"))
    assert execution["command"][1:3] == ["-m", "calibration_workflow.native_task"]
    assert done["request"]["tool"]["backend"] == "sdk_library"
    assert (store.directory(job["id"]) / "solver.log").read_text(encoding="utf-8").strip()
