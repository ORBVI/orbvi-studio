import copy
import json
from types import SimpleNamespace
from unittest.mock import Mock

import pytest

from calibration_workflow.guidance import DEFAULT_RULES, evaluate, snapshot
from calibration_workflow.jobs import create_job
from calibration_workflow.store import Store
from test_device import config
from test_guidance import BOARD, record, view
from test_lite import capture_data
from test_performance_pipeline import capture_fixture


@pytest.mark.parametrize("port", [18088, 18088.0])
def test_legacy_capture_retains_default_model_and_numeric_port_inputs(tmp_path, port):
    created = create_job(Store(tmp_path), config(), {
        "kind": "capture_a", "sn": "legacy", "host": "unit.invalid", "port": port,
        "columns": 11, "rows": 8, "square_mm": 50})
    assert created["request"]["model"] == "4VL"
    assert created["request"]["parameters"]["port"] == 18088
    assert "connection" not in created["request"]["parameters"]


def test_both_products_use_configured_guidance_rules(tmp_path):
    settings = config()
    settings["guidance_rules"] = {**copy.deepcopy(DEFAULT_RULES), "pair_target": 7}
    network = create_job(Store(tmp_path / "network"), settings,
                         {**capture_data(), "model": "4VL", "host": "unit.invalid"})
    lite = create_job(Store(tmp_path / "lite"), settings, capture_data())
    assert network["request"]["guidance_rules"] == settings["guidance_rules"]
    assert lite["request"]["guidance_rules"] == settings["guidance_rules"]


def test_lite_supplement_keeps_frozen_rules(tmp_path):
    store = Store(tmp_path)
    settings = config()
    settings["guidance_rules"] = {**copy.deepcopy(DEFAULT_RULES), "pair_target": 23}
    parent = create_job(store, settings, capture_data())
    store.finish(parent["id"], "succeeded", {"capture_complete": True})
    settings["guidance_rules"]["pair_target"] = 31
    supplement = create_job(store, settings, {**capture_data(), "supplement_of": parent["id"]})
    assert supplement["request"]["guidance_rules"]["pair_target"] == 23
    network = create_job(Store(tmp_path / "network"), settings,
                         {**capture_data(), "model": "4VL", "host": "unit.invalid"})
    assert network["request"]["guidance_rules"]["pair_target"] == 31


def test_lite_uses_legacy_guidance():
    row = record(1, {"front": view("front", 10, cx=640, cy=540, size=300)})
    row["saved_candidate"] = False
    legacy = evaluate([row], BOARD, 0)
    assert legacy["cameras"]["front"]["adopted"] == 1
    assert "rotation" not in legacy["cameras"]["front"]
    assert "tilt_vertical_signed" not in legacy["latest"]["front"]["features"]
    assert set(legacy) == {"rules", "board", "max_skew_ns", "source", "records", "recording_records",
                           "archive_checked", "collection_status", "cameras", "pairs", "latest", "hints"}
    lite = evaluate([row], BOARD, 0, model="4V Lite")
    assert lite == legacy


def test_legacy_snapshot_keeps_guidance_path(tmp_path):
    folder = tmp_path / "guidance"
    folder.mkdir()
    row = record(1, {"front": view("front", 10, cx=640, cy=540, size=300)})
    (folder / "detections.jsonl").write_text(json.dumps(row) + "\n")
    (folder / "1-front.jpg").write_bytes(b"fixture")
    job = {"id": "fixture", "kind": "capture_a", "status": "running", "request": {
        "parameters": {"board": BOARD, "max_skew_ns": 0}, "guidance_rules": DEFAULT_RULES}}
    result = snapshot(SimpleNamespace(directory=lambda ident: tmp_path), job)
    assert result["cameras"]["front"]["adopted"] == 1
    assert "next_step" not in result


def test_rejected_submission_cleans_up_temporary_job(tmp_path, monkeypatch):
    store, settings, capture, data = capture_fixture(tmp_path)
    original = store.directory(capture["id"]) / "output/capture.mcap"
    original.write_bytes(b"changed source")
    cleanup = Mock()
    monkeypatch.setattr("calibration_workflow.jobs.shutil.rmtree", cleanup)
    with pytest.raises(ValueError, match="SHA"):
        create_job(store, settings, data)
    cleanup.assert_called_once()
    directory = cleanup.call_args.args[0]
    assert directory.parent == store.root / "jobs" and directory.name != capture["id"]
    assert not (store.root / "unsubmitted").exists()


def test_duplicate_submission_cleans_up_temporary_job(tmp_path, monkeypatch):
    store, settings, capture, data = capture_fixture(tmp_path)
    first = create_job(store, settings, data, defer_preparation=True)
    cleanup = Mock()
    monkeypatch.setattr("calibration_workflow.jobs.shutil.rmtree", cleanup)
    second = create_job(store, settings, data, defer_preparation=True)
    assert first["id"] == second["id"]
    cleanup.assert_called_once()
    directory = cleanup.call_args.args[0]
    assert directory.parent == store.root / "jobs" and directory.name not in {capture["id"], first["id"]}
    assert not (store.root / "unsubmitted").exists()
