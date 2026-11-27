#include "orbvi_studio/orbvi_status_mapper.hpp"

#include <map>
#include <string>
#include <utility>

#include "orbvi_sdk/version.hpp"

namespace orbvi_studio {
namespace {

std::string StreamName(orbvi_sdk::StreamId stream_id) {
  switch (stream_id) {
    case orbvi_sdk::StreamId::RawFisheye:
      return "raw_fisheye";
    case orbvi_sdk::StreamId::RectifiedFisheye:
      return "rectified_fisheye";
    case orbvi_sdk::StreamId::Imu:
      return "imu";
    case orbvi_sdk::StreamId::LidarPointCloud:
      return "lidar_point_cloud";
    case orbvi_sdk::StreamId::LidarImu:
      return "lidar_imu";
    case orbvi_sdk::StreamId::Disparity:
      return "disparity";
    case orbvi_sdk::StreamId::VioPose:
      return "vio_pose";
    case orbvi_sdk::StreamId::PredictedPose:
      return "predicted_pose";
    case orbvi_sdk::StreamId::OptimizedPose:
      return "optimized_pose";
    case orbvi_sdk::StreamId::RegisteredCloud:
      return "registered_cloud";
    case orbvi_sdk::StreamId::PanoDisplay:
      return "pano_display";
    case orbvi_sdk::StreamId::BevDisplay:
      return "bev_display";
    case orbvi_sdk::StreamId::FrameSync:
      return "frame_sync";
    case orbvi_sdk::StreamId::Unknown:
      return "unknown";
  }
  return "unknown";
}

CapabilitySnapshot& CapabilityFor(
    std::map<std::string, CapabilitySnapshot>* capabilities,
    const std::string& name) {
  const auto result = capabilities->try_emplace(name);
  CapabilitySnapshot& capability = result.first->second;
  if (result.second) {
    capability.name = name;
  }
  return capability;
}

}  // namespace

DeviceSnapshot MapOrbviStatus(
    const orbvi_sdk::DeviceInfo& info,
    const orbvi_sdk::DeviceStatus& status,
    const orbvi_sdk::TimeStatus& time,
    std::uint64_t timestamp_ns,
    const orbvi_sdk::DeviceContract* contract) {
  DeviceSnapshot snapshot;
  snapshot.device_name = info.device_name;
  snapshot.product = info.product;
  snapshot.device_model = info.device_model;
  snapshot.device_sn = info.device_sn;
  snapshot.hardware_profile = info.hardware_profile;
  snapshot.app_version = info.app_version;
  snapshot.sdk_version = ORBVI_SDK_VERSION;
  snapshot.state = status.state;
  snapshot.active_sessions = status.active_sessions;
  snapshot.time_synced = time.synced;
  snapshot.time_source = time.time_source;
  snapshot.calibration_version = status.calibration.calibration_version;
  snapshot.calibration_hash = status.calibration.calibration_hash;
  snapshot.timestamp_ns = timestamp_ns;

  std::map<std::string, CapabilitySnapshot> capabilities;
  for (const auto& name : info.supported_streams) {
    if (!name.empty()) {
      CapabilityFor(&capabilities, name).state = CapabilityState::Supported;
    }
  }
  for (const auto& name : info.unsupported_streams) {
    if (!name.empty()) {
      CapabilityFor(&capabilities, name).state = CapabilityState::Unsupported;
    }
  }
  for (const auto& deferred : status.deferred_capabilities) {
    if (deferred.name.empty()) {
      continue;
    }
    auto& capability = CapabilityFor(&capabilities, deferred.name);
    capability.state = CapabilityState::TemporarilyUnavailable;
    capability.status = deferred.status;
    capability.blocked_reason = deferred.blocked_reason;
    capability.note = deferred.note;
  }

  for (const auto& stream : status.streams) {
    const auto stream_name = StreamName(stream.stream_id);
    if (stream_name.empty() || stream_name == "unknown") {
      continue;
    }

    // DeviceInfo uses the stream contract name (for example vio_pose_stream),
    // while StreamId maps to the logical name (vio_pose). Merge runtime details
    // into the contract name when both are present instead of showing a pair.
    const auto suffixed_name = stream_name + "_stream";
    const auto name = capabilities.find(suffixed_name) != capabilities.end()
                          ? suffixed_name
                          : stream_name;
    const auto result = capabilities.try_emplace(name);
    auto& capability = result.first->second;
    if (result.second) {
      capability.name = name;
      capability.state = CapabilityState::Unknown;
    }
    if (capability.status.empty()) {
      capability.status = stream.status;
    }
    if (capability.blocked_reason.empty()) {
      capability.blocked_reason = stream.blocked_reason;
    }
    if (capability.note.empty()) {
      capability.note = stream.note;
    }
  }

  // Firmware-wide availability is not the selected session transport contract.
  // Preserve raw SDK telemetry, but constrain STUDIO capabilities before GUI
  // subscription reconciliation (including undeclared streams and aliases).
  if (contract != nullptr) {
    for (auto stream : {orbvi_sdk::StreamId::RawFisheye,
                        orbvi_sdk::StreamId::RectifiedFisheye,
                        orbvi_sdk::StreamId::Imu,
                        orbvi_sdk::StreamId::LidarPointCloud,
                        orbvi_sdk::StreamId::LidarImu,
                        orbvi_sdk::StreamId::Disparity,
                        orbvi_sdk::StreamId::PredictedPose,
                        orbvi_sdk::StreamId::OptimizedPose,
                        orbvi_sdk::StreamId::RegisteredCloud,
                        orbvi_sdk::StreamId::PanoDisplay,
                        orbvi_sdk::StreamId::BevDisplay,
                        orbvi_sdk::StreamId::FrameSync}) {
      auto admitted = contract->admit(stream);
      if (admitted.ok()) continue;
      bool found = false;
      for (auto& entry : capabilities) {
        orbvi_sdk::StreamId id;
        if (orbvi_sdk::ParseStreamId(entry.first, &id) && id == stream) {
          found = true;
          entry.second.state = CapabilityState::Unsupported;
          entry.second.status = "unsupported";
          entry.second.blocked_reason = admitted.error().message;
        }
      }
      if (!found) {
        auto& capability = CapabilityFor(&capabilities, orbvi_sdk::ToString(stream));
        capability.state = CapabilityState::Unsupported;
        capability.status = "unsupported";
        capability.blocked_reason = admitted.error().message;
      }
    }
  }

  snapshot.capabilities.reserve(capabilities.size());
  for (auto& entry : capabilities) {
    snapshot.capabilities.push_back(std::move(entry.second));
  }
  snapshot.streams.reserve(status.streams.size());

  for (const auto& stream : status.streams) {
    snapshot.streams.push_back({
        StreamName(stream.stream_id),
        stream.status,
        stream.target_rate_hz,
        stream.observed_rate_hz,
        stream.dropped_frames,
        0,
        stream.send_latency_ms,
        stream.blocked_reason,
    });
    if (contract != nullptr) {
      auto admitted = contract->admit(stream.stream_id);
      if (!admitted.ok()) {
        snapshot.streams.back().status = "unsupported";
        snapshot.streams.back().blocked_reason = admitted.error().message;
      }
    }
  }
  return snapshot;
}

}  // namespace orbvi_studio
