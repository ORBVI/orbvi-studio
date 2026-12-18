import sys
from pathlib import Path
from types import SimpleNamespace
from uuid import uuid4

import pytest

from calibration_workflow import native_task
from calibration_workflow.native_sdk import SDK
from calibration_workflow.store import Store, read_json, sha256, write_json
from calibration_workflow.worker import run_job


def test_phase_progress_preserves_counts_and_cross_process_history(tmp_path):
    from calibration_workflow.progress import PhaseProgress
    path = tmp_path / "progress.json"
    tick = [1000]
    progress = PhaseProgress(path, clock_ms=lambda: tick[0])
    progress.update(phase="connecting", images=0)
    tick[0] = 1100
    progress.update(phase="recording", frames=1, images=4, imu=10, bytes=500)
    tick[0] = 1200
    progress.update({"phase": "recording", "frames": 2, "images": 8, "imu": 20, "bytes": 900})
    tick[0] = 1300
    child = PhaseProgress(path, clock_ms=lambda: tick[0])
    child.update(phase="closing_detection", frames=0, images=0, imu=0, bytes=0)
    tick[0] = 1600
    progress.update(phase="selecting_samples")
    state = read_json(path)
    assert {key: state[key] for key in ("frames", "images", "imu", "bytes")} == {
        "frames": 2, "images": 8, "imu": 20, "bytes": 900}
    assert state["phase"] == "selecting_samples"
    assert state["phase_started_unix_ms"] == state["updated_unix_ms"] == 1600
    assert [(entry["phase"], entry["elapsed_ms"]) for entry in state["phase_history"]] == [
        ("connecting", 100), ("recording", 200), ("closing_detection", 300)]


@pytest.mark.parametrize("has_native_index", [True, False])
def test_capture_reuses_native_index_and_reports_remaining_stages(tmp_path, monkeypatch, has_native_index):
    indexed = []
    index = {"complete": True, "roles": {}}
    class FakeSDK:
        def capture(self, host, port, sn, output, report, duration, with_lidar, stopped, progress, *args):
            Path(output).write_bytes(b"original MCAP")
            for phase in ("preview", "recording", "draining", "closing_detection", "stopping_source", "verifying_recording"):
                progress({"phase": phase, "frames": 3, "images": 12, "imu": 30, "bytes": 900})
            if has_native_index:
                write_json(Path(output).parent / "image-index.json", index)
        def image_index(self, recording, target):
            indexed.append(str(recording))
            write_json(target, index)
    monkeypatch.setattr(native_task, "SDK", lambda _: FakeSDK())
    monkeypatch.setattr("calibration_workflow.guidance.load", lambda _: [{"recording": True, "clock": "sensor"}])
    groups = [{"key":"0", "usable_roles": ["front"]}]
    monkeypatch.setattr("calibration_workflow.samples.select_groups", lambda *args, **kwargs: groups)
    def export(sdk, recordings, groups, dataset, directory, companions=True):
        assert companions is True
        for role in ('front','right','rear','left'):
            image = dataset / f"frames/{role}/0.jpg"
            image.parent.mkdir(parents=True)
            image.write_bytes(b"original JPEG")
        write_json(dataset/'selection.json', {'groups':groups})
    monkeypatch.setattr("calibration_workflow.samples.export_groups", export)
    request = {"kind": "capture_a", "sn": "unit", "tool": {"library": "fake"}, "guidance_rules": {},
               "parameters": {"host": "unit.invalid", "port": 18088, "duration_sec": 0, "guidance": True,
                              "board": {"columns": 11, "rows": 8, "square_mm": 50}, "max_skew_ns": 0}}
    path = tmp_path / "job-input.json"
    write_json(path, request)
    monkeypatch.setattr(sys, "argv", ["native-task", "--job-input", str(path)])
    monkeypatch.setattr(native_task.signal, "signal", lambda *args: None)
    native_task.main()
    state = read_json(tmp_path / "capture-progress.json")
    phases = [entry["phase"] for entry in state["phase_history"]] + [state["phase"]]
    expected = ["connecting", "preview", "recording", "draining", "closing_detection", "stopping_source", "verifying_recording"]
    if not has_native_index:
        expected.append("indexing_recording")
    expected += ["selecting_samples", "exporting_samples", "packing_samples"]
    assert phases == expected
    assert len(indexed) == (0 if has_native_index else 1)
    assert state["images"] == 12 and state["bytes"] == 900
    # The worker hashes the recording once while collecting artifacts.
    assert 'source_sha256' not in read_json(tmp_path / "output/selected-samples.json")
    assert len(list((tmp_path/'output/calibration-dataset/frames').glob('*/*.jpg')))==4
    import zipfile
    with zipfile.ZipFile(tmp_path/'output/calibration-samples.zip') as archive:
        assert set(archive.namelist())=={'selection.json','frames/front/0.jpg'}
    assert (tmp_path / "output/calibration-samples.zip").exists()


def test_sdk_accepts_new_capture_phases_and_inspect_index_fallback(tmp_path):
    sdk = SDK.__new__(SDK)
    sdk.lib = SimpleNamespace()
    calls, updates = [], []
    def call(function, *args):
        calls.append(function)
        if function == "hscalib_sdk_capture":
            for phase in (3, 4, 5, 6):
                args[14](3, 12, 30, 900, 1, phase, None)
    sdk.call = call
    sdk.capture("unit", 18088, "sn", tmp_path / "capture.mcap", tmp_path / "report.json", 0, False,
                lambda: False, updates.append)
    assert [state["phase"] for state in updates] == ["draining", "closing_detection", "stopping_source", "verifying_recording"]
    sdk.inspect_index("recording", "inspection", "index")
    assert calls[-2:] == ["hscalib_sdk_inspect", "hscalib_sdk_image_index"]
    sdk.lib.hscalib_sdk_inspect_index = lambda *args: 0
    sdk.inspect_index("recording", "inspection", "index")
    assert calls[-1] == "hscalib_sdk_inspect_index"


@pytest.mark.parametrize("selected", [True, False])
def test_native_solver_progress_is_not_finished_before_worker_validation(tmp_path, monkeypatch, selected):
    from calibration_workflow.progress import PhaseProgress
    class FakeSDK:
        def solve_dataset(self, dataset, output, parameters):
            assert read_json(tmp_path / "solve-progress.json")["phase"] == "solving"
            output.mkdir()
        def solve_a(self, recording, dataset, output, parameters):
            assert read_json(tmp_path / "solve-progress.json")["phase"] == "solving"
    monkeypatch.setattr(native_task, "SDK", lambda _: FakeSDK())
    def export(*args):
        assert read_json(tmp_path / "solve-progress.json")["phase"] == "exporting_selected"
    monkeypatch.setattr("calibration_workflow.samples.export_groups", export)
    request = {"kind": "solve_a", "tool": {"library": "fake"}, "parameters": {"clock": "sensor"},
               "inputs": [{"path": str(tmp_path / "capture.mcap"), "sha256": "unit"}]}
    if selected:
        manifest = tmp_path / "selected.json"
        write_json(manifest, {"groups": [{"key": "0"}], "sources": [{'sha256':'unit'}]})
        request["sample_selection"] = {"manifest": str(manifest), "policy": "detected_unique_v1"}
    write_json(tmp_path / "job-input.json", request)
    PhaseProgress(tmp_path / "solve-progress.json").update(phase="validating_inputs")
    monkeypatch.setattr(sys, "argv", ["native-task", "--job-input", str(tmp_path / "job-input.json")])
    native_task.main()
    state = read_json(tmp_path / "solve-progress.json")
    assert [entry["phase"] for entry in state["phase_history"]] == (["validating_inputs", "exporting_selected"] if selected else ["validating_inputs"])
    assert state["phase"] == "solving"


def test_worker_progress_includes_validation_and_collecting_after_child(tmp_path, monkeypatch):
    store = Store(tmp_path / "data")
    ident = str(uuid4())
    directory = store.directory(ident)
    directory.mkdir()
    helper = tmp_path / "child.py"
    helper.write_text("from pathlib import Path\nfrom calibration_workflow.progress import PhaseProgress\n"
                      "PhaseProgress(Path.cwd()/'solve-progress.json').update(phase='solving',groups=7)\n")
    executable = str(Path(sys.executable).resolve())
    request = {"id": ident, "kind": "solve_a", "sn": "unit", "inputs": [], "timeout_seconds": 5,
               "tool": {"backend": "sdk_library", "command": [executable, str(helper)], "executable_sha256": sha256(executable)}}
    store.enqueue(ident, request)
    def collect(request, directory, code):
        assert code == 0
        assert read_json(directory / "solve-progress.json")["phase"] == "collecting_results"
        return {"solver_status": "succeeded"}
    monkeypatch.setattr("calibration_workflow.worker.collect", collect)
    run_job(store, store.claim())
    state = read_json(directory / "solve-progress.json")
    assert store.get(ident)["status"] == "succeeded"
    assert [entry["phase"] for entry in state["phase_history"]] == [
        "validating_inputs", "solving", "verifying_inputs", "collecting_results"]
    assert state["phase"] == "finished" and state["groups"] == 7
