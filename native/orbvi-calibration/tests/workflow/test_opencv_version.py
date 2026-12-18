"""execution.json records the OpenCV version each algorithm reports."""
import json

from calibration_workflow.worker import opencv_versions


def test_opencv_versions_collects_reported_versions(tmp_path):
    output = tmp_path / "output"
    (output / "stop-01").mkdir(parents=True)
    (output / "tscm_report.json").write_text(json.dumps({"schema_version": "tscm-report-v1", "opencv_version": "4.13.0"}))
    (output / "stop-01/report.json").write_text(json.dumps({"opencv_version": "4.5.4"}))
    (output / "other.json").write_text(json.dumps({"schema_version": 1}))
    (output / "broken.json").write_text("{")
    (output / "list.json").write_text("[]")
    assert opencv_versions(tmp_path) == {"output/stop-01/report.json": "4.5.4", "output/tscm_report.json": "4.13.0"}


def test_opencv_versions_without_output(tmp_path):
    assert opencv_versions(tmp_path) == {}
