import copy
import os

import pytest

from calibration_workflow.device import control, usb_devices
from calibration_workflow.guidance import DEFAULT_RULES
from calibration_workflow.jobs import create_job, freeze_a
from calibration_workflow.products import bindings, connection
from calibration_workflow.samples import candidate_groups, select_groups
from calibration_workflow.store import Store, read_json, write_json, sha256
from test_device import config
from test_guidance import BOARD
from test_samples import group, source
from test_workbench import a_data, write_a_report
from calibration_workflow.adapters import collect
from calibration_workflow.worker import run_job


USB = {"vendor_id": 0x3652, "product_id": 0x1056, "serial_number": "lite-unit"}


def capture_data():
    return {"kind": "capture_a", "model": "4V Lite", "sn": "lite-unit", "usb": dict(USB),
            "columns": 11, "rows": 8, "square_mm": 50}


def test_lite_capture_freezes_usb_without_network_endpoint(tmp_path):
    job = create_job(Store(tmp_path), config(), capture_data())
    p = job["request"]["parameters"]
    assert p["connection"] == {"model": "4V Lite", "transport": "uvc_vendor_bulk", "usb": USB}
    assert p["storage_mode"] == "calibration_samples" and p["sample_rate_hz"] == 5
    assert p["host"] == "" and job["request"]["model"] == "4V Lite"
    assert job["request"]["guidance_rules"] == DEFAULT_RULES


@pytest.mark.parametrize("changes", [
    {"usb": None}, {"usb": {**USB, "vendor_id": 0}}, {"usb": {**USB, "product_id": True}},
    {"usb": {**USB, "serial_number": ""}}, {"usb": {**USB, "sysfs_device_path": "/dev/video0"}},
    {"transport": "network"}, {"model": "4P"},
])
def test_lite_rejects_ambiguous_connections(changes):
    with pytest.raises(ValueError):
        connection({**capture_data(), **changes})


def test_lite_cannot_enter_lidar_station(tmp_path):
    with pytest.raises(ValueError, match="不支持工位 B"):
        create_job(Store(tmp_path), config(), {**capture_data(), "kind": "capture_b"})


def test_lite_selection_uses_recorded_ids_and_retains_companions():
    rows = [group(1, 100), group(2, 200)]
    data = source(rows)
    for role, ident in bindings("4V Lite").items():
        data["index"]["roles"][role]["camera_id"] = ident
        for row in rows:
            row["views"][role]["camera_id"] = ident
    candidates = candidate_groups([data], BOARD, 0, "sensor", model="4V Lite")
    assert len(candidates) == 2
    assert {r: v["camera_id"] for r, v in candidates[0]["views"].items()} == bindings("4V Lite")
    assert len(select_groups([data], BOARD, 0, "sensor", model="4V Lite")) == 1
    with pytest.raises(ValueError, match="身份"):
        candidate_groups([data], BOARD, 0, "sensor")
    wrong = copy.deepcopy(data)
    wrong["records"][0]["views"]["front"]["camera_id"] = "3"
    with pytest.raises(ValueError, match="身份"):
        candidate_groups([wrong], BOARD, 0, "sensor", model="4V Lite")


def test_frozen_result_is_separate_for_same_sn_different_products(tmp_path):
    raw = tmp_path / "input.mcap"
    raw.write_bytes(b"source fixture")
    store = Store(tmp_path / "data")
    network = create_job(store, config(), a_data(raw))
    lite = create_job(store, config(), {**a_data(raw), "model": "4V Lite"})
    store.freeze_a(network["id"], "network")
    store.freeze_a(lite["id"], "lite")
    assert store.frozen_a(lite["sn"])["job_id"] == network["id"]
    assert store.frozen_a(lite["sn"], "4V Lite")["job_id"] == lite["id"]
    assert store.frozen_jobs() == {network["id"], lite["id"]}
    assert lite["request"]["parameters"]["platform"] == "x5"
    assert lite["request"]["parameters"]["image_ids"] == ["1", "0", "3", "2"]


def test_supplement_rejects_same_sn_other_model(tmp_path):
    store = Store(tmp_path)
    parent = create_job(store, config(), {**capture_data(), "model": "4VL", "host": "unit.invalid"})
    store.finish(parent["id"], "succeeded", {"capture_complete": True})
    with pytest.raises(ValueError, match="补采必须关联"):
        create_job(store, config(), {**capture_data(), "supplement_of": parent["id"]})


def test_usb_read_is_locked_out_during_capture(tmp_path, monkeypatch):
    store = Store(tmp_path)
    create_job(store, config(), capture_data())
    monkeypatch.setattr("calibration_workflow.device.run_sdk", lambda *args: pytest.fail("must not open occupied USB"))
    with pytest.raises(ValueError, match="先结束"):
        control(store, config(), capture_data())


def test_usb_probe_saves_snapshot_and_rejects_wrong_device(tmp_path, monkeypatch):
    state = {"device_model": "orbvi-4v-lite", "device_sn": "lite-unit", "active_device_sn": "lite-unit",
             "reboot_required": False, "write_performed": False, "calibration_json": "{}"}
    monkeypatch.setattr("calibration_workflow.device.run_sdk", lambda request, directory: write_json(directory / "snapshot.json", state))
    store = Store(tmp_path)
    result = control(store, config(), capture_data())
    manifest = read_json(store.root / "baselines" / result["baseline_id"] / "manifest.json")
    assert manifest["connection"]["usb"] == USB
    state["device_model"] = "orbvi-4p"
    with pytest.raises(ValueError, match="型号或序列号"):
        control(store, config(), capture_data())


@pytest.mark.skipif(os.name == "nt", reason="Linux sysfs layout: interface directories are named 2-1:1.0")
def test_usb_enumeration_reads_parents_without_opening_video(tmp_path):
    p = tmp_path / "2-1"
    p.mkdir()
    for key, value in {"product": "ORBVI 4V Lite Camera\n", "idVendor": "3652\n", "idProduct": "1056\n", "serial": "lite-unit\n"}.items():
        (p / key).write_text(value)
    (tmp_path / "2-1:1.0").mkdir()
    found = usb_devices(tmp_path)
    assert len(found) == 1 and found[0]["usb"]["serial_number"] == "lite-unit"
    assert found[0]["usb"]["sysfs_device_path"] == str(p.resolve())


def passed_lite(store, tmp_path):
    source = tmp_path / "fixture.mcap"
    source.write_bytes(b"unit fixture; no calibration precision claim")
    job = create_job(store, config(), {**a_data(source), "model": "4V Lite", "sn": "lite-unit"})
    directory = store.directory(job["id"])
    write_a_report(directory, job["request"], left=.25)
    write_json(directory / "output/fisheye_result.json", {
        "camera_platform": "x5", "camera_ids": ["1", "0", "3", "2"],
        "reference_frame": "front_optical", "image_sizes": [[1280, 1088]] * 4,
        "files": {"camera_config.yaml": {"sha256": sha256(directory / "output/camera_config.yaml")}}})
    store.finish(job["id"], "succeeded", collect(job["request"], directory, 0))
    return store.get(job["id"])


def test_export_requires_current_frozen_result_and_keeps_installation_separate(tmp_path):
    from zipfile import ZipFile
    store = Store(tmp_path / "data")
    parent = passed_lite(store, tmp_path)
    data = {"kind": "export_a", "model": "4V Lite", "sn": parent["sn"], "a_job_id": parent["id"]}
    with pytest.raises(ValueError, match="冻结"):
        create_job(store, config(), data)
    freeze_a(store, parent["id"])
    job = create_job(store, config(), data)
    run_job(store, store.claim())
    result = store.get(job["id"])
    assert result["status"] == "succeeded", result["error"]
    manifest = result["result"]["manifest"]
    assert manifest["assets_status"] == "not_generated"
    assert manifest["board_installable"] is False
    assert manifest["installation_status"] == "not_run"
    out = store.directory(job["id"]) / "output"
    package = read_json(out / "camera-install.json")
    import hashlib
    import json
    canonical = json.dumps(package["manifest"], sort_keys=True, ensure_ascii=False, separators=(',', ':')).encode()
    assert package["bundle_hash"] == hashlib.sha256(canonical).hexdigest()
    assert package["manifest"]["device_sn"] == parent["sn"]
    assert package["manifest"]["device_model"] == "orbvi-4v-lite"
    assert package["manifest"]["platform"] == "x5"
    assert package["manifest"]["package_kind"] == "camera_lite"
    assert package["manifest"]["files"][0]["sha256"] == sha256(out / "camera_config.yaml")
    assert package["files"][0]["content"].encode() == (out / "camera_config.yaml").read_bytes()
    with ZipFile(out / "camera-export.zip") as archive:
        assert set(archive.namelist()) == {f["path"] for f in manifest["files"]} | {"camera-export.json"}
        assert archive.read("camera_config.yaml") == (store.directory(parent["id"]) / "output/camera_config.yaml").read_bytes()
    (store.directory(parent["id"]) / "output/tscm_report.json").write_text("tampered")
    with pytest.raises(ValueError, match="SHA"):
        create_job(store, config(), data)


def test_lite_result_rejects_wrong_platform_and_mapping(tmp_path):
    store = Store(tmp_path / "data")
    job = passed_lite(store, tmp_path)
    directory = store.directory(job["id"])
    path = directory / "output/fisheye_result.json"
    details = read_json(path)
    for wrong in ({"camera_platform": "rk3588"}, {"camera_ids": ["3", "2", "4", "5"]}):
        write_json(path, {**details, **wrong})
        with pytest.raises(ValueError, match="Lite"):
            collect(job["request"], directory, 0)


def test_usb_enumeration_without_sysfs_returns_empty(tmp_path):
    assert usb_devices(tmp_path / "missing") == []


def test_old_bridge_cannot_silently_use_network_or_rk_solver():
    from types import SimpleNamespace
    from calibration_workflow.native_sdk import SDK
    sdk = SDK.__new__(SDK)
    sdk.lib = SimpleNamespace(hscalib_sdk_solve_a=SimpleNamespace(argtypes=[]))
    with pytest.raises(RuntimeError, match="升级"):
        sdk.device_read("usb.json", "snapshot.json")
    with pytest.raises(RuntimeError, match="升级"):
        sdk.solve_a("input", "dataset", "output", {"platform": "x5"})


@pytest.mark.skipif(not os.getenv("HSCALIB_LITE_FIXTURE") or not os.getenv("HSCALIB_SDK_BRIDGE"),
                    reason="requires SDK and a complete Lite MCAP fixture; synthetic is allowed")
def test_native_lite_archive_index_preview_and_selected_export(tmp_path):
    from pathlib import Path
    from calibration_workflow.native_sdk import SDK
    sdk = SDK(os.environ["HSCALIB_SDK_BRIDGE"])
    source = os.environ["HSCALIB_LITE_FIXTURE"]
    sdk.inspect_index(source, tmp_path / "inspection.json", tmp_path / "index.json")
    assert read_json(tmp_path / "inspection.json")["complete"]
    index = read_json(tmp_path / "index.json")
    assert {r: str(v["camera_id"]) for r, v in index["roles"].items()} == bindings("4V Lite")
    selection = tmp_path / "selection.tsv"
    selection.write_text("".join(f"0\t{r}\t{i}\t{index['roles'][r]['timestamps_ns'][0]}\n"
                               for r, i in bindings("4V Lite").items()))
    sdk.export_selected(source, selection, tmp_path / "dataset")
    sdk.mcap_preview(source, tmp_path / "preview")
    preview = read_json(tmp_path / "preview/preview.json")
    for role in bindings("4V Lite"):
        expected = tmp_path / "preview" / preview["frames"][role]["file"]
        assert (tmp_path / "dataset/frames" / role / "0.jpg").read_bytes() == expected.read_bytes()
    # The fixture contains plain images: exercising the Lite entry must not invent a calibration.
    with pytest.raises(RuntimeError):
        sdk.solve_dataset(tmp_path / "dataset", tmp_path / "output",
                          {"platform": "x5", "columns": 11, "rows": 8, "square_mm": 50})
    assert not (tmp_path / "output/camera_config.yaml").exists()


def test_asset_generator_exit_zero_without_assets_is_not_export_success(tmp_path):
    import sys
    store = Store(tmp_path / "data")
    parent = passed_lite(store, tmp_path)
    freeze_a(store, parent["id"])
    tool = tmp_path / "empty_generator.py"
    tool.write_text("# empty generator fixture\n")
    cfg = config()
    cfg["tools"] = {"x5_gdc_assets": {"command": [sys.executable, str(tool)], "revision": "empty test fixture"}}
    job = create_job(store, cfg, {"kind": "export_a", "model": "4V Lite", "sn": parent["sn"], "a_job_id": parent["id"]})
    run_job(store, store.claim())
    assert store.get(job["id"])["status"] == "failed"
    assert not (store.directory(job["id"]) / "output/camera-export.zip").exists()
