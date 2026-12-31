"""The current bridge wrapper provides every operation docs/device-interface.md lists."""
import inspect

from calibration_workflow import device_interface as contract
from calibration_workflow.native_sdk import SDK


def methods(protocol):
    return {name for name, value in vars(protocol).items() if callable(value) and not name.startswith("_")}


def test_sdk_wrapper_covers_the_documented_device_operations():
    for protocol in (contract.RecordingBackend, contract.CaptureBackend, contract.DeviceIdentity):
        for name in methods(protocol):
            assert hasattr(SDK, name), f"{protocol.__name__}.{name} missing from native_sdk.SDK"
            wanted = list(inspect.signature(getattr(protocol, name)).parameters)
            actual = list(inspect.signature(getattr(SDK, name)).parameters)
            assert wanted == actual, (name, wanted, actual)


def test_engine_does_not_link_the_sdk():
    from pathlib import Path
    root = Path(__file__).resolve().parents[2]
    for path in root.rglob("CMakeLists.txt"):
        assert "orbvi_sdk" not in path.read_text(errors="ignore"), path


def test_interface_document_covers_every_backend_operation():
    from pathlib import Path
    text = (Path(__file__).resolve().parents[2] / "docs/device-interface.md").read_text(encoding="utf-8")
    for name in ("capture", "guidance_replay", "image_index", "export_selected", "export_b",
                 "device_sn", "device_read", "solve_dataset", "probe", "install", "hscalib_vins"):
        assert name in text, name
