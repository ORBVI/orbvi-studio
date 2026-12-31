"""Device-side operations the calibration workflow relies on but does not implement.

The workflow works on files and never opens a device or links the ORBVI Host SDK. Everything
below is done by whoever owns the device connection. In ORBVI Studio that is the live-view
adapter. Until the adapter provides these operations, the consumer supplies libraries through
its tools configuration:

- ``native_sdk.SDK`` loads ``tool.library``, the SDK bridge (``RecordingBackend``,
  ``CaptureBackend``, ``DeviceIdentity``);
- ``vins_native.VinsNative`` loads ``tool.vins_library`` (VINS export and rectified preview);
- ``installation`` runs ``installation.helper`` with the probe / install contract.

docs/device-interface.md describes the files each operation reads and writes, and who should own
it. These protocols list the operations by name, so that a replacement backend can be checked
against them; they add no behaviour.
"""
from os import PathLike
from typing import Callable, Optional, Protocol, runtime_checkable

Path = "str | PathLike[str]"


@runtime_checkable
class RecordingBackend(Protocol):
    """Reads ORBVI MCAP recordings (decoding needs the SDK) and writes workflow input files."""

    def inspect(self, input_path: Path, output: Path) -> None: ...
    def inspect_index(self, input_path: Path, inspection: Path, index: Path) -> None: ...
    def image_index(self, input_path: Path, output: Path) -> None: ...
    def mcap_preview(self, input_path: Path, directory: Path) -> None: ...
    def guidance_replay(self, input_path: Path, directory: Path, board: dict, max_skew_ns: int,
                        interval_ms: int) -> None: ...
    def export_selected(self, input_path: Path, selection: Path, dataset: Path) -> None: ...
    def export_b(self, input_path: Path, output: Path, max_skew_ns: int = 0,
                 max_points: int = 10000000) -> None: ...
    # Station A solve through the SDK fisheye calibration API (open point 1 in the document).
    def solve_dataset(self, dataset: Path, output: Path, parameters: dict) -> None: ...
    def solve_a(self, input_path: Path, dataset: Path, output: Path, parameters: dict) -> None: ...


@runtime_checkable
class CaptureBackend(Protocol):
    """Station A / B capture with live preview, guidance and sampling (contract A1)."""

    def capture(self, host: str, port: int, sn: str, output: Path, report: Path, duration: int,
                with_lidar: bool, stopped: Callable[[], bool], progress: Callable[[dict], None],
                preview_directory: Optional[Path] = None,
                recording_requested: Callable[[], bool] = ..., guidance_directory: Optional[Path] = None,
                board: Optional[dict] = None, sampling_config: Optional[Path] = None,
                device_config: Optional[Path] = None, *, lite_vins: bool = False) -> None: ...


@runtime_checkable
class DeviceIdentity(Protocol):
    """Device SN and model (contract D1)."""

    def device_sn(self, host: str, port: int, report: Path, target: Optional[str] = None,
                  expected_active: Optional[str] = None, expected_saved: Optional[str] = None) -> None: ...
    def device_read(self, connection_path: Path, report: Path) -> None: ...


# Installation (contract I1) is an executable, not a library:
#   helper probe HOST PORT DIR
#   helper install HOST PORT PACKAGE DIR EXPECTED_SN EXPECTED_CAMERA_HASH EXPECTED_ACTIVE_SN
INSTALL_HELPER_COMMANDS = ("probe", "install")
INSTALL_PROBE_FILES = ("identity.json", "device-info.json", "calibration-before.json")
INSTALL_RESULT_FILES = ("installed-after.json", "calibration-after.json", "verified.json")
