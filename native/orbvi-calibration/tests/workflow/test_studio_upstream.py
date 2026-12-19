"""Behaviour upstreamed from the ORBVI Studio copy of the engine (2026-12)."""
import importlib
import os
import subprocess
import sys
from pathlib import Path

import pytest

from calibration_workflow import adapters, b_positions
from calibration_workflow.guidance import evaluate
from calibration_workflow.jobs import create_job
from calibration_workflow.store import Store
from test_device import config
from test_guidance import BOARD, IDS, record, view

ROOT = Path(__file__).resolve().parents[2]


def test_every_engine_module_imports():
    for path in sorted((ROOT / "calibration_workflow").glob("*.py")):
        if path.stem != "__main__":
            importlib.import_module(f"calibration_workflow.{path.stem}")


def test_b_positions_need_four_cameras_by_three_angles():
    assert b_positions.target({"camera_index": 3, "angle_index": 2}) == {"camera_index": 3, "angle_index": 2}
    for bad in ({"camera_index": 4, "angle_index": 1}, {"camera_index": 0, "angle_index": 0}, {"camera_index": True, "angle_index": 1}):
        with pytest.raises(ValueError):
            b_positions.target(bad)
    cells = [{"b_target": {"camera_index": c, "angle_index": a}, "camera_indices": [c]} for c in range(4) for a in (1, 2, 3)]
    assert len(b_positions.coverage(cells)) == 12
    with pytest.raises(ValueError, match="不能重复"):
        b_positions.coverage(cells + cells[:1])
    with pytest.raises(ValueError, match="共 12 个"):
        b_positions.coverage(cells[:-1])
    with pytest.raises(ValueError, match="仅包含指定相机"):
        b_positions.coverage([{**cells[0], "camera_indices": [0, 1]}])


def test_live_records_beyond_skew_are_rejected_not_sampled():
    views = {role: view(role, 1_000_000 + (50_000_000 if role == "left" else 0), cx=300, cy=400, size=280) for role in IDS}
    state = evaluate([record(1, views)], BOARD, 10_000_000)
    assert all(camera["rejected"].get("skew_exceeded") == 1 for camera in state["cameras"].values())
    assert all(camera["adopted"] == 0 for camera in state["cameras"].values())
    within = evaluate([record(1, views)], BOARD, 100_000_000)
    assert not any(camera["rejected"].get("skew_exceeded") for camera in within["cameras"].values())


def test_capture_failures_become_operator_actions(tmp_path):
    (tmp_path / "solver.log").write_text('Traceback (most recent call last):\n  File "x.py", line 1\nRuntimeError: FrameSync freshness timeout\n')
    assert adapters.last_error(tmp_path) == "FrameSync freshness timeout"
    assert "重新插拔" in adapters.capture_failure_message(tmp_path, 1)
    (tmp_path / "solver.log").write_text("ValueError: something else\n")
    assert adapters.capture_failure_message(tmp_path, 7) == "SDK 采集未完成，进程返回 7：something else"


def capture_a(tmp_path, **extra):
    data = {"kind": "capture_a", "sn": "unit", "host": "unit.invalid", "columns": 11, "rows": 8, "square_mm": 50,
            "storage_mode": "calibration_samples", **extra}
    return create_job(Store(tmp_path / "data"), config(), data)["request"]["parameters"]


def test_capture_defaults_stay_strict_and_overrides_are_bounded(tmp_path):
    factory = capture_a(tmp_path / "factory")
    assert (factory["policy"], factory["allow_stream_gaps"]) == ("FailOnLoss", False)
    assert (factory["sample_rate_hz"], factory["sample_max_groups"], factory["sample_max_bytes"]) == (5, 0, 0)
    desktop = capture_a(tmp_path / "desktop", allow_stream_gaps=True, sample_rate_hz=2, sample_max_groups=600,
                        sample_max_bytes=1024 ** 3)
    assert (desktop["policy"], desktop["sample_rate_hz"], desktop["sample_max_groups"]) == ("BestEffort", 2, 600)
    with pytest.raises(ValueError, match="超出范围"):
        capture_a(tmp_path / "bad", sample_rate_hz=31)
    with pytest.raises(ValueError, match="布尔值"):
        capture_a(tmp_path / "bad2", allow_stream_gaps="yes")
    # Whole recordings attach to the SDK capture session, which takes no loss policy.
    whole = capture_a(tmp_path / "whole", storage_mode="full_recording", allow_stream_gaps=True)
    assert whole["policy"] == "SessionAttach"
