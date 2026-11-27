#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace orbvi_studio {

enum class CapabilityState {
  Supported,
  Unsupported,
  TemporarilyUnavailable,
  Unknown,
};

struct CapabilitySnapshot {
  std::string name;
  CapabilityState state = CapabilityState::Unknown;
  std::string status;
  std::string blocked_reason;
  std::string note;
};

struct StreamSnapshot {
  std::string stream_id;
  std::string status;
  double target_rate_hz = 0.0;
  double observed_rate_hz = 0.0;
  std::uint64_t dropped_frames = 0;
  std::uint64_t parse_errors = 0;
  double latency_ms = 0.0;
  std::string blocked_reason;
};

struct DeviceSnapshot {
  std::string device_name;
  std::string product;
  std::string device_model;
  std::string device_sn;
  std::string hardware_profile;
  std::string app_version;
  std::string sdk_version;
  std::string state;
  std::uint64_t active_sessions = 0;
  bool time_synced = false;
  std::string time_source;
  std::string calibration_version;
  std::string calibration_hash;
  std::uint64_t timestamp_ns = 0;
  std::vector<CapabilitySnapshot> capabilities;
  std::vector<StreamSnapshot> streams;
};

struct EncodedMessage {
  std::string topic;
  std::string schema_name;
  std::string schema;
  std::string payload;
  std::uint64_t timestamp_ns = 0;
};

struct CompressedImageFrame {
  std::string topic;
  std::string frame_id;
  std::uint64_t timestamp_ns = 0;
  std::string format = "jpeg";
  std::vector<std::uint8_t> data;
  // SDK callback payloads are borrowed only for the synchronous publish call.
  const std::uint8_t* borrowed_data = nullptr;
  std::size_t borrowed_size = 0;

  const std::uint8_t* payload_data() const {
    return borrowed_data == nullptr ? data.data() : borrowed_data;
  }

  std::size_t payload_size() const {
    return borrowed_data == nullptr ? data.size() : borrowed_size;
  }
};

struct LidarPoint {
  std::uint32_t offset_time = 0;
  float x = 0.0F;
  float y = 0.0F;
  float z = 0.0F;
  std::uint8_t reflectivity = 0;
  std::uint8_t tag = 0;
  std::uint8_t line = 0;
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
  float intensity = 0.0F;
};

struct PointCloudFrame {
  std::string topic;
  std::string frame_id;
  std::uint64_t timestamp_ns = 0;
  std::uint64_t timebase_ns = 0;
  std::uint8_t lidar_id = 0;
  bool has_rgb = false;
  bool has_intensity = false;
  std::vector<LidarPoint> points;
};

struct PoseFrame {
  std::string topic;
  std::string frame_id;
  std::uint64_t timestamp_ns = 0;
  double position_x = 0.0;
  double position_y = 0.0;
  double position_z = 0.0;
  double orientation_x = 0.0;
  double orientation_y = 0.0;
  double orientation_z = 0.0;
  double orientation_w = 1.0;
};

struct RawImageFrame {
  std::string topic;
  std::string frame_id;
  std::uint64_t timestamp_ns = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t step = 0;
  std::string encoding;
  std::vector<std::uint8_t> data;
  // Generated frames remain alive for the synchronous Foxglove log call.
  // Borrowing avoids a second multi-megabyte panorama allocation and copy.
  const std::uint8_t* borrowed_data = nullptr;
  std::size_t borrowed_size = 0;

  const std::uint8_t* payload_data() const {
    return borrowed_data == nullptr ? data.data() : borrowed_data;
  }

  std::size_t payload_size() const {
    return borrowed_data == nullptr ? data.size() : borrowed_size;
  }
};

}  // namespace orbvi_studio
