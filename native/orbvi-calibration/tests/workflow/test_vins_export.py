# SPDX-License-Identifier: MPL-2.0
"""Studio's export_vins step writes a ROS1 bag that Kalibr's ROS-free dataset readers read back exactly."""
import importlib.util
import json
from pathlib import Path

import pytest

np = pytest.importorskip("numpy")
cv2 = pytest.importorskip("cv2")
pytest.importorskip("rosbags")

from calibration_workflow import ENGINE_ROOT, vins_export  # noqa: E402

SOURCE = ENGINE_ROOT / "algorithms/kalibr/aslam_offline_calibration/kalibr/python/kalibr_common/DatasetSource.py"
spec = importlib.util.spec_from_file_location("DatasetSource", SOURCE)
source = importlib.util.module_from_spec(spec)
spec.loader.exec_module(source)

START = 1_766_000_000_000_000_000


def dataset(tmp_path, frames=6, imu=40):
    root = tmp_path / "job"
    data = root / "output/dataset"
    rows, images = [], {}
    for side in ("left", "right"):
        (data / side).mkdir(parents=True)
        for index in range(frames):
            ns = START + 7_000_000 + index * 50_000_000 + (1 if side == "right" else 0)
            image = ((np.arange(256 * 320).reshape(256, 320) + index * 13 + (side == "right") * 101) % 251).astype(np.uint8)
            path = f"{side}/{ns}.png"
            cv2.imwrite(str(data / path), image)
            rows.append({"side": side, "path": path, "timestamp_ns": str(ns)})
            images[(side, ns)] = image
    (data / "timed-images.jsonl").write_text("".join(json.dumps(r) + "\n" for r in rows))
    samples = [{"timestamp_ns": str(START + i * 5_000_000), "angular_velocity": [0.1 * i, 0.2, -0.3],
                "linear_acceleration": [0.0, 0.5 * i, -9.81]} for i in range(imu)]
    (data / "imu.jsonl").write_text("".join(json.dumps(s) + "\n" for s in samples))
    return root, images, samples


def test_export_then_read_images_and_imu_back(tmp_path):
    root, images, samples = dataset(tmp_path)
    vins_export.export(root, 0)
    bag = root / "output/0.bag"
    report = json.loads((root / "output/bag-report.json").read_text(encoding="utf-8"))
    assert report["complete"] and report["counts"]["/stereo/left"] == 6 and report["counts"][vins_export.TOPICS["imu"]] == 40

    for side in ("left", "right"):
        index = source.BagImageIndex(bag, "/stereo/" + side)
        stamps = [row[0] for row in index.rows]
        assert stamps == sorted(ns for s, ns in images if s == side)
        for position, ns in enumerate(stamps):
            msgtype, message = index.message(position)
            decoded = source.decode_image_message(msgtype, message)
            assert np.array_equal(decoded, images[(side, ns)])
            assert message.header.frame_id == f"pair0_{side}"
        # The index keeps timestamps only and reopens the bag in another process.
        assert set(index.__getstate__()) >= {"rows", "bagfile"} and index.__getstate__()["_reader"] is None

    imu = source.bag_messages(bag, vins_export.TOPICS["imu"])
    assert [row[0] for row in imu] == [int(s["timestamp_ns"]) for s in samples]
    assert [row[0] for row in imu] == [row[1] for row in imu]  # header time == record time
    last = imu[-1][3]
    assert (last.angular_velocity.x, last.linear_acceleration.y) == pytest.approx((3.9, 19.5))
    assert last.orientation_covariance[0] == -1


def test_dataset_directory_readers_match_the_export_input(tmp_path):
    root, images, samples = dataset(tmp_path, frames=3, imu=5)
    data = root / "output/dataset"
    rows = source.directory_images(data, "/stereo/right")
    assert [ns for ns, _ in rows] == sorted(ns for s, ns in images if s == "right")
    assert np.array_equal(source.read_image_file(data, rows[0][1]), images[("right", rows[0][0])])
    with pytest.raises(RuntimeError, match="escapes"):
        source.read_image_file(data, "../../outside.png")
    assert [ns for ns, _, _ in source.directory_imu(data)] == [int(s["timestamp_ns"]) for s in samples]
    with pytest.raises(RuntimeError, match="Could not find stream"):
        source.directory_images(data, "/stereo/middle")


def test_image_decoding_covers_the_ros_encodings():
    class Message:
        def __init__(self, encoding, data, width=4, height=2, step=None, big=0):
            self.encoding, self.data, self.width, self.height = encoding, data, width, height
            self.step, self.is_bigendian = step or width * (len(data) // (width * height)), big
    gray = np.arange(8, dtype=np.uint8).reshape(2, 4)
    assert np.array_equal(source.decode_image_message("sensor_msgs/msg/Image", Message("mono8", gray.tobytes())), gray)
    wide = (gray.astype("<u2") * 256)
    assert np.array_equal(source.decode_image_message("sensor_msgs/msg/Image", Message("mono16", wide.tobytes())), gray)
    color = np.dstack([gray] * 3)
    assert np.array_equal(source.decode_image_message("sensor_msgs/msg/Image", Message("bgr8", color.tobytes())), gray)
    padded = np.hstack([gray, np.zeros((2, 4), np.uint8)])  # step larger than width
    assert np.array_equal(source.decode_image_message("sensor_msgs/msg/Image", Message("mono8", padded.tobytes(), step=8)), gray)
    with pytest.raises(RuntimeError, match="Unsupported Image Encoding"):
        source.decode_image_message("sensor_msgs/msg/Image", Message("yuv422", bytes(16)))
    ok, png = cv2.imencode(".png", gray)
    compressed = type("C", (), {"data": png.tobytes()})()
    assert np.array_equal(source.decode_image_message("sensor_msgs/msg/CompressedImage", compressed), gray)
