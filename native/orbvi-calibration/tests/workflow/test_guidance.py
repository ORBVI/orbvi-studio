import json
import os
import sys

import pytest

from calibration_workflow.adapters import collect
from calibration_workflow.guidance import evaluate, load, live_snapshot
from calibration_workflow.jobs import create_job, freeze_a
from calibration_workflow.store import Store, sha256, write_json

BOARD = {"columns": 11, "rows": 8}
IDS = {"front": "3", "right": "2", "rear": "4", "left": "5"}


def corners(cx, cy, size, squeeze=1.0):
    # Image-space grid; squeeze < 1 narrows the bottom edge (perspective-like proxy).
    points = []
    for u in range(8):
        width = size * (1 - (1 - squeeze) * u / 7)
        for v in range(11):
            points.append([cx + (v - 5) * width / 10, cy + (u - 3.5) * size * .7 / 7])
    return points


def view(role, t, status="detected", **board):
    item = {"camera_id": IDS[role], "timestamp_ns": str(t), "width": 1280, "height": 1080, "status": status,
            "file": f"1-{role}.jpg", "detect_ms": 300.0}
    if status == "detected":
        item["corners"] = corners(**board)
    if status == "wrong_size":
        item["found"] = [8, 5]
    return item


def record(seq, views, recording=True):
    return {"seq": seq, "ordinal": str(seq), "recording": recording, "clock": "sensor", "analyzed_unix_ms": 0,
            "detect_ms": 500.0, "views": views}


def test_preview_detections_never_accumulate():
    records = [record(1, {"front": view("front", 10, cx=640, cy=540, size=300)}, recording=False)]
    state = evaluate(records, BOARD, 0)
    assert state["cameras"]["front"]["adopted"] == 0
    assert state["latest"]["front"]["status"] == "detected" and "decision" not in state["latest"]["front"]
    assert any(h["kind"] == "camera" and h["target"] == "front" for h in state["hints"])
    assert state["collection_status"] == "not_evaluated"


def test_duplicates_rejected_and_zones_reported():
    same = [record(i, {"left": view("left", 100 + i, cx=640, cy=540, size=300)}) for i in range(1, 6)]
    state = evaluate(same, BOARD, 0)
    left = state["cameras"]["left"]
    assert left["adopted"] == 1 and left["rejected"] == {"duplicate": 4}
    assert left["zones"][4] == 1 and left["zones"][0] == 0
    texts = [h["text"] for h in state["hints"] if h["target"] == "left"]
    assert any("左上" in t and "区域还没有样本" in t for t in texts)
    assert any("上下倾斜" in t for t in texts)
    moved = same + [record(9, {"left": view("left", 900, cx=250, cy=250, size=300, squeeze=.6)})]
    left = evaluate(moved, BOARD, 0)["cameras"]["left"]
    assert left["adopted"] == 2 and left["zones"][0] == 1 and left["tilt"]["vertical"] == 1


def test_covisibility_needs_both_views_and_time_rule():
    def pair_record(seq, t_front, t_right, x):
        return record(seq, {"front": view("front", t_front, cx=x, cy=500, size=250),
                            "right": view("right", t_right, cx=x, cy=500, size=250)})
    records = [pair_record(1, 1000, 1000, 1100), pair_record(2, 2000, 2003, 900),
               record(3, {"front": view("front", 3000, cx=200, cy=200, size=250), "right": view("right", 3000, "no_board")})]
    strict = evaluate(records, BOARD, 0)["pairs"]["front-right"]
    assert strict["count"] == 1 and strict["both_detected"] == 1
    assert evaluate(records, BOARD, 5)["pairs"]["front-right"]["count"] == 2


def test_archive_check_excludes_frames_missing_from_recording():
    records = [record(1, {"rear": view("rear", 10, cx=640, cy=540, size=300)}),
               record(2, {"rear": view("rear", 20, cx=300, cy=300, size=200)})]
    index = {"roles": {role: {"camera_id": IDS[role], "timestamps_ns": ["10"] if role == "rear" else []} for role in IDS}}
    rear = evaluate(records, BOARD, 0, index=index)["cameras"]["rear"]
    assert rear["adopted"] == 1 and rear["confirmed"] == 1 and rear["rejected"] == {"not_archived": 1}
    pending = evaluate(records, BOARD, 0)["cameras"]["rear"]
    assert pending["adopted"] == 2 and pending["unconfirmed"] == 2


def test_partial_board_hint_and_partial_jsonl_line(tmp_path):
    records = [record(i, {"right": view("right", i, "wrong_size")}) for i in range(1, 4)]
    hints = evaluate(records, BOARD, 0)["hints"]
    assert any("8×5" in h["text"] and h["target"] == "right" for h in hints)
    path = tmp_path / "detections.jsonl"
    path.write_text(json.dumps(records[0]) + "\n" + json.dumps(records[1])[:40], encoding="utf-8")
    assert len(load(tmp_path)) == 1
    with pytest.raises(ValueError):
        evaluate([record(1, {"front": {**view("front", 1, cx=640, cy=540, size=300), "corners": [[1, 1]]}})], BOARD, 0)


def test_live_frame_endpoint_reads_tail_without_evaluating_history(tmp_path, monkeypatch):
    from types import SimpleNamespace
    folder = tmp_path / "guidance"
    folder.mkdir()
    good = record(2, {"front": view("front", 20, cx=600, cy=400, size=300)})
    good["views"]["front"]["file"] = "2-front.jpg"
    (folder / "2-front.jpg").write_bytes(b"original-jpeg")
    # Older history need not be parsed for a frame/overlay update.
    (folder / "detections.jsonl").write_bytes(b"x"*600000+b"\n"+json.dumps(good).encode()+b"\n{\"partial\":")
    monkeypatch.setattr("calibration_workflow.guidance.evaluate", lambda *a, **k: pytest.fail("must not evaluate coverage"))
    result = live_snapshot(SimpleNamespace(directory=lambda ident: tmp_path), {"id": "test"})
    assert result["latest"]["front"]["seq"] == 2
    assert result["latest"]["front"]["url"].endswith("/guidance/2-front.jpg")


def test_seeded_archived_observations_stay_confirmed_during_supplement_preview():
    seed = record(1, {"front": view("front", 10, cx=300, cy=300, size=300)})
    seed["archived_roles"] = ["front"]
    current = record(1, {"front": view("front", 20, cx=900, cy=500, size=300)}, recording=False)
    state = evaluate([seed, current], BOARD, 0)
    assert state["cameras"]["front"]["confirmed"] == 1
    assert state["cameras"]["front"]["unconfirmed"] == 0


def sdk_config():
    return {"sdk": {"library": sys.executable, "revision": "unit-test-placeholder-not-loaded"}}


def test_capture_guidance_snapshot_is_archived_with_attempt(tmp_path):
    store = Store(tmp_path / "data")
    job = create_job(store, sdk_config(), {"kind": "capture_a", "sn": "原文 SN", "host": "unit.invalid",
                                           "columns": 11, "rows": 8, "square_mm": 49.8, "max_skew_ns": 0})
    assert job["request"]["parameters"]["board"] == {"columns": 11, "rows": 8, "square_mm": 49.8}
    assert job["request"]["guidance_rules"]["id"] == "A-GUIDE"
    directory = store.directory(job["id"])
    (directory / "guidance").mkdir()
    lines = [record(1, {"front": view("front", 10, cx=640, cy=540, size=300)}, recording=False),
             record(2, {"front": view("front", 20, cx=640, cy=540, size=300)})]
    (directory / "guidance/detections.jsonl").write_text("".join(json.dumps(r) + "\n" for r in lines), encoding="utf-8")
    out = directory / "output"
    out.mkdir()
    (out / "capture.mcap").write_bytes(b"unit recording")
    write_json(out / "capture-report.json", {"complete": True, "device_sn": "原文 SN", "image_messages": 4})
    write_json(out / "capture-report.json.inspection.json", {"complete": True, "topics": {}})
    write_json(out / "image-index.json", {"complete": True, "roles": {r: {"camera_id": IDS[r], "timestamps_ns": ["20"]} for r in IDS}})
    result = collect(job["request"], directory, 0)
    front = result["guidance"]["cameras"]["front"]
    assert front["adopted"] == 1 and front["confirmed"] == 1
    assert any(a["path"] == "output/guidance-summary.json" for a in result["artifacts"])
    saved = json.loads((out / "guidance-summary.json").read_text(encoding="utf-8"))
    assert saved["archive_checked"] and "latest" not in saved


def test_capture_requires_board_and_replay_is_recording_source(tmp_path):
    store = Store(tmp_path / "data")
    with pytest.raises(ValueError, match="columns"):
        create_job(store, sdk_config(), {"kind": "capture_a", "sn": "x", "host": "unit.invalid"})
    source = tmp_path / "old.mcap"
    source.write_bytes(b"recording")
    job = create_job(store, sdk_config(), {"kind": "replay_a", "sn": "", "input_path": str(source),
                                           "columns": 11, "rows": 8, "square_mm": 50})
    assert job["request"]["parameters"]["interval_ms"] == 500
    directory = store.directory(job["id"])
    (directory / "guidance").mkdir()
    (directory / "guidance/detections.jsonl").write_text(json.dumps(record(1, {"left": view("left", 5, cx=640, cy=540, size=300)})) + "\n")
    result = collect(job["request"], directory, 0)
    assert result["guidance_complete"] and result["guidance"]["cameras"]["left"]["confirmed"] == 1


def test_only_passed_a_is_frozen_and_b_uses_frozen(tmp_path):
    store = Store(tmp_path / "data")
    source = tmp_path / "a.mcap"
    source.write_bytes(b"a")
    data = {"kind": "solve_a", "sn": "原文", "input_path": str(source), "clock": "sensor", "columns": 11, "rows": 8,
            "square_mm": 50, "max_images": 400, "max_skew_ns": 0}
    jobs = [create_job(store, sdk_config(), data) for _ in range(2)]
    for job, quality in zip(jobs, ("failed", "passed")):
        camera = store.directory(job["id"]) / "output/camera_config.yaml"
        camera.parent.mkdir()
        camera.write_text(f"camera {quality}")
        store.claim()
        store.finish(job["id"], "succeeded", {"solver_status": "succeeded", "quality_status": quality,
                                             "artifacts": [{"path": "output/camera_config.yaml", "sha256": sha256(camera)}]})
    with pytest.raises(ValueError, match="质量未通过"):
        freeze_a(store, jobs[0]["id"])
    frozen = freeze_a(store, jobs[1]["id"])
    assert frozen["job_id"] == jobs[1]["id"] and store.frozen_jobs() == {jobs[1]["id"]}
    manifest = tmp_path / "scenes.json"
    write_json(manifest, {"scenes": [{"name": "P01", "lidar_centers": [], "observations": []}]})
    b = {"kind": "solve_b", "sn": "原文", "input_path": str(manifest)}
    tools = {**sdk_config(), "tools": {"solve_b": {"command": [sys.executable]}}}
    with pytest.raises(ValueError, match="冻结"):
        create_job(store, tools, {**b, "a_job_id": jobs[0]["id"]})
    assert create_job(store, tools, {**b, "a_job_id": jobs[1]["id"]})["request"]["a_dependency"]["job_id"] == jobs[1]["id"]
    (store.directory(jobs[1]["id"]) / "output/camera_config.yaml").write_text("edited")
    with pytest.raises(ValueError, match="已改变"):
        freeze_a(store, jobs[1]["id"])


@pytest.mark.skipif(not os.getenv("HSCALIB_GUIDANCE_FIXTURE"), reason="需原生检测器在真实录包上生成的 detections.jsonl 目录")
def test_real_detector_records_evaluate():
    state = evaluate(load(os.environ["HSCALIB_GUIDANCE_FIXTURE"]), BOARD, 0, source="recording")
    assert state["records"] > 0
    assert sum(c["adopted"] for c in state["cameras"].values()) > 0
    assert all(len(v.get("corners", [])) in (0, 88) for v in state["latest"].values())


def test_capture_failure_shows_last_log_line(tmp_path):
    store = Store(tmp_path / "data")
    job = create_job(store, sdk_config(), {"kind": "capture_a", "sn": "x", "host": "unit.invalid",
                                           "columns": 11, "rows": 8, "square_mm": 50})
    directory = store.directory(job["id"])
    (directory / "solver.log").write_text("connecting\ngetDeviceSn failed (HTTP status 404); device firmware may lack /v1/device/sn, capture refused\n")
    with pytest.raises(ValueError, match="/v1/device/sn"):
        collect(job["request"], directory, 1)
