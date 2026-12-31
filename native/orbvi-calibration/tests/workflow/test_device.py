import sys

import pytest

from calibration_workflow.device import control
from calibration_workflow.jobs import create_job
from calibration_workflow.store import Store, read_json, sha256, write_json


def snapshot():
    return {"device_sn": "f0dc35c3ba8695ef", "active_device_sn": "f0dc35c3ba8695ef",
            "reboot_required": False, "write_performed": False,
            "calibration_json": '{"status":"READY","calibration_hash":"existing-camera-hash","intrinsics":[]}',
            "device_info": {"device_model": "orbvi-4vl"}}


def config():
    return {"sdk": {"library": sys.executable, "revision": "unit fixture"}}


def test_read_preserves_existing_identity_and_calibration_baseline(tmp_path, monkeypatch):
    def execute(request, directory):
        write_json(directory / "snapshot.json", snapshot())
    monkeypatch.setattr("calibration_workflow.device.run_sdk", execute)
    store = Store(tmp_path / "data")
    result = control(store, config(), {"host": "unit.invalid", "port": 18088}, write=False)
    assert result["active_device_sn"] == "f0dc35c3ba8695ef"
    baseline = store.root / "baselines" / result["baseline_id"]
    calibration = baseline / "calibration.json"
    assert calibration.read_text(encoding="utf-8") == snapshot()["calibration_json"]
    manifest = read_json(baseline / "manifest.json")
    assert manifest["files"]["calibration.json"]["sha256"] == sha256(calibration)
    assert manifest["calibration_hash"] == "existing-camera-hash"


@pytest.mark.parametrize("sn", ["ORBVI123456789", "测" * 14])
def test_write_returns_pending_identity_without_reboot_or_new_active_sn(tmp_path, monkeypatch, sn):
    def execute(request, directory):
        state = snapshot()
        state.update(device_sn=request["target_sn"], reboot_required=True, write_performed=True)
        write_json(directory / "snapshot.json", state)
    monkeypatch.setattr("calibration_workflow.device.run_sdk", execute)
    result = control(Store(tmp_path / "data"), config(), {"host": "unit.invalid", "target_sn": sn,
        "expected_active_sn": "f0dc35c3ba8695ef", "expected_saved_sn": "f0dc35c3ba8695ef"}, write=True)
    assert result["device_sn"] == sn and result["reboot_required"]
    assert result["active_device_sn"] == "f0dc35c3ba8695ef"


def test_write_accepts_immediately_applied_identity(tmp_path, monkeypatch):
    def execute(request, directory):
        state = snapshot()
        state.update(device_sn=request["target_sn"], active_device_sn=request["target_sn"],
                     reboot_required=False, write_performed=True)
        write_json(directory / "snapshot.json", state)
    monkeypatch.setattr("calibration_workflow.device.run_sdk", execute)
    result = control(Store(tmp_path / "data"), config(), {"host": "unit.invalid", "target_sn": "ORBVI123456789",
        "expected_active_sn": "f0dc35c3ba8695ef", "expected_saved_sn": "f0dc35c3ba8695ef"}, write=True)
    assert result["device_sn"] == result["active_device_sn"] == "ORBVI123456789"
    assert not result["reboot_required"]


@pytest.mark.parametrize("data,reason", [
    ({"target_sn": "short", "expected_active_sn": "old", "expected_saved_sn": "old"}, "14"),
    ({"target_sn": "ORBVI123456789"}, "先读取"),
])
def test_invalid_or_unconfirmed_write_is_rejected(tmp_path, data, reason):
    with pytest.raises(ValueError, match=reason):
        control(Store(tmp_path / "data"), config(), {"host": "unit.invalid", **data}, write=True)


def test_identity_cannot_change_during_preview_or_capture(tmp_path):
    store = Store(tmp_path / "data")
    create_job(store, config(), {"kind": "capture_a", "sn": "existing", "host": "unit.invalid",
        "columns": 11, "rows": 8, "square_mm": 50, "start_in_preview": True})
    with pytest.raises(ValueError, match="先结束"):
        control(store, config(), {"host": "unit.invalid", "target_sn": "ORBVI123456789",
            "expected_active_sn": "existing", "expected_saved_sn": "existing"}, write=True)


@pytest.mark.parametrize('writing', [False, True])
def test_connection_error_identifies_endpoint_and_read_does_not_claim_write(tmp_path, monkeypatch, writing):
    from types import SimpleNamespace
    from calibration_workflow.device import run_sdk
    monkeypatch.setattr('calibration_workflow.device.subprocess.run', lambda *a, **kw: SimpleNamespace(returncode=1))
    request = {'host': 'unit.invalid', 'port': 18088}
    if writing:
        request['target_sn'] = 'ORBVI123456789'
    with pytest.raises(ValueError) as error:
        run_sdk(request, tmp_path)
    message = str(error.value)
    assert 'unit.invalid:18088' in message
    assert ('写入失败后' in message) == writing
    assert ('读取失败，未执行 SN 写入' in message) != writing
