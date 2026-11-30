#include "orbvi_studio/demo_source.hpp"

#include <chrono>
#include <cmath>
#include <utility>

namespace orbvi_studio {
namespace {

std::uint64_t EpochNanoseconds() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
}

StreamSnapshot Stream(
    std::string id,
    double target_rate_hz,
    double observed_rate_hz,
    double latency_ms) {
  return {
      std::move(id),
      "READY",
      target_rate_hz,
      observed_rate_hz,
      0,
      0,
      latency_ms,
      "",
  };
}

}  // namespace

SourceReadResult DemoSource::ReadStatus() {
  const double phase = static_cast<double>(tick_++) * 0.18;
  const double gentle_drift = std::sin(phase);

  DeviceSnapshot snapshot;
  snapshot.device_name = "ORBVI-DEMO";
  snapshot.product = "ORBVI Studio Demo";
  snapshot.device_model = "ORBVI-DEMO-M1";
  snapshot.device_sn = "DEMO-0001";
  snapshot.hardware_profile = "virtual";
  snapshot.app_version = "0.1.0-demo";
  snapshot.sdk_version = "demo";
  snapshot.capabilities = {
      {"raw_fisheye", CapabilityState::Supported, "READY", "", ""},
      {"rectified_fisheye", CapabilityState::TemporarilyUnavailable,
       "WAITING_CALIBRATION", "CALIBRATION_MISSING", "等待标定数据"},
      {"disparity", CapabilityState::Supported, "READY", "", ""},
      {"vio_pose", CapabilityState::Supported, "READY", "", ""},
      {"lidar_point_cloud", CapabilityState::Supported, "READY", "", ""},
      {"bev_display", CapabilityState::Unsupported, "UNSUPPORTED", "", ""},
      {"pano_display", CapabilityState::Unknown, "", "", ""},
  };
  snapshot.state = "READY";
  snapshot.active_sessions = 1;
  snapshot.time_synced = true;
  snapshot.time_source = "PTP";
  snapshot.calibration_version = "v1.0";
  snapshot.calibration_hash = "demo:8b4f2c17";
  snapshot.timestamp_ns = EpochNanoseconds();
  snapshot.streams = {
      Stream("raw_fisheye", 20.0, 19.8 + gentle_drift * 0.08, 4.2),
      Stream("rectified_fisheye", 20.0, 19.6 + gentle_drift * 0.12, 6.8),
      Stream("disparity", 10.0, 9.8 + gentle_drift * 0.05, 11.4),
      Stream("vio_pose", 200.0, 199.2 + gentle_drift * 0.3, 2.1),
      Stream("lidar_point_cloud", 10.0, 10.0, 7.6),
  };
  return SourceReadResult::Success(std::move(snapshot));
}

}  // namespace orbvi_studio
